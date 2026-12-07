#include "ThumbnailProvider.h"

#include <QBuffer>
#include <QCryptographicHash>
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
#include <QThread>
#include <QUrl>
#include <QDebug>
#include <atomic>
#include <memory>
#include "WinImageDecoder.h"

class ThumbnailResponse : public QQuickImageResponse, public QRunnable {
public:
    // Async decode response
    ThumbnailResponse(ThumbnailProvider* provider, const QString& filePath, int targetSize)
        : m_provider(provider), m_filePath(filePath), m_targetSize(targetSize) {
        setAutoDelete(false);
    }

    // Immediate L1 RAM cache hit response (no worker thread hop)
    explicit ThumbnailResponse(const QImage& cachedImage)
        : m_provider(nullptr), m_targetSize(0), m_image(cachedImage) {
        setAutoDelete(false);
    }

    void cancel() override {
        m_canceled.store(true, std::memory_order_release);
        if (m_provider) {
            m_provider->notifyResponseCanceled();
        }
    }

    void run() override {
        if (m_provider && !m_canceled.load(std::memory_order_acquire)) {
            // Defer disk/source decoding while user is fast-scrubbing; canceled off-screen rows exit immediately.
            if (m_provider->waitWhileFastScrolling(m_canceled) && !m_canceled.load(std::memory_order_acquire)) {
                m_image = m_provider->loadOrGenerateThumbnail(m_filePath, m_targetSize);
            }
        }
        emit finished();
    }

    QQuickTextureFactory* textureFactory() const override {
        return QQuickTextureFactory::textureFactoryForImage(m_image);
    }

private:
    ThumbnailProvider* m_provider;
    QString m_filePath;
    int m_targetSize;
    std::atomic<bool> m_canceled{false};
    QImage m_image;
};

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

ThumbnailProvider::~ThumbnailProvider() {
    m_stopIdle.store(true, std::memory_order_release);
    m_fastScrolling.store(false, std::memory_order_release);
    m_idleGeneration.fetch_add(1, std::memory_order_acq_rel);
    {
        QMutexLocker lock(&m_scrollGateMutex);
        m_scrollGateCond.wakeAll();
    }
    m_idlePool.clear();
    m_preloadPool.clear();
    m_pool.clear();
    m_idlePool.waitForDone();
    m_preloadPool.waitForDone();
    m_pool.waitForDone();
}

