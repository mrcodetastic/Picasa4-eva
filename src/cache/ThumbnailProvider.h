#pragma once

#include <QQuickAsyncImageProvider>
#include <QCache>
#include <QMutex>
#include <QThreadPool>
#include <QImage>
#include <QString>

class ThumbnailProvider : public QQuickAsyncImageProvider {
public:
    explicit ThumbnailProvider(const QString& cacheDir);
    ~ThumbnailProvider() override;

    QQuickImageResponse* requestImageResponse(const QString& id, const QSize& requestedSize) override;
    void preloadPaths(const QStringList& filePaths, int targetSize = 320);
    void clearCache();

    QImage loadOrGenerateThumbnail(const QString& filePath, int targetSize);

private:
    QString diskCachePath(const QString& filePath, int targetSize) const;

    QString m_cacheDir;
    QThreadPool m_pool;
    QThreadPool m_preloadPool;
    QCache<QString, QImage> m_l1Cache;
    QMutex m_cacheMutex;
};
