#pragma once

#include <QQuickAsyncImageProvider>
#include <QCache>
#include <QMutex>
#include <QWaitCondition>
#include <QSqlDatabase>
#include <QThreadPool>
#include <QImage>
#include <QString>
#include <QStringList>
#include <atomic>
#include <cstdint>

class ThumbnailProvider : public QQuickAsyncImageProvider {
public:
    explicit ThumbnailProvider(const QString& cacheDir);
    ~ThumbnailProvider() override;

    QQuickImageResponse* requestImageResponse(const QString& id, const QSize& requestedSize) override;
    void preloadPaths(const QStringList& filePaths, int targetSize = 320);
    void startIdleWarmup(const QStringList& filePaths, int targetSize = 320);
    void setIdleWarmupPaused(bool paused);
    void setFastScrolling(bool fast);
    void clearCache();
    QString vacuumBlobCache(const QStringList& activeMediaPaths);
    void cacheStats(qint64& usedKb, qint64& maxKb, int& itemCount) const;

    QImage loadOrGenerateThumbnail(const QString& filePath, int targetSize);
    bool waitWhileFastScrolling(const std::atomic<bool>& canceled);
    void notifyResponseCanceled();

private:
    QSqlDatabase openBlobDb(const QString& role) const;
    void initBlobDb();
    QString blobCacheKey(const QString& filePath, int targetSize) const;
    bool hasBlobThumbnail(const QString& key) const;
    QImage loadBlobThumbnail(const QString& key) const;
    void saveBlobThumbnail(const QString& key, const QImage& img);

    QImage decodeAndSaveThumbnail(const QString& filePath, int targetSize, const QString& blobKey);
    bool ensureDiskThumbnail(const QString& filePath, int targetSize);

    QString m_cacheDir;
    QString m_blobDbPath;
    QThreadPool m_pool;
    QThreadPool m_preloadPool;
    QThreadPool m_idlePool;
    QCache<QString, QImage> m_l1Cache;
    mutable QMutex m_cacheMutex;
    mutable QMutex m_dbWriteMutex;
    QMutex m_scrollGateMutex;
    QWaitCondition m_scrollGateCond;
    std::atomic<bool> m_fastScrolling{false};
    std::atomic<bool> m_stopIdle{false};
    std::atomic<bool> m_idlePaused{false};
    std::atomic<uint64_t> m_idleGeneration{0};
};
