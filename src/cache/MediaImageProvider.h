#pragma once

#include <QQuickAsyncImageProvider>
#include <QCache>
#include <QMutex>
#include <QSet>
#include <QThreadPool>
#include <QImage>
#include <QString>
#include <QStringList>

struct MediaEditParams {
    double brightness = 0.0;   // -0.5 .. +0.5
    double contrast = 1.0;     // 0.5 .. 2.0
    double fillLight = 0.0;    // 0.0 .. 1.0
    double warmth = 0.0;       // -0.5 .. +0.5
    bool autoContrast = false;
    bool autoColor = false;
    bool grayscale = false;
    int rotation = 0;          // 0, 90, 180, 270
};

class MediaImageProvider : public QQuickAsyncImageProvider {
public:
    MediaImageProvider();
    ~MediaImageProvider() override;

    QQuickImageResponse* requestImageResponse(const QString& id, const QSize& requestedSize) override;
    QImage renderImage(const QString& filePath, const MediaEditParams& params);
    void preloadImages(const QStringList& filePaths);
    void cacheStats(qint64& usedKb, qint64& maxKb, int& itemCount) const;

private:
    QImage loadBaseImage(const QString& filePath);

    QThreadPool m_pool;
    QCache<QString, QImage> m_baseCache;
    QSet<QString> m_inFlight;
    mutable QMutex m_cacheMutex;
};
