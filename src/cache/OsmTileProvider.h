#pragma once

#include <QQuickAsyncImageProvider>
#include <QCache>
#include <QMutex>
#include <QImage>
#include <QString>

class OsmTileProvider : public QQuickAsyncImageProvider {
public:
    explicit OsmTileProvider(const QString& cacheDir);
    ~OsmTileProvider() override = default;

    QQuickImageResponse* requestImageResponse(const QString& id, const QSize& requestedSize) override;
    QString cacheDir() const { return m_cacheDir; }

private:
    QString m_cacheDir;
    QMutex m_cacheMutex;
    QCache<QString, QImage> m_memCache;
};
