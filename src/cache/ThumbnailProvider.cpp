#include "ThumbnailProvider.h"

#include <QImageReader>
#include <QCryptographicHash>
#include <QDir>
#include <QFileInfo>
#include <QRunnable>
#include <QUrl>
#include <QProcess>
#include <QPainter>
#include <QPolygonF>
#include <QMimeDatabase>
#include <atomic>
#include <memory>
#include "WinImageDecoder.h"

class ThumbnailResponse : public QQuickImageResponse, public QRunnable {
public:
    ThumbnailResponse(ThumbnailProvider* provider, const QString& filePath, int targetSize)
        : m_provider(provider), m_filePath(filePath), m_targetSize(targetSize) {
        setAutoDelete(false);
    }

    void cancel() override {
        m_canceled.store(true, std::memory_order_relaxed);
    }

    void run() override {
        if (!m_canceled.load(std::memory_order_relaxed)) {
            m_image = m_provider->loadOrGenerateThumbnail(m_filePath, m_targetSize);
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
    : m_cacheDir(cacheDir), m_l1Cache(512 * 1024) { // ~512MB cost budget in KB
    QDir().mkpath(m_cacheDir);
    int threads = qMax(2, QThread::idealThreadCount() - 1);
    m_pool.setMaxThreadCount(threads);
    m_preloadPool.setMaxThreadCount(qMax(1, threads / 2));
    m_idlePool.setMaxThreadCount(4);
}

ThumbnailProvider::~ThumbnailProvider() {
    m_stopIdle.store(true, std::memory_order_release);
    m_idleGeneration.fetch_add(1, std::memory_order_acq_rel);
    m_idlePool.clear();
    m_preloadPool.clear();
    m_pool.clear();
    m_idlePool.waitForDone();
    m_preloadPool.waitForDone();
    m_pool.waitForDone();
}

QString ThumbnailProvider::diskCachePath(const QString& filePath, int targetSize) const {
    QFileInfo fi(filePath);
    QString key = QString("v2|%1|%2|%3").arg(filePath).arg(fi.lastModified().toSecsSinceEpoch()).arg(targetSize);
    QByteArray hash = QCryptographicHash::hash(key.toUtf8(), QCryptographicHash::Md5).toHex();
    QString sub = QString::fromLatin1(hash.left(2));
    return QString("%1/%2/%3.jpg").arg(m_cacheDir, sub, QString::fromLatin1(hash));
}

QImage ThumbnailProvider::decodeAndSaveThumbnail(const QString& filePath, int targetSize, const QString& diskPath) {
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

    // Fallback 3: Video thumbnail via ffmpeg (smart non-black frame selection)
    if (img.isNull()) {
        QMimeDatabase mimeDb;
        QMimeType mime = mimeDb.mimeTypeForFile(filePath, QMimeDatabase::MatchExtension);
        if (mime.isValid() && mime.name().startsWith(QLatin1String("video/"))) {
            QDir().mkpath(QFileInfo(diskPath).absolutePath());
            const QString tmpVidPath = diskPath + QString(".%1.tmp.jpg")
                .arg(reinterpret_cast<quintptr>(QThread::currentThreadId()));
            auto tryFfmpeg = [&](const QStringList& extraArgs) -> bool {
                QProcess proc;
                QStringList args = {"-y"};
                args << extraArgs;
                args << "-vframes" << "1"
                     << "-f" << "image2" << "-vcodec" << "mjpeg" << tmpVidPath;
                proc.start("ffmpeg", args);
                if (proc.waitForFinished(4000) && proc.exitCode() == 0 && QFileInfo::exists(tmpVidPath)) {
                    bool ok = img.load(tmpVidPath);
                    if (ok) {
                        if (!QFile::exists(diskPath)) {
                            QFile::rename(tmpVidPath, diskPath);
                        }
                    }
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

    if (!img.isNull() && !QFileInfo::exists(diskPath)) {
        QDir().mkpath(QFileInfo(diskPath).absolutePath());
        const QString tmpSavePath = diskPath + QString(".%1.tmp.jpg")
            .arg(reinterpret_cast<quintptr>(QThread::currentThreadId()));
        if (img.save(tmpSavePath, "JPEG", 82)) {
            if (!QFile::rename(tmpSavePath, diskPath)) {
                QFile::remove(tmpSavePath);
            }
        } else {
            QFile::remove(tmpSavePath);
        }
    }
    return img;
}

bool ThumbnailProvider::ensureDiskThumbnail(const QString& filePath, int targetSize) {
    if (filePath.isEmpty() || !QFileInfo::exists(filePath)) return false;
    const QString diskPath = diskCachePath(filePath, targetSize);
    if (QFileInfo::exists(diskPath)) return false; // Already cached on disk
    QImage img = decodeAndSaveThumbnail(filePath, targetSize, diskPath);
    return !img.isNull();
}

QImage ThumbnailProvider::loadOrGenerateThumbnail(const QString& filePath, int targetSize) {
    QString cacheKey = QString("%1@%2").arg(filePath).arg(targetSize);

    // L1 RAM Cache
    {
        QMutexLocker lock(&m_cacheMutex);
        if (QImage* cached = m_l1Cache.object(cacheKey)) {
            return *cached;
        }
    }

    // L2 Disk Cache
    QString diskPath = diskCachePath(filePath, targetSize);
    QImage img;
    if (QFileInfo::exists(diskPath)) {
        img.load(diskPath);
    }

    // L3 Source Decode (DCT Scaled via QImageReader)
    if (img.isNull()) {
        img = decodeAndSaveThumbnail(filePath, targetSize, diskPath);
    }

    if (!img.isNull()) {
        QMutexLocker lock(&m_cacheMutex);
        int costKb = qMax(1, static_cast<int>(img.sizeInBytes() / 1024));
        m_l1Cache.insert(cacheKey, new QImage(img), costKb);
    }
    return img;
}

QQuickImageResponse* ThumbnailProvider::requestImageResponse(const QString& id, const QSize& requestedSize) {
    QString filePath = QUrl::fromPercentEncoding(id.toUtf8());
    int targetSize = requestedSize.isValid() ? qMax(requestedSize.width(), requestedSize.height()) : 320;
    targetSize = qBound(128, targetSize, 1024);

    auto* response = new ThumbnailResponse(this, filePath, targetSize);
    m_pool.start(response, 10); // High priority for visible viewport items
    return response;
}

void ThumbnailProvider::preloadPaths(const QStringList& filePaths, int targetSize) {
    // Discard stale queued preloads from previous scroll positions so fast scrolling never backs up
    m_preloadPool.clear();
    int queued = 0;
    for (const QString& path : filePaths) {
        if (queued >= 40) break;
        QString cacheKey = QString("%1@%2").arg(path).arg(targetSize);
        {
            QMutexLocker lock(&m_cacheMutex);
            if (m_l1Cache.contains(cacheKey)) continue;
        }
        m_preloadPool.start([this, path, targetSize]() {
            loadOrGenerateThumbnail(path, targetSize);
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
                    // Gentle throttle after generating a new disk thumbnail so UI/disk stay responsive
                    QThread::msleep(15);
                }
            }
        }, -10);
    }
}

void ThumbnailProvider::clearCache() {
    QMutexLocker lock(&m_cacheMutex);
    m_l1Cache.clear();
}

void ThumbnailProvider::cacheStats(qint64& usedKb, qint64& maxKb, int& itemCount) const {
    QMutexLocker lock(&m_cacheMutex);
    usedKb = m_l1Cache.totalCost();
    maxKb = m_l1Cache.maxCost();
    itemCount = m_l1Cache.count();
}
