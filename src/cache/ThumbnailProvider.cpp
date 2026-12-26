#include "ThumbnailProvider.h"

#include <QBuffer>
#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QMetaObject>
#include <QMimeDatabase>
#include <QPainter>
#include <QPolygonF>
#include <QProcess>
#include <QRunnable>
#include <QSet>
#include <QSqlError>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QThread>
#include <QUrl>
#include <QUrlQuery>
#include <QDebug>
#include <atomic>
#include <memory>
#include "WinImageDecoder.h"

class ThumbnailResponse : public QQuickImageResponse, public QRunnable {
    friend class ThumbnailProvider;
public:
    // Async decode response
    ThumbnailResponse(ThumbnailProvider* provider, const QString& filePath, int targetSize,
                      const QString& fileFingerprint)
        : m_provider(provider), m_filePath(filePath), m_targetSize(targetSize),
          m_fileFingerprint(fileFingerprint) {
        setAutoDelete(false);
    }

    // Immediate L1 RAM cache hit response (no worker thread hop)
    explicit ThumbnailResponse(const QImage& cachedImage)
        : m_provider(nullptr), m_targetSize(0), m_image(cachedImage) {
        setAutoDelete(false);
    }

    void cancel() override {
        m_canceled.store(true, std::memory_order_release);
        if (ThumbnailProvider* provider = m_provider.load(std::memory_order_acquire)) {
            provider->cancelResponse(this);
        }
    }

    void run() override {
        ThumbnailProvider* provider = m_provider.load(std::memory_order_acquire);
        if (!provider || m_canceled.load(std::memory_order_acquire)) {
            emit finished();
            return;
        }

        // Defer disk/cache reads while user is fast-scrubbing (L1-only mode); canceled rows exit immediately.
        if (!provider->waitWhileFastScrolling(m_canceled) || m_canceled.load(std::memory_order_acquire)) {
            emit finished();
            return;
        }

        // Phase 1: L1 RAM + L2 SQLite blob lookup (allowed in both CacheOnly and Normal modes).
        if (!m_l2Attempted) {
            m_image = provider->loadCachedThumbnail(m_filePath, m_targetSize, m_fileFingerprint);
            if (!m_image.isNull() || m_canceled.load(std::memory_order_acquire)) {
                emit finished();
                return;
            }
        }

        // Phase 2: L3 source decode is only allowed in Normal mode.
        // If still dragging/scrolling (CacheOnly or Fast), park without holding a worker thread.
        const auto parkResult = provider->tryParkForL3(this, m_canceled);
        if (parkResult == ThumbnailProvider::ParkResult::Parked) {
            return; // Do not touch `this` after parking; another thread now owns resuming or finishing it.
        }
        if (parkResult == ThumbnailProvider::ParkResult::Canceled) {
            emit finished();
            return;
        }

        m_image = provider->decodeThumbnailFromSource(m_filePath, m_targetSize, m_fileFingerprint);
        emit finished();
    }

    QQuickTextureFactory* textureFactory() const override {
        return QQuickTextureFactory::textureFactoryForImage(m_image);
    }

private:
    std::atomic<ThumbnailProvider*> m_provider;
    QString m_filePath;
    int m_targetSize;
    QString m_fileFingerprint;
    std::atomic<bool> m_canceled{false};
    bool m_l2Attempted{false}; // Protected by ThumbnailProvider::m_scrollGateMutex when parked/resumed
    bool m_parked{false};      // Protected by ThumbnailProvider::m_scrollGateMutex
    QImage m_image;
};

QString ThumbnailProvider::buildThumbUrl(const QString& fullPath, const QString& fileFingerprint) {
    QString url = QStringLiteral("image://thumb/") + QString::fromUtf8(QUrl::toPercentEncoding(fullPath));
    if (!fileFingerprint.isEmpty()) {
        url += QStringLiteral("?fp=") + fileFingerprint;
    }
    return url;
}

