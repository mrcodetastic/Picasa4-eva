#include "MediaImageProvider.h"
#include "WinImageDecoder.h"

#include <QImageReader>
#include <QRunnable>
#include <QTransform>
#include <QUrl>
#include <QUrlQuery>
#include <algorithm>
#include <array>
#include <cmath>

namespace {

inline int clamp255(int v) {
    return v < 0 ? 0 : (v > 255 ? 255 : v);
}

class MediaImageResponse : public QQuickImageResponse, public QRunnable {
public:
    MediaImageResponse(MediaImageProvider* provider, const QString& filePath, const MediaEditParams& params)
        : m_provider(provider), m_filePath(filePath), m_params(params) {
        setAutoDelete(false);
    }

    void run() override {
        m_image = m_provider->renderImage(m_filePath, m_params);
        emit finished();
    }

    QQuickTextureFactory* textureFactory() const override {
        return QQuickTextureFactory::textureFactoryForImage(m_image);
    }

private:
    MediaImageProvider* m_provider;
    QString m_filePath;
    MediaEditParams m_params;
    QImage m_image;
};

void computePercentileBounds(const std::array<int, 256>& hist, int total, int& loOut, int& hiOut) {
    int lowThresh = qMax(1, total / 100);
    int highThresh = total - lowThresh;
    int acc = 0;
    loOut = 0;
    hiOut = 255;
    for (int i = 0; i < 256; ++i) {
        acc += hist[i];
        if (acc >= lowThresh) { loOut = i; break; }
    }
    acc = 0;
    for (int i = 0; i < 256; ++i) {
        acc += hist[i];
        if (acc >= highThresh) { hiOut = i; break; }
    }
    if (hiOut <= loOut + 4) {
        loOut = 0;
        hiOut = 255;
    }
}

void applyEdits(QImage& img, const MediaEditParams& p) {
    const bool needsPixelWork =
        !qFuzzyIsNull(p.brightness) ||
        !qFuzzyCompare(p.contrast, 1.0) ||
        !qFuzzyIsNull(p.fillLight) ||
        !qFuzzyIsNull(p.warmth) ||
        p.autoContrast ||
        p.autoColor ||
        p.grayscale;

    if (!needsPixelWork) return;

    if (img.format() != QImage::Format_ARGB32 && img.format() != QImage::Format_RGB32) {
        img = img.convertToFormat(QImage::Format_ARGB32);
    }

    const int w = img.width();
    const int h = img.height();
    const int total = w * h;
    if (total <= 0) return;

    int rLo = 0, rHi = 255, gLo = 0, gHi = 255, bLo = 0, bHi = 255;
    int lLo = 0, lHi = 255;

    if (p.autoContrast || p.autoColor) {
        std::array<int, 256> hr{}, hg{}, hb{}, hl{};
        int step = qMax(1, total / 120000);
        int samples = 0;
        for (int y = 0; y < h; ++y) {
            const QRgb* line = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            for (int x = 0; x < w; x += step) {
                QRgb px = line[x];
                int r = qRed(px), g = qGreen(px), b = qBlue(px);
                int lum = (77 * r + 150 * g + 29 * b) >> 8;
                hr[r]++; hg[g]++; hb[b]++; hl[lum]++;
                ++samples;
            }
        }
        if (p.autoColor) {
            computePercentileBounds(hr, samples, rLo, rHi);
            computePercentileBounds(hg, samples, gLo, gHi);
            computePercentileBounds(hb, samples, bLo, bHi);
        }
        if (p.autoContrast) {
            computePercentileBounds(hl, samples, lLo, lHi);
        }
    }

    // Build per-channel 256-entry LUTs for fast processing
    std::array<uchar, 256> lutR{}, lutG{}, lutB{};
    auto buildChannel = [&](std::array<uchar, 256>& lut, int cLo, int cHi, double warmShift) {
        double cScale = (cHi > cLo) ? (255.0 / (cHi - cLo)) : 1.0;
        double lScale = (lHi > lLo) ? (255.0 / (lHi - lLo)) : 1.0;
        for (int i = 0; i < 256; ++i) {
            double v = static_cast<double>(i);
            if (p.autoColor) {
                v = (v - cLo) * cScale;
            }
            if (p.autoContrast) {
                v = (v - lLo) * lScale;
            }
            v = std::clamp(v, 0.0, 255.0);

            // Fill light lifts shadows smoothly
            if (p.fillLight > 0.001) {
                double n = v / 255.0;
                double lift = p.fillLight * 0.85 * std::pow(1.0 - n, 2.0) * n * 2.5;
                v = std::clamp((n + lift) * 255.0, 0.0, 255.0);
            }

            // Contrast & Brightness
            v = (v - 128.0) * p.contrast + 128.0 + (p.brightness * 255.0) + warmShift;
            lut[i] = static_cast<uchar>(clamp255(static_cast<int>(std::lround(v))));
        }
    };

    buildChannel(lutR, rLo, rHi, p.warmth * 36.0);
    buildChannel(lutG, gLo, gHi, p.warmth * 8.0);
    buildChannel(lutB, bLo, bHi, -p.warmth * 36.0);

    for (int y = 0; y < h; ++y) {
        QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < w; ++x) {
            QRgb px = line[x];
            int r = lutR[qRed(px)];
            int g = lutG[qGreen(px)];
            int b = lutB[qBlue(px)];
            if (p.grayscale) {
                int lum = (77 * r + 150 * g + 29 * b) >> 8;
                line[x] = qRgba(lum, lum, lum, qAlpha(px));
            } else {
                line[x] = qRgba(r, g, b, qAlpha(px));
            }
        }
    }
}

} // namespace