QSqlDatabase ThumbnailProvider::openBlobDb(const QString& role) const {
    const QString conn = QString("thumbblob_%1_%2")
        .arg(role)
        .arg(reinterpret_cast<quintptr>(QThread::currentThreadId()));
    if (QSqlDatabase::contains(conn)) {
        return QSqlDatabase::database(conn);
    }
    QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", conn);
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

QString ThumbnailProvider::blobCacheKey(const QString& filePath, int targetSize) const {
    QFileInfo fi(filePath);
    const QString key = QString("v2|%1|%2|%3")
        .arg(filePath)
        .arg(fi.lastModified().toSecsSinceEpoch())
        .arg(targetSize);
    return QString::fromLatin1(QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Md5).toHex());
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
            const QString tmpVidPath = QDir::tempPath() + QString("/picasa4eva_vid_%1.jpg")
                .arg(reinterpret_cast<quintptr>(QThread::currentThreadId()));
            QElapsedTimer ffmpegTimer;
            ffmpegTimer.start();
            auto tryFfmpeg = [&](const QStringList& extraArgs) -> bool {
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

bool ThumbnailProvider::ensureDiskThumbnail(const QString& filePath, int targetSize) {
    if (filePath.isEmpty() || !QFileInfo::exists(filePath)) return false;
    const QString key = blobCacheKey(filePath, targetSize);
    if (hasBlobThumbnail(key)) return false; // Already cached in thumbcache.db
    QImage img = decodeAndSaveThumbnail(filePath, targetSize, key);
    return !img.isNull();
}

QImage ThumbnailProvider::loadOrGenerateThumbnail(const QString& filePath, int targetSize) {
    const QString cacheKey = QString("%1@%2").arg(filePath).arg(targetSize);

    // L1 RAM Cache
    {
        QMutexLocker lock(&m_cacheMutex);
        if (QImage* cached = m_l1Cache.object(cacheKey)) {
            return *cached;
        }
    }

    // L2 Single-File SQLite Blob Cache (thumbcache.db)
    const QString bKey = blobCacheKey(filePath, targetSize);
    QImage img = loadBlobThumbnail(bKey);

    // L3 Source Decode (DCT Scaled via QImageReader / WIC / Shell / ffmpeg)
    if (img.isNull()) {
        img = decodeAndSaveThumbnail(filePath, targetSize, bKey);
    }

    if (!img.isNull()) {
        QMutexLocker lock(&m_cacheMutex);
        int costKb = qMax(1, static_cast<int>(img.sizeInBytes() / 1024));
        m_l1Cache.insert(cacheKey, new QImage(img), costKb);
    }
    return img;
}

bool ThumbnailProvider::waitWhileFastScrolling(const std::atomic<bool>& canceled) {
    if (!m_fastScrolling.load(std::memory_order_acquire)) return true;
    QMutexLocker lock(&m_scrollGateMutex);
    while (m_fastScrolling.load(std::memory_order_acquire)
           && !canceled.load(std::memory_order_acquire)
           && !m_stopIdle.load(std::memory_order_acquire)) {
        m_scrollGateCond.wait(&m_scrollGateMutex, 40);
    }
    return !canceled.load(std::memory_order_acquire) && !m_stopIdle.load(std::memory_order_acquire);
}

void ThumbnailProvider::notifyResponseCanceled() {
    QMutexLocker lock(&m_scrollGateMutex);
    m_scrollGateCond.wakeAll();
}

void ThumbnailProvider::setFastScrolling(bool fast) {
    const bool prev = m_fastScrolling.exchange(fast, std::memory_order_acq_rel);
    if (prev && !fast) {
        QMutexLocker lock(&m_scrollGateMutex);
        m_scrollGateCond.wakeAll();
    }
}

QQuickImageResponse* ThumbnailProvider::requestImageResponse(const QString& id, const QSize& requestedSize) {
    const QString filePath = QUrl::fromPercentEncoding(id.toUtf8());
    int targetSize = requestedSize.isValid() ? qMax(requestedSize.width(), requestedSize.height()) : 320;
    targetSize = qBound(128, targetSize, 1024);

    // Synchronous L1 RAM Cache fast path: instant delivery even while fast-scrolling
    const QString cacheKey = QString("%1@%2").arg(filePath).arg(targetSize);
    {
        QMutexLocker lock(&m_cacheMutex);
        if (QImage* cached = m_l1Cache.object(cacheKey)) {
            auto* response = new ThumbnailResponse(*cached);
            QMetaObject::invokeMethod(response, &QQuickImageResponse::finished, Qt::QueuedConnection);
            return response;
        }
    }

    auto* response = new ThumbnailResponse(this, filePath, targetSize);
    m_pool.start(response, 10); // High priority for visible viewport items
    return response;
}

void ThumbnailProvider::preloadPaths(const QStringList& filePaths, int targetSize) {
    // Discard stale queued preloads from previous scroll positions so fast scrolling never backs up
    m_preloadPool.clear();
    if (m_fastScrolling.load(std::memory_order_acquire)) return;

    int queued = 0;
    for (const QString& path : filePaths) {
        if (queued >= 40) break;
        const QString cacheKey = QString("%1@%2").arg(path).arg(targetSize);
        {
            QMutexLocker lock(&m_cacheMutex);
            if (m_l1Cache.contains(cacheKey)) continue;
        }
        m_preloadPool.start([this, path, targetSize]() {
            if (!m_fastScrolling.load(std::memory_order_acquire)) {
                loadOrGenerateThumbnail(path, targetSize);
            }
        }, 1);
        ++queued;
    }
}

void ThumbnailProvider::setIdleWarmupPaused(bool paused) {
    m_idlePaused.store(paused, std::memory_order_release);
}

void ThumbnailProvider::startIdleWarmup(const QStringList& filePaths, int targetSize) {
    if (m_stopIdle.load(std::memory_order_acquire) || filePaths.isEmpty()) return;
    const uint64_t gen = m_idleGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;
    m_idlePool.clear();

    auto sharedPaths = std::make_shared<QStringList>(filePaths);
    auto nextIndex = std::make_shared<std::atomic<int>>(0);
    const int workerCount = qMin(m_idlePool.maxThreadCount(), static_cast<int>(sharedPaths->size()));

    for (int w = 0; w < workerCount; ++w) {
        m_idlePool.start([this, sharedPaths, nextIndex, targetSize, gen]() {
            if (QThread* cur = QThread::currentThread()) {
                cur->setPriority(QThread::LowPriority);
            }

            const int total = static_cast<int>(sharedPaths->size());
            while (true) {
                if (m_stopIdle.load(std::memory_order_acquire) ||
                    m_idleGeneration.load(std::memory_order_acquire) != gen) {
                    return;
                }

                // Yield whenever the user is actively viewing/scrolling or foreground pools are busy
                while (!m_stopIdle.load(std::memory_order_acquire) &&
                       m_idleGeneration.load(std::memory_order_acquire) == gen &&
                       (m_idlePaused.load(std::memory_order_acquire) ||
                        m_fastScrolling.load(std::memory_order_acquire) ||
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

                if (ensureDiskThumbnail(sharedPaths->at(idx), targetSize)) {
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

QString ThumbnailProvider::vacuumBlobCache(const QStringList& activeMediaPaths) {
    auto fmtBytes = [](qint64 bytes) -> QString {
        if (bytes < 1024 * 1024) return QString("%1 KB").arg(qMax<qint64>(1, bytes / 1024));
        return QString("%1 MB").arg(static_cast<double>(bytes) / (1024.0 * 1024.0), 0, 'f', 1);
    };
    auto dbSizeBytes = [&]() -> qint64 {
        return QFileInfo(m_blobDbPath).size() + QFileInfo(m_blobDbPath + "-wal").size();
    };

    const qint64 beforeBytes = dbSizeBytes();

    QSet<QString> validKeys;
    validKeys.reserve(activeMediaPaths.size());
    for (const QString& path : activeMediaPaths) {
        validKeys.insert(blobCacheKey(path, 320));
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