// Initializes the 512 MB L1 RAM cache, ensures the cache directory and WAL-backed SQLite blob DB
// exist, and sizes the three dedicated worker pools (visible viewport, scroll preload, idle warmup).
ThumbnailProvider::ThumbnailProvider(const QString& cacheDir)
    : m_cacheDir(cacheDir),
      m_blobDbPath(cacheDir + "/thumbcache.db"),
      m_l1Cache(512 * 1024) { // ~512MB cost budget in KB
    QDir().mkpath(m_cacheDir);
    initBlobDb();
    int threads = qMax(2, QThread::idealThreadCount() - 1);
    m_pool.setMaxThreadCount(threads);
    m_preloadPool.setMaxThreadCount(qMax(1, threads / 2));
    m_idlePool.setMaxThreadCount(4);
}

// Coordinated teardown: signals idle workers to stop, releases any threads waiting on the
// fast-scroll condition variable, drains parked L3 responses, discards queued tasks, and waits
// for all three pools to drain.
ThumbnailProvider::~ThumbnailProvider() {
    m_stopIdle.store(true, std::memory_order_release);
    m_scrollMode.store(ScrollMode::Normal, std::memory_order_release);
    m_idleGeneration.fetch_add(1, std::memory_order_acq_rel);
    QVector<ThumbnailResponse*> toFinish;
    {
        QMutexLocker lock(&m_scrollGateMutex);
        m_scrollGateCond.wakeAll();
        toFinish.swap(m_deferredL3Responses);
        for (ThumbnailResponse* resp : toFinish) {
            resp->m_parked = false;
            resp->m_provider.store(nullptr, std::memory_order_release);
        }
    }
    m_idlePool.clear();
    m_preloadPool.clear();
    m_pool.clear();
    m_idlePool.waitForDone();
    m_preloadPool.waitForDone();
    m_pool.waitForDone();
    for (ThumbnailResponse* resp : toFinish) {
        QMetaObject::invokeMethod(resp, &QQuickImageResponse::finished, Qt::QueuedConnection);
    }
}

// Returns a thread-local SQLite connection (`thumbblob_<role>_<threadId>`) to `thumbcache.db`.
// On first open for a thread/role, configures `busy_timeout`, `synchronous = NORMAL`, in-memory
// temp tables, and a 256 MB mmap window for concurrent reads alongside WAL writes.
QSqlDatabase ThumbnailProvider::openBlobDb(const QString& role) const {
    const QString conn = QString("thumbblob_%1_%2")
        .arg(role)
        .arg(reinterpret_cast<quintptr>(QThread::currentThreadId()));
    if (QSqlDatabase::contains(conn)) {
        return QSqlDatabase::database(conn);
    }
    QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", conn);
    if (QThread* cur = QThread::currentThread()) {
        QCoreApplication* app = QCoreApplication::instance();
        if (app && cur != app->thread()) {
            static thread_local QSet<QString> registered;
            if (!registered.contains(conn)) {
                registered.insert(conn);
                QObject::connect(cur, &QThread::finished, cur, [conn]() {
                    if (QSqlDatabase::contains(conn)) {
                        QSqlDatabase::removeDatabase(conn);
                    }
                }, Qt::DirectConnection);
            }
        }
    }
    db.setDatabaseName(m_blobDbPath);
    if (!db.open()) {
        qWarning() << "Failed to open thumbnail blob DB:" << db.lastError().text();
        return db;
    }
    QSqlQuery q(db);
    q.exec("PRAGMA busy_timeout = 5000;");
    q.exec("PRAGMA synchronous = NORMAL;");
    q.exec("PRAGMA temp_store = MEMORY;");
    q.exec("PRAGMA mmap_size = 268435456;");
    return db;
}

void ThumbnailProvider::initBlobDb() {
    QSqlDatabase db = openBlobDb("init");
    if (!db.isOpen()) return;
    QSqlQuery q(db);
    q.exec("PRAGMA journal_mode = WAL;");
    if (!q.exec("CREATE TABLE IF NOT EXISTS thumbnails ("
                "cache_key TEXT PRIMARY KEY, "
                "jpeg_data BLOB NOT NULL"
                ") WITHOUT ROWID;")) {
        qWarning() << "Thumbnail blob table init failed:" << q.lastError().text();
    }
}