MediaImageProvider::MediaImageProvider()
    : m_baseCache(256 * 1024) { // ~256MB base decoded image cache (current + speculative neighbors)
    m_pool.setMaxThreadCount(qMax(2, QThread::idealThreadCount() / 2));
}

MediaImageProvider::~MediaImageProvider() {
    m_pool.clear();
    m_pool.waitForDone();
}

QImage MediaImageProvider::loadBaseImage(const QString& filePath) {
    {
        QMutexLocker lock(&m_cacheMutex);
        if (QImage* cached = m_baseCache.object(filePath)) {
            return *cached;
        }
    }

    QImageReader reader(filePath);
    reader.setAutoTransform(true);
    QImage img = reader.read();

    if (img.isNull()) {
        img = WinImageDecoder::loadWicImage(filePath);
    }
    if (img.isNull()) {
        img = WinImageDecoder::loadShellThumbnail(filePath, 1024);
    }

    if (!img.isNull()) {
        QMutexLocker lock(&m_cacheMutex);
        int costKb = qMax(1, static_cast<int>(img.sizeInBytes() / 1024));
        if (costKb <= m_baseCache.maxCost()) {
            m_baseCache.insert(filePath, new QImage(img), costKb);
        }
    }
    return img;
}

void MediaImageProvider::preloadImages(const QStringList& filePaths) {
    for (const QString& path : filePaths) {
        if (path.isEmpty()) continue;
        {
            QMutexLocker lock(&m_cacheMutex);
            if (m_baseCache.contains(path) || m_inFlight.contains(path)) {
                continue;
            }
            m_inFlight.insert(path);
        }
        m_pool.start([this, path]() {
            loadBaseImage(path);
            QMutexLocker lock(&m_cacheMutex);
            m_inFlight.remove(path);
        }, 1); // Low priority so active viewport requests always preempt speculative decoding
    }
}

QImage MediaImageProvider::renderImage(const QString& filePath, const MediaEditParams& params) {
    QImage img = loadBaseImage(filePath);
    if (img.isNull()) return img;

    // Make a deep copy only if we are mutating pixels
    applyEdits(img, params);

    int rot = ((params.rotation % 360) + 360) % 360;
    if (rot != 0) {
        img = img.transformed(QTransform().rotate(rot), Qt::SmoothTransformation);
    }
    return img;
}

QQuickImageResponse* MediaImageProvider::requestImageResponse(const QString& id, const QSize&) {
    int qIdx = id.indexOf('?');
    QString encodedPath = (qIdx >= 0) ? id.left(qIdx) : id;
    QString queryStr = (qIdx >= 0) ? id.mid(qIdx + 1) : QString();

    QString filePath = QUrl::fromPercentEncoding(encodedPath.toUtf8());
    QUrlQuery q(queryStr);

    MediaEditParams params;
    if (q.hasQueryItem("b")) params.brightness = q.queryItemValue("b").toDouble();
    if (q.hasQueryItem("c")) params.contrast = q.queryItemValue("c").toDouble();
    if (q.hasQueryItem("fl")) params.fillLight = q.queryItemValue("fl").toDouble();
    if (q.hasQueryItem("t")) params.warmth = q.queryItemValue("t").toDouble();
    if (q.hasQueryItem("ac")) params.autoContrast = (q.queryItemValue("ac") == "1");
    if (q.hasQueryItem("acl")) params.autoColor = (q.queryItemValue("acl") == "1");
    if (q.hasQueryItem("bw")) params.grayscale = (q.queryItemValue("bw") == "1");
    if (q.hasQueryItem("rot")) params.rotation = q.queryItemValue("rot").toInt();

    auto* response = new MediaImageResponse(this, filePath, params);
    m_pool.start(response, 10);
    return response;
}

void MediaImageProvider::cacheStats(qint64& usedKb, qint64& maxKb, int& itemCount) const {
    QMutexLocker lock(&m_cacheMutex);
    usedKb = m_baseCache.totalCost();
    maxKb = m_baseCache.maxCost();
    itemCount = m_baseCache.count();
}
