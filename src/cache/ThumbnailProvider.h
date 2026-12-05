#pragma once

#include <QQuickAsyncImageProvider>
#include <QCache>
#include <QMutex>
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
    void clearCache();
    void cacheStats(qint64& usedKb, qint64& maxKb, int& itemCount) const;

    QImage loadOrGenerateThumbnail(const QString& filePath, int targetSize);

private:
    QString diskCachePath(const QString& filePath, int targetSize) const;
    QImage decodeAndSaveThumbnail(const QString& filePath, int targetSize, const QString& diskPath);
    bool ensureDiskThumbnail(const QString& filePath, int targetSize);

    QString m_cacheDir;
    QThreadPool m_pool;
    QThreadPool m_preloadPool;
    QThreadPool m_idlePool;
    QCache<QString, QImage> m_l1Cache;
    mutable QMutex m_cacheMutex;
    std::atomic<bool> m_stopIdle{false};
    std::atomic<bool> m_idlePaused{false};
    std::atomic<uint64_t> m_idleGeneration{0};
};