QString ThumbnailProvider::cacheKeyFor(const QString& filePath, int targetSize, const QString& fileFingerprint) {
    const QString& base = !fileFingerprint.isEmpty() ? fileFingerprint : filePath;
    return base + QLatin1Char('@') + QString::number(targetSize);
}

bool ThumbnailProvider::hasBlobThumbnail(const QString& key) const {
    QSqlDatabase db = openBlobDb("read");
    if (!db.isOpen()) return false;
    QSqlQuery q(db);
    q.prepare("SELECT 1 FROM thumbnails WHERE cache_key = :k LIMIT 1");
    q.bindValue(":k", key);
    return q.exec() && q.next();
}

QImage ThumbnailProvider::loadBlobThumbnail(const QString& key) const {
    QSqlDatabase db = openBlobDb("read");
    if (!db.isOpen()) return {};
    QSqlQuery q(db);
    q.prepare("SELECT jpeg_data FROM thumbnails WHERE cache_key = :k LIMIT 1");
    q.bindValue(":k", key);
    if (q.exec() && q.next()) {
        const QByteArray bytes = q.value(0).toByteArray();
        QImage img;
        if (!bytes.isEmpty() && img.loadFromData(bytes, "JPEG")) {
            return img;
        }
    }
    return {};
}

// Encodes `img` to a quality-82 JPEG in memory (outside the DB write lock to minimize contention),
// then acquires `m_dbWriteMutex` to upsert `(cache_key, jpeg_data)` into `thumbcache.db`.
void ThumbnailProvider::saveBlobThumbnail(const QString& key, const QImage& img) {
    if (img.isNull()) return;
    QByteArray bytes;
    QBuffer buf(&bytes);
    if (!buf.open(QIODevice::WriteOnly) || !img.save(&buf, "JPEG", 82) || bytes.isEmpty()) {
        return;
    }
    QMutexLocker lock(&m_dbWriteMutex);
    QSqlDatabase db = openBlobDb("write");
    if (!db.isOpen()) return;
    QSqlQuery q(db);
    q.prepare("INSERT OR REPLACE INTO thumbnails (cache_key, jpeg_data) VALUES (:k, :d)");
    q.bindValue(":k", key);
    q.bindValue(":d", bytes);
    q.exec();
}

