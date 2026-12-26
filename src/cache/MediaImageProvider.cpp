#include "MediaImageProvider.h"
#include "WinImageDecoder.h"

#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QRunnable>
#include <QTransform>
#include <QUrl>
#include <QUrlQuery>
#include <algorithm>
#include <array>
#include <cmath>

MediaEditParams MediaEditParams::fromJson(const QString& editJson, int rot) {
    MediaEditParams p;
    p.rotation = ((rot % 360) + 360) % 360;
    if (editJson.isEmpty()) return p;

    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(editJson.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return p;

    const QJsonObject obj = doc.object();
    p.brightness = obj.value(QStringLiteral("brightness")).toDouble(0.0);
    p.contrast = obj.value(QStringLiteral("contrast")).toDouble(1.0);
    p.fillLight = obj.value(QStringLiteral("fillLight")).toDouble(0.0);
    p.highlights = obj.value(QStringLiteral("highlights")).toDouble(0.0);
    p.shadows = obj.value(QStringLiteral("shadows")).toDouble(0.0);
    p.saturation = obj.value(QStringLiteral("saturation")).toDouble(0.0);
    p.warmth = obj.value(QStringLiteral("warmth")).toDouble(0.0);
    p.feelingLucky = obj.value(QStringLiteral("feelingLucky")).toBool(false);
    p.autoContrast = obj.value(QStringLiteral("autoContrast")).toBool(false);
    p.autoColor = obj.value(QStringLiteral("autoColor")).toBool(false);
    p.grayscale = obj.value(QStringLiteral("grayscale")).toBool(false);
    return p;
}

bool MediaEditParams::hasEdits() const {
    return !qFuzzyIsNull(brightness) ||
           !qFuzzyCompare(contrast, 1.0) ||
           !qFuzzyIsNull(fillLight) ||
           !qFuzzyIsNull(highlights) ||
           !qFuzzyIsNull(shadows) ||
           !qFuzzyIsNull(saturation) ||
           !qFuzzyIsNull(warmth) ||
           feelingLucky ||
           autoContrast ||
           autoColor ||
           grayscale ||
           (((rotation % 360) + 360) % 360) != 0;
}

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

    void cancel() override {
        m_canceled.store(true, std::memory_order_release);
    }

    void run() override {
        if (!m_canceled.load(std::memory_order_acquire)) {
            m_image = m_provider->renderImage(m_filePath, m_params, &m_canceled);
        }
        emit finished();
    }

    QQuickTextureFactory* textureFactory() const override {
        return QQuickTextureFactory::textureFactoryForImage(m_image);
    }

private:
    MediaImageProvider* m_provider;
    QString m_filePath;
    MediaEditParams m_params;
    std::atomic<bool> m_canceled{false};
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

// Picasa 3 native 0.5% clip-point finder (ops_levels_analysis.py)
void computePicasaClipPoints(const std::array<int, 256>& hist, int totalSamples, int& loOut, int& hiOut) {
    const int threshold = qMax(1, static_cast<int>(std::lround(totalSamples * 0.005)));
    int acc = 0;
    loOut = 0;
    for (int i = 0; i < 256; ++i) {
        acc += hist[i];
        if (acc >= threshold) {
            loOut = i;
            break;
        }
    }
    acc = 0;
    hiOut = 255;
    for (int i = 255; i >= 0; --i) {
        acc += hist[i];
        if (acc >= threshold) {
            hiOut = i;
            break;
        }
    }
    if (hiOut <= loOut) {
        loOut = 0;
        hiOut = 255;
    }
}

// Picasa 3 3x3 chromatic adaptation auto-color (autocolor_matrix.py)
bool computePicasaAutoColorMatrix(const QImage& img, int32_t outMat16[3][3]) {
    const int w = img.width();
    const int h = img.height();
    const int total = w * h;
    if (total <= 0) return false;

    constexpr int kBins = 64;
    constexpr int kCenter = 32;
    std::array<int64_t, kBins * kBins> hist{};
    const int step = qMax(1, total / 160000);

    for (int y = 0; y < h; ++y) {
        const QRgb* line = reinterpret_cast<const QRgb*>(img.constScanLine(y));
        for (int x = 0; x < w; x += step) {
            const QRgb px = line[x];
            const int r = qRed(px);
            const int g = qGreen(px);
            const int b = qBlue(px);
            if (g < 32 || g > 224) continue;
            if (2 * r <= g || 2 * g <= r) continue;
            if (2 * b <= g || 2 * g <= b) continue;

            const int denomRG = qMax(1, qMin(r, g));
            const int numRG = 32 * (r - g);
            const int binR = std::clamp((numRG / denomRG) + kCenter, 0, kBins - 1);

            const int denomBG = qMax(1, qMin(b, g));
            const int numBG = 32 * (b - g);
            const int binB = std::clamp((numBG / denomBG) + kCenter, 0, kBins - 1);

            hist[binB * kBins + binR]++;
        }
    }

    int64_t totalWeight = 0;
    int64_t sumX = 0;
    int64_t sumY = 0;
    for (int row = 0; row < kBins; ++row) {
        for (int col = 0; col < kBins; ++col) {
            const int64_t count = hist[row * kBins + col];
            if (count == 0) continue;
            const int dist = qMax(std::abs(col - kCenter), std::abs(row - kCenter));
            const int64_t radius = qMax(0, kCenter - dist);
            const int64_t weight = (radius * radius * radius) >> 5;
            const int64_t weighted = (count * weight) >> 8;
            totalWeight += weighted;
            sumX += weighted * (col - kCenter);
            sumY += weighted * (row - kCenter);
        }
    }

    if (totalWeight == 0) return false;

    const int offsetX = std::clamp(static_cast<int>(sumX / totalWeight), -32, 32);
    const int offsetY = std::clamp(static_cast<int>(sumY / totalWeight), -32, 32);
    auto scaleGain = [](int offset) -> int {
        return (offset >= 0) ? ((32 + offset) * 4) : (16384 / ((32 - offset) * 4));
    };
    const int kR = std::clamp(scaleGain(offsetX), 0, 255);
    const int kG = 128;
    const int kB = std::clamp(scaleGain(offsetY), 0, 255);

    if (kR == 128 && kB == 128) return false;

    // Picasa 3 native 3x3 matrix M and its inverse M^-1
    static constexpr float M[3][3] = {
        { 1.9044f,  0.4508f, -0.3826f},
        {-0.0532f,  1.8018f,  0.1995f},
        { 0.0491f, -0.3057f,  1.8576f}
    };
    static constexpr float Minv[3][3] = {
        { 0.517999f, -0.111245f,  0.118678f},
        { 0.017014f,  0.542514f, -0.054771f},
        {-0.010893f,  0.092229f,  0.526165f}
    };

    const float L = static_cast<float>((77 * kR + 151 * kG + 28 * kB) >> 8);
    float P[3], Q[3], gVec[3];
    for (int i = 0; i < 3; ++i) {
        P[i] = Minv[i][0] * L + Minv[i][1] * L + Minv[i][2] * L;
        Q[i] = Minv[i][0] * kR + Minv[i][1] * kG + Minv[i][2] * kB;
        gVec[i] = (std::abs(Q[i]) > 1e-4f) ? (P[i] / Q[i]) : 1.0f;
    }

    // A = M * diag(gVec) * Minv in 16.16 fixed point
    for (int i = 0; i < 3; ++i) {
        for (int j = 0; j < 3; ++j) {
            float val = 0.0f;
            for (int k = 0; k < 3; ++k) {
                val += M[i][k] * gVec[k] * Minv[k][j];
            }
            outMat16[i][j] = static_cast<int32_t>(std::lround(val * 65536.0f));
        }
    }
    return true;
}

void applyEdits(QImage& img, const MediaEditParams& p, const std::atomic<bool>* canceled = nullptr) {
    auto isCanceled = [canceled]() {
        return canceled && canceled->load(std::memory_order_acquire);
    };
    if (isCanceled()) return;

    const bool hasSaturation = !qFuzzyIsNull(p.saturation);
    const bool needsPixelWork =
        !qFuzzyIsNull(p.brightness) ||
        !qFuzzyCompare(p.contrast, 1.0) ||
        !qFuzzyIsNull(p.fillLight) ||
        !qFuzzyIsNull(p.highlights) ||
        !qFuzzyIsNull(p.shadows) ||
        hasSaturation ||
        !qFuzzyIsNull(p.warmth) ||
        p.feelingLucky ||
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

    // 1. Picasa 3 Auto Color (3x3 chromatic adaptation matrix) runs before levels/tone LUTs
    if (p.autoColor) {
        int32_t mat[3][3];
        if (computePicasaAutoColorMatrix(img, mat)) {
            for (int y = 0; y < h; ++y) {
                if ((y & 63) == 0 && isCanceled()) return;
                QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
                for (int x = 0; x < w; ++x) {
                    const QRgb px = line[x];
                    const int r = qRed(px);
                    const int g = qGreen(px);
                    const int b = qBlue(px);
                    const int nr = clamp255((mat[0][0] * r + mat[0][1] * g + mat[0][2] * b + 32768) >> 16);
                    const int ng = clamp255((mat[1][0] * r + mat[1][1] * g + mat[1][2] * b + 32768) >> 16);
                    const int nb = clamp255((mat[2][0] * r + mat[2][1] * g + mat[2][2] * b + 32768) >> 16);
                    line[x] = qRgba(nr, ng, nb, qAlpha(px));
                }
            }
        }
    }
    if (isCanceled()) return;

    // 2. Histogram analysis for Feeling Lucky (30% union-blended stretch) & Auto Contrast (union stretch)
    int rLo = 0, rHi = 255, gLo = 0, gHi = 255, bLo = 0, bHi = 255;
    int uLo = 0, uHi = 255;

    if (p.feelingLucky || p.autoContrast) {
        std::array<int, 256> hr{}, hg{}, hb{};
        const int step = qMax(1, total / 120000);
        int samples = 0;
        for (int y = 0; y < h; ++y) {
            const QRgb* line = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            for (int x = 0; x < w; x += step) {
                const QRgb px = line[x];
                hr[qRed(px)]++;
                hg[qGreen(px)]++;
                hb[qBlue(px)]++;
                ++samples;
            }
        }
        computePicasaClipPoints(hr, samples, rLo, rHi);
        computePicasaClipPoints(hg, samples, gLo, gHi);
        computePicasaClipPoints(hb, samples, bLo, bHi);

        // Union bounds across R, G, B (zero color-cast shift)
        uLo = qMin(rLo, qMin(gLo, bLo));
        uHi = qMax(rHi, qMax(gHi, bHi));

        if (p.feelingLucky) {
            // Picasa 3 "I'm Feeling Lucky": blend per-channel clip points 30% toward the union
            constexpr double kLuckyBlend = 0.30;
            rLo = static_cast<int>(std::lround(rLo + kLuckyBlend * (uLo - rLo)));
            rHi = static_cast<int>(std::lround(rHi + kLuckyBlend * (uHi - rHi)));
            gLo = static_cast<int>(std::lround(gLo + kLuckyBlend * (uLo - gLo)));
            gHi = static_cast<int>(std::lround(gHi + kLuckyBlend * (uHi - gHi)));
            bLo = static_cast<int>(std::lround(bLo + kLuckyBlend * (uLo - bLo)));
            bHi = static_cast<int>(std::lround(bHi + kLuckyBlend * (uHi - bHi)));
        }
    }

    // 3. Build per-channel 256-entry LUTs for fast processing
    std::array<uchar, 256> lutR{}, lutG{}, lutB{};
    auto buildChannel = [&](std::array<uchar, 256>& lut, int cLo, int cHi, double warmShift) {
        const int cGain = (cHi > cLo) ? ((255 << 16) / (cHi - cLo)) : 65536;
        const int uGain = (uHi > uLo) ? ((255 << 16) / (uHi - uLo)) : 65536;
        for (int i = 0; i < 256; ++i) {
            double v = static_cast<double>(i);

            if (p.feelingLucky && cHi > cLo) {
                v = static_cast<double>(clamp255(((i - cLo) * cGain) >> 16));
            } else if (p.autoContrast && uHi > uLo) {
                v = static_cast<double>(clamp255(((i - uLo) * uGain) >> 16));
            }

            // Fill light lifts shadows smoothly
            if (p.fillLight > 0.001) {
                const double n = v / 255.0;
                const double lift = p.fillLight * 0.85 * std::pow(1.0 - n, 2.0) * n * 2.5;
                v = std::clamp((n + lift) * 255.0, 0.0, 255.0);
            }

            // Shadows adjustment (-0.5 deepens darks, +0.5 lifts darks; black stays anchored)
            if (!qFuzzyIsNull(p.shadows)) {
                const double n = v / 255.0;
                if (n < 0.65) {
                    const double t = 1.0 - (n / 0.65);
                    const double delta = p.shadows * 0.65 * t * t * n * 2.2;
                    v = std::clamp((n + delta) * 255.0, 0.0, 255.0);
                }
            }

            // Highlights adjustment (-0.5 recovers brights, +0.5 boosts brights; white stays anchored)
            if (!qFuzzyIsNull(p.highlights)) {
                const double n = v / 255.0;
                if (n > 0.35) {
                    const double t = (n - 0.35) / 0.65;
                    const double delta = p.highlights * 0.65 * t * t * (1.0 - n) * 2.2;
                    v = std::clamp((n + delta) * 255.0, 0.0, 255.0);
                }
            }

            // Contrast, Brightness & Warmth
            v = (v - 128.0) * p.contrast + 128.0 + (p.brightness * 255.0) + warmShift;
            lut[i] = static_cast<uchar>(clamp255(static_cast<int>(std::lround(v))));
        }
    };

    buildChannel(lutR, rLo, rHi, p.warmth * 36.0);
    buildChannel(lutG, gLo, gHi, p.warmth * 8.0);
    buildChannel(lutB, bLo, bHi, -p.warmth * 36.0);

    const int satScale = static_cast<int>(std::lround((1.0 + p.saturation) * 256.0));

    for (int y = 0; y < h; ++y) {
        if ((y & 63) == 0 && isCanceled()) return;
        QRgb* line = reinterpret_cast<QRgb*>(img.scanLine(y));
        for (int x = 0; x < w; ++x) {
            const QRgb px = line[x];
            int r = lutR[qRed(px)];
            int g = lutG[qGreen(px)];
            int b = lutB[qBlue(px)];
            if (p.grayscale) {
                const int lum = (77 * r + 150 * g + 29 * b) >> 8;
                line[x] = qRgba(lum, lum, lum, qAlpha(px));
            } else if (hasSaturation) {
                const int lum = (77 * r + 150 * g + 29 * b) >> 8;
                r = clamp255(lum + (((r - lum) * satScale) >> 8));
                g = clamp255(lum + (((g - lum) * satScale) >> 8));
                b = clamp255(lum + (((b - lum) * satScale) >> 8));
                line[x] = qRgba(r, g, b, qAlpha(px));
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

QImage MediaImageProvider::renderImage(const QString& filePath, const MediaEditParams& params,
                                       const std::atomic<bool>* canceled) {
    auto isCanceled = [canceled]() {
        return canceled && canceled->load(std::memory_order_acquire);
    };
    if (isCanceled()) return {};

    QImage img = loadBaseImage(filePath);
    if (img.isNull() || isCanceled()) return {};

    // Make a deep copy only if we are mutating pixels
    applyEdits(img, params, canceled);
    if (isCanceled()) return {};

    int rot = ((params.rotation % 360) + 360) % 360;
    if (rot != 0) {
        img = img.transformed(QTransform().rotate(rot), Qt::SmoothTransformation);
    }
    return isCanceled() ? QImage() : img;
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
    if (q.hasQueryItem("hl")) params.highlights = q.queryItemValue("hl").toDouble();
    if (q.hasQueryItem("sh")) params.shadows = q.queryItemValue("sh").toDouble();
    if (q.hasQueryItem("sat")) params.saturation = q.queryItemValue("sat").toDouble();
    if (q.hasQueryItem("t")) params.warmth = q.queryItemValue("t").toDouble();
    if (q.hasQueryItem("lucky")) params.feelingLucky = (q.queryItemValue("lucky") == "1");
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
