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
#include <QVector>
#include <atomic>
#include <cstdint>
#include "db/DatabaseManager.h"

class ThumbnailProvider : public QQuickAsyncImageProvider {
public:
    explicit ThumbnailProvider(const QString& cacheDir);
    ~ThumbnailProvider() override;

    static QString buildThumbUrl(const QString& fullPath, const QString& fileFingerprint = {});

    QQuickImageResponse* requestImageResponse(const QString& id, const QSize& requestedSize) override;
    void preloadPaths(const QVector<ThumbnailTarget>& targets, int targetSize = 320);
    void startIdleWarmup(const QVector<ThumbnailTarget>& targets, int targetSize = 320);
    void setIdleWarmupPaused(bool paused);
    void setFastScrolling(bool fast);
    void clearCache();
    QString vacuumBlobCache(const QVector<ThumbnailTarget>& activeTargets);
    void cacheStats(qint64& usedKb, qint64& maxKb, int& itemCount) const;

    QImage loadOrGenerateThumbnail(const QString& filePath, int targetSize, const QString& fileFingerprint = {});
    bool waitWhileFastScrolling(const std::atomic<bool>& canceled);
    void notifyResponseCanceled();

private:
    QSqlDatabase openBlobDb(const QString& role) const;
    void initBlobDb();
    static QString cacheKeyFor(const QString& filePath, int targetSize, const QString& fileFingerprint);
    bool hasBlobThumbnail(const QString& key) const;
    QImage loadBlobThumbnail(const QString& key) const;
    void saveBlobThumbnail(const QString& key, const QImage& img);

    QImage decodeAndSaveThumbnail(const QString& filePath, int targetSize, const QString& blobKey);
    bool ensureDiskThumbnail(const QString& filePath, int targetSize, const QString& fileFingerprint = {});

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