// Decodes a thumbnail from the source file via a progressive fallback chain and persists it to L2:
// 1. Qt `QImageReader` with auto-transform and DCT-scaled target dimensions.
// 2. Native Windows Shell thumbnail (covers HEIC/HEIF and HEVC videos on Windows).
// 3. Native Windows WIC full-image decode followed by smooth downscaling.
// 4. For `video/*` MIME types: `ffmpeg` frame extraction under a shared 4 s total timeout
//    (trying `thumbnail=n=30`, then 1 s seek, then 0 s seek), falling back to a dark play-icon placeholder.
// 5. Persists any non-null result to `thumbcache.db` via `saveBlobThumbnail`.
QImage ThumbnailProvider::decodeAndSaveThumbnail(const QString& filePath, int targetSize, const QString& blobKey) {
    QImage img;
    QImageReader reader(filePath);
    reader.setAutoTransform(true);
    QSize orig = reader.size();
    if (orig.isValid() && (orig.width() > targetSize || orig.height() > targetSize)) {
        QSize scaled = orig.scaled(targetSize, targetSize, Qt::KeepAspectRatio);
        reader.setScaledSize(scaled);
    }
    img = reader.read();

    // Fallback 1: Native Windows Shell Thumbnail (handles HEIC/HEIF and HVC1/HEVC videos)
    if (img.isNull()) {
        img = WinImageDecoder::loadShellThumbnail(filePath, targetSize);
    }

    // Fallback 2: Native Windows WIC Decoder (full HEIC/HEIF fallback)
    if (img.isNull()) {
        QImage wicImg = WinImageDecoder::loadWicImage(filePath);
        if (!wicImg.isNull()) {
            img = wicImg.scaled(targetSize, targetSize, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        }
    }

    // Fallback 3: Video thumbnail via ffmpeg (smart non-black frame selection with 4s total cap)
    if (img.isNull()) {
        static thread_local QMimeDatabase mimeDb;
        QMimeType mime = mimeDb.mimeTypeForFile(filePath, QMimeDatabase::MatchExtension);
        if (mime.isValid() && mime.name().startsWith(QLatin1String("video/"))) {
            QTemporaryDir tmpVidDir;
            const QString tmpVidPath = tmpVidDir.filePath(QStringLiteral("frame.jpg"));
            QElapsedTimer ffmpegTimer;
            ffmpegTimer.start();
            auto tryFfmpeg = [&](const QStringList& extraArgs) -> bool {
                if (!tmpVidDir.isValid()) return false;
                const int remainingMs = 4000 - static_cast<int>(ffmpegTimer.elapsed());
                if (remainingMs <= 0) return false;
                QProcess proc;
                QStringList args = {"-y"};
                args << extraArgs;
                args << "-vframes" << "1"
                     << "-f" << "image2" << "-vcodec" << "mjpeg" << tmpVidPath;
                proc.start("ffmpeg", args);
                const bool finished = proc.waitForFinished(remainingMs);
                if (!finished && proc.state() != QProcess::NotRunning) {
                    proc.kill();
                    proc.waitForFinished(1000);
                }
                if (finished && proc.exitCode() == 0 && QFileInfo::exists(tmpVidPath)) {
                    bool ok = img.load(tmpVidPath);
                    QFile::remove(tmpVidPath);
                    return ok;
                }
                QFile::remove(tmpVidPath);
                return false;
            };

            QString scaleExpr = QString("scale=%1:%1:force_original_aspect_ratio=decrease").arg(targetSize);
            if (!tryFfmpeg({"-i", filePath, "-vf", "thumbnail=n=30," + scaleExpr})) {
                if (!tryFfmpeg({"-ss", "00:00:01", "-i", filePath, "-vf", scaleExpr})) {
                    tryFfmpeg({"-ss", "00:00:00", "-i", filePath, "-vf", scaleExpr});
                }
            }

            if (img.isNull()) {
                img = QImage(targetSize, targetSize * 9 / 16, QImage::Format_RGB32);
                img.fill(QColor(28, 30, 36));
                QPainter p(&img);
                p.setRenderHint(QPainter::Antialiasing);
                p.setPen(Qt::NoPen);
                p.setBrush(QColor(255, 255, 255, 180));
                int cx = img.width() / 2;
                int cy = img.height() / 2;
                int r = qMax(12, targetSize / 8);
                QPolygonF tri;
                tri << QPointF(cx - r * 0.4, cy - r * 0.6)
                    << QPointF(cx + r * 0.7, cy)
                    << QPointF(cx - r * 0.4, cy + r * 0.6);
                p.drawPolygon(tri);
            }
        }
    }

    if (!img.isNull()) {
        saveBlobThumbnail(blobKey, img);
    }
    return img;
}

bool ThumbnailProvider::ensureDiskThumbnail(const QString& filePath, int targetSize,
                                            const QString& fileFingerprint) {
    if (filePath.isEmpty()) return false;
    const QString key = cacheKeyFor(filePath, targetSize, fileFingerprint);
    if (hasBlobThumbnail(key)) return false; // Already cached in thumbcache.db (0 hashing, 0 disk stat)
    if (!QFileInfo::exists(filePath)) return false;
    QImage img = decodeAndSaveThumbnail(filePath, targetSize, key);
    return !img.isNull();
}

// Checks L1 RAM then L2 SQLite blob cache (promotes L2 hit into L1). Never touches the source file.
QImage ThumbnailProvider::loadCachedThumbnail(const QString& filePath, int targetSize,
                                              const QString& fileFingerprint) {
    const QString key = cacheKeyFor(filePath, targetSize, fileFingerprint);

    // L1 RAM Cache (direct file_fingerprint@size hit — zero hashing, zero disk stat)
    {
        QMutexLocker lock(&m_cacheMutex);
        if (QImage* cached = m_l1Cache.object(key)) {
            return *cached;
        }
    }

    // L2 Single-File SQLite Blob Cache (thumbcache.db) — identical file_fingerprint@size key
    QImage img = loadBlobThumbnail(key);
    if (!img.isNull()) {
        QMutexLocker lock(&m_cacheMutex);
        int costKb = qMax(1, static_cast<int>(img.sizeInBytes() / 1024));
        m_l1Cache.insert(key, new QImage(img), costKb);
    }
    return img;
}

// L3 source decode fallback (also persists to L2 and inserts into L1).
QImage ThumbnailProvider::decodeThumbnailFromSource(const QString& filePath, int targetSize,
                                                    const QString& fileFingerprint) {
    const QString key = cacheKeyFor(filePath, targetSize, fileFingerprint);
    {
        QMutexLocker lock(&m_cacheMutex);
        if (QImage* cached = m_l1Cache.object(key)) {
            return *cached;
        }
    }

    QImage img = decodeAndSaveThumbnail(filePath, targetSize, key);
    if (!img.isNull()) {
        QMutexLocker lock(&m_cacheMutex);
        int costKb = qMax(1, static_cast<int>(img.sizeInBytes() / 1024));
        m_l1Cache.insert(key, new QImage(img), costKb);
    }
    return img;
}

// Three-tier thumbnail lookup pipeline keyed by `fileFingerprint@targetSize`:
// 1. L1 RAM (`m_l1Cache`): returns immediately under `m_cacheMutex` if already decoded.
// 2. L2 SQLite (`thumbcache.db`): loads cached JPEG blob without touching the source file.
// 3. L3 Source decode: invokes `decodeAndSaveThumbnail` (which also persists to L2).
// Inserts any loaded/decoded image into L1 RAM with cost weighted by image size in KB.
QImage ThumbnailProvider::loadOrGenerateThumbnail(const QString& filePath, int targetSize,
                                                  const QString& fileFingerprint) {
    QImage img = loadCachedThumbnail(filePath, targetSize, fileFingerprint);
    if (img.isNull()) {
        img = decodeThumbnailFromSource(filePath, targetSize, fileFingerprint);
    }
    return img;
}

// Blocks a worker thread in 40 ms condition-variable waits while in Fast (L1-only) scroll mode
// so off-screen rows can be canceled before wasting L2/L3 work.
// Returns true if CacheOnly or Normal processing should proceed, or false if canceled/stopping.
bool ThumbnailProvider::waitWhileFastScrolling(const std::atomic<bool>& canceled) {
    if (m_scrollMode.load(std::memory_order_acquire) != ScrollMode::Fast) return true;
    QMutexLocker lock(&m_scrollGateMutex);
    while (m_scrollMode.load(std::memory_order_acquire) == ScrollMode::Fast
           && !canceled.load(std::memory_order_acquire)
           && !m_stopIdle.load(std::memory_order_acquire)) {
        m_scrollGateCond.wait(&m_scrollGateMutex, 40);
    }
    return !canceled.load(std::memory_order_acquire) && !m_stopIdle.load(std::memory_order_acquire);
}

ThumbnailProvider::ParkResult ThumbnailProvider::tryParkForL3(ThumbnailResponse* response,
                                                              const std::atomic<bool>& canceled) {
    QMutexLocker lock(&m_scrollGateMutex);
    if (canceled.load(std::memory_order_acquire) || m_stopIdle.load(std::memory_order_acquire)) {
        return ParkResult::Canceled;
    }
    if (m_scrollMode.load(std::memory_order_acquire) == ScrollMode::Normal) {
        return ParkResult::ProceedToL3;
    }
    response->m_l2Attempted = true;
    response->m_parked = true;
    m_deferredL3Responses.push_back(response);
    return ParkResult::Parked;
}

bool ThumbnailProvider::cancelResponse(ThumbnailResponse* response) {
    bool wasParked = false;
    {
        QMutexLocker lock(&m_scrollGateMutex);
        if (response->m_parked) {
            m_deferredL3Responses.removeOne(response);
            response->m_parked = false;
            wasParked = true;
        }
        m_scrollGateCond.wakeAll();
    }
    if (wasParked) {
        QMetaObject::invokeMethod(response, &QQuickImageResponse::finished, Qt::QueuedConnection);
    }
    return wasParked;
}

void ThumbnailProvider::notifyResponseCanceled() {
    QMutexLocker lock(&m_scrollGateMutex);
    m_scrollGateCond.wakeAll();
}

void ThumbnailProvider::setScrollMode(ScrollMode mode) {
    const ScrollMode prev = m_scrollMode.exchange(mode, std::memory_order_acq_rel);
    QVector<ThumbnailResponse*> toResume;
    {
        QMutexLocker lock(&m_scrollGateMutex);
        if (prev != mode && mode != ScrollMode::Fast) {
            m_scrollGateCond.wakeAll();
        }
        if (mode == ScrollMode::Normal && !m_deferredL3Responses.isEmpty()) {
            toResume.swap(m_deferredL3Responses);
            for (ThumbnailResponse* resp : toResume) {
                resp->m_parked = false;
            }
        }
    }
    for (ThumbnailResponse* resp : toResume) {
        m_pool.start(resp, 10);
    }
}

ThumbnailProvider::ScrollMode ThumbnailProvider::scrollMode() const {
    return m_scrollMode.load(std::memory_order_acquire);
}

void ThumbnailProvider::setFastScrolling(bool fast) {
    setScrollMode(fast ? ScrollMode::Fast : ScrollMode::Normal);
}

// QML `image://thumb/` async provider entry point:
// 1. Decodes the percent-encoded file path and optional `?fp=` fingerprint query parameter, clamping
//    `targetSize` to [128, 1024] (default 320).
// 2. Checks L1 RAM synchronously; on a hit, returns an already-populated `ThumbnailResponse` and
//    queues `finished()` immediately (zero worker thread hop, even while fast-scrolling).
// 3. On a miss, schedules an async `ThumbnailResponse` on the high-priority viewport pool (`m_pool`, priority 10).
QQuickImageResponse* ThumbnailProvider::requestImageResponse(const QString& id, const QSize& requestedSize) {
    const int qIdx = id.indexOf('?');
    const QString encodedPath = (qIdx >= 0) ? id.left(qIdx) : id;
    const QString filePath = QUrl::fromPercentEncoding(encodedPath.toUtf8());
    QString fileFingerprint;
    if (qIdx >= 0) {
        const QUrlQuery query(id.mid(qIdx + 1));
        fileFingerprint = query.queryItemValue(QStringLiteral("fp"));
    }

    int targetSize = requestedSize.isValid() ? qMax(requestedSize.width(), requestedSize.height()) : 320;
    targetSize = qBound(128, targetSize, 1024);

    // Synchronous L1 RAM Cache fast path: instant delivery even while fast-scrolling
    const QString key = cacheKeyFor(filePath, targetSize, fileFingerprint);
    {
        QMutexLocker lock(&m_cacheMutex);
        if (QImage* cached = m_l1Cache.object(key)) {
            auto* response = new ThumbnailResponse(*cached);
            QMetaObject::invokeMethod(response, &QQuickImageResponse::finished, Qt::QueuedConnection);
            return response;
        }
    }

    auto* response = new ThumbnailResponse(this, filePath, targetSize, fileFingerprint);
    m_pool.start(response, 10); // High priority for visible viewport items
    return response;
}

// Predictive viewport preloader triggered near the current scroll position:
// 1. Clears stale queued preload jobs so rapid scrolling never builds a backlog, and exits early if fast-scrolling.
// 2. Queues up to 40 targets not already present in L1 RAM onto `m_preloadPool` at low priority (1),
//    re-checking fast-scroll state before decoding each item.
void ThumbnailProvider::preloadPaths(const QVector<ThumbnailTarget>& targets, int targetSize) {
    // Discard stale queued preloads from previous scroll positions so fast scrolling never backs up
    m_preloadPool.clear();
    if (m_scrollMode.load(std::memory_order_acquire) != ScrollMode::Normal) return;

    int queued = 0;
    for (const auto& entry : targets) {
        if (queued >= 40) break;
        const QString& path = entry.filePath;
        const QString& fp = entry.fileFingerprint;
        const QString key = cacheKeyFor(path, targetSize, fp);
        {
            QMutexLocker lock(&m_cacheMutex);
            if (m_l1Cache.contains(key)) continue;
        }
        m_preloadPool.start([this, path, targetSize, fp]() {
            if (m_scrollMode.load(std::memory_order_acquire) == ScrollMode::Normal) {
                loadOrGenerateThumbnail(path, targetSize, fp);
            }
        }, 1);
        ++queued;
    }
}

void ThumbnailProvider::setIdleWarmupPaused(bool paused) {
    m_idlePaused.store(paused, std::memory_order_release);
}

// Populates the L2 SQLite blob cache in the background while the app is idle:
// 1. Increments `m_idleGeneration` (preempting any prior warmup) and clears pending idle tasks.
// 2. Spawns low-priority workers on `m_idlePool` sharing an atomic index across `targets`.
// 3. Each worker yields (200 ms sleep) whenever warmup is paused, fast-scrolling is active, or
//    foreground/preload pools are busy, and throttles 15 ms after generating each new thumbnail.
void ThumbnailProvider::startIdleWarmup(const QVector<ThumbnailTarget>& targets, int targetSize) {
    if (m_stopIdle.load(std::memory_order_acquire) || targets.isEmpty()) return;
    const uint64_t gen = m_idleGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;
    m_idlePool.clear();

    auto sharedTargets = std::make_shared<QVector<ThumbnailTarget>>(targets);
    auto nextIndex = std::make_shared<std::atomic<int>>(0);
    const int workerCount = qMin(m_idlePool.maxThreadCount(), static_cast<int>(sharedTargets->size()));

    for (int w = 0; w < workerCount; ++w) {
        m_idlePool.start([this, sharedTargets, nextIndex, targetSize, gen]() {
            if (QThread* cur = QThread::currentThread()) {
                cur->setPriority(QThread::LowPriority);
            }

            const int total = static_cast<int>(sharedTargets->size());
            while (true) {
                if (m_stopIdle.load(std::memory_order_acquire) ||
                    m_idleGeneration.load(std::memory_order_acquire) != gen) {
                    return;
                }

                // Yield whenever the user is actively viewing/scrolling or foreground pools are busy
                while (!m_stopIdle.load(std::memory_order_acquire) &&
                       m_idleGeneration.load(std::memory_order_acquire) == gen &&
                       (m_idlePaused.load(std::memory_order_acquire) ||
                        m_scrollMode.load(std::memory_order_acquire) != ScrollMode::Normal ||
                        m_pool.activeThreadCount() > 0 ||
                        m_preloadPool.activeThreadCount() > 0)) {
                    QThread::msleep(200);
                }

                if (m_stopIdle.load(std::memory_order_acquire) ||
                    m_idleGeneration.load(std::memory_order_acquire) != gen) {
                    return;
                }

                const int idx = nextIndex->fetch_add(1, std::memory_order_relaxed);
                if (idx >= total) {
                    return;
                }

                const auto& entry = sharedTargets->at(idx);
                if (ensureDiskThumbnail(entry.filePath, targetSize, entry.fileFingerprint)) {
                    // Gentle throttle after generating a new blob thumbnail so UI/disk stay responsive
                    QThread::msleep(15);
                }
            }
        }, -10);
    }
}

void ThumbnailProvider::clearCache() {
    {
        QMutexLocker lock(&m_cacheMutex);
        m_l1Cache.clear();
    }
    QMutexLocker dbLock(&m_dbWriteMutex);
    QSqlDatabase db = openBlobDb("write");
    if (db.isOpen()) {
        QSqlQuery q(db);
        q.exec("DELETE FROM thumbnails;");
        q.exec("VACUUM;");
        q.exec("PRAGMA wal_checkpoint(TRUNCATE);");
    }
}

// Reclaims orphaned L2 thumbnail blobs and compacts `thumbcache.db`:
// 1. Measures current DB + WAL file size and builds the set of valid `@320` cache keys from `activeTargets`.
// 2. Scans `thumbnails` for keys not in the active set and deletes them inside a single transaction.
// 3. Runs `VACUUM` and `PRAGMA wal_checkpoint(TRUNCATE)`, returning a formatted before/after size summary.
QString ThumbnailProvider::vacuumBlobCache(const QVector<ThumbnailTarget>& activeTargets) {
    auto fmtBytes = [](qint64 bytes) -> QString {
        if (bytes < 1024 * 1024) return QString("%1 KB").arg(qMax<qint64>(1, bytes / 1024));
        return QString("%1 MB").arg(static_cast<double>(bytes) / (1024.0 * 1024.0), 0, 'f', 1);
    };
    auto dbSizeBytes = [&]() -> qint64 {
        return QFileInfo(m_blobDbPath).size() + QFileInfo(m_blobDbPath + "-wal").size();
    };

    const qint64 beforeBytes = dbSizeBytes();

    QSet<QString> validKeys;
    validKeys.reserve(activeTargets.size());
    for (const auto& entry : activeTargets) {
        validKeys.insert(cacheKeyFor(entry.filePath, 320, entry.fileFingerprint));
    }

    int removedOrphans = 0;
    {
        QMutexLocker dbLock(&m_dbWriteMutex);
        QSqlDatabase db = openBlobDb("write");
        if (!db.isOpen()) return QStringLiteral("Thumbnail cache database is not open.");

        QStringList orphanKeys;
        {
            QSqlQuery q(db);
            if (q.exec("SELECT cache_key FROM thumbnails")) {
                while (q.next()) {
                    const QString k = q.value(0).toString();
                    if (!validKeys.contains(k)) {
                        orphanKeys.push_back(k);
                    }
                }
            }
        }

        if (!orphanKeys.isEmpty()) {
            const bool inTx = db.transaction();
            {
                QSqlQuery del(db);
                del.prepare("DELETE FROM thumbnails WHERE cache_key = :k");
                for (const QString& k : orphanKeys) {
                    del.bindValue(":k", k);
                    if (del.exec()) ++removedOrphans;
                }
            }
            if (inTx) db.commit();
        }

        {
            QSqlQuery v(db);
            v.exec("VACUUM;");
            v.exec("PRAGMA wal_checkpoint(TRUNCATE);");
        }
    }

    const qint64 afterBytes = dbSizeBytes();
    if (removedOrphans > 0) {
        return QString("Vacuumed thumbcache: removed %1 orphan(s) (%2 → %3)")
            .arg(removedOrphans).arg(fmtBytes(beforeBytes), fmtBytes(afterBytes));
    }
    return QString("Vacuumed thumbcache: 0 orphans (%1 → %2)")
        .arg(fmtBytes(beforeBytes), fmtBytes(afterBytes));
}

void ThumbnailProvider::cacheStats(qint64& usedKb, qint64& maxKb, int& itemCount) const {
    QMutexLocker lock(&m_cacheMutex);
    usedKb = m_l1Cache.totalCost();
    maxKb = m_l1Cache.maxCost();
    itemCount = m_l1Cache.count();
}
