#include "CollageEngine.h"

#include "cache/MediaImageProvider.h"
#ifdef Q_OS_WIN
#include "cache/WinImageDecoder.h"
#endif

#include <QElapsedTimer>
#include <QFont>
#include <QFontMetrics>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QRectF>
#include <QTransform>

#include <algorithm>
#include <cmath>
#include <limits>
#include <memory>
#include <numeric>
#include <random>

namespace {

// Deterministic PRNG helper seeded from settings.seed
class Rng {
public:
    explicit Rng(quint32 seed) : m_eng(seed == 0 ? 0x9e3779b9u : seed) {}
    double uniform01() {
        return std::uniform_real_distribution<double>(0.0, 1.0)(m_eng);
    }
    int uniformInt(int lo, int hiInclusive) {
        if (hiInclusive <= lo) return lo;
        return std::uniform_int_distribution<int>(lo, hiInclusive)(m_eng);
    }
    template <typename T>
    void shuffle(QVector<T>& vec) {
        for (int i = vec.size() - 1; i > 0; --i) {
            int j = uniformInt(0, i);
            std::swap(vec[i], vec[j]);
        }
    }
private:
    std::mt19937 m_eng;
};

MediaEditParams parseEditParams(const QString& editJson, int rotation) {
    MediaEditParams p;
    p.rotation = ((rotation % 360) + 360) % 360;
    if (editJson.isEmpty()) return p;

    QJsonParseError err;
    const QJsonDocument doc = QJsonDocument::fromJson(editJson.toUtf8(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return p;

    const QJsonObject obj = doc.object();
    p.brightness = obj.value(QStringLiteral("brightness")).toDouble(0.0);
    p.contrast = obj.value(QStringLiteral("contrast")).toDouble(1.0);
    p.fillLight = obj.value(QStringLiteral("fillLight")).toDouble(0.0);
    p.warmth = obj.value(QStringLiteral("warmth")).toDouble(0.0);
    p.autoContrast = obj.value(QStringLiteral("autoContrast")).toBool(false);
    p.autoColor = obj.value(QStringLiteral("autoColor")).toBool(false);
    p.grayscale = obj.value(QStringLiteral("grayscale")).toBool(false);
    return p;
}

QImage loadPhotoForCollage(const CollageNode& node, MediaImageProvider* mediaProvider) {
    const MediaEditParams params = parseEditParams(node.editStackJson, node.photoRotation);
    if (mediaProvider) {
        QImage img = mediaProvider->renderImage(node.fullPath, params);
        if (!img.isNull()) return img;
    }

    QImageReader reader(node.fullPath);
    reader.setAutoTransform(true);
    QImage img = reader.read();
#ifdef Q_OS_WIN
    if (img.isNull()) {
        img = WinImageDecoder::loadWicImage(node.fullPath);
    }
#endif
    if (img.isNull()) return {};

    if (params.rotation != 0) {
        QTransform tf;
        tf.rotate(params.rotation);
        img = img.transformed(tf, Qt::SmoothTransformation);
    }
    return img;
}

// Compute inner photo opening in normalized [0..1] coordinates of the outer node frame.
void populateFrameGeometry(CollageNode& node, double photoW, double photoH, CollageBorderStyle border) {
    node.borderStyle = border;
    if (border == CollageBorderStyle::Polaroid) {
        const double outerW = photoW * CollageEngine::POLAROID_WIDTH_RATIO;
        const double outerH = photoH * CollageEngine::POLAROID_HEIGHT_RATIO;
        const double margin = photoW * CollageEngine::POLAROID_MARGIN_RATIO;
        node.width = std::max(outerW, photoW + 2.0 * margin);
        node.height = std::max(outerH, photoH + margin);
        node.photoNormX = margin / node.width;
        node.photoNormY = margin / node.height;
        node.photoNormW = photoW / node.width;
        node.photoNormH = photoH / node.height;
    } else if (border == CollageBorderStyle::WhiteBorder) {
        const double b = std::min(photoW, photoH) * CollageEngine::WHITE_BORDER_RATIO;
        node.width = photoW + 2.0 * b;
        node.height = photoH + 2.0 * b;
        node.photoNormX = b / node.width;
        node.photoNormY = b / node.height;
        node.photoNormW = photoW / node.width;
        node.photoNormH = photoH / node.height;
    } else {
        node.width = photoW;
        node.height = photoH;
        node.photoNormX = 0.0;
        node.photoNormY = 0.0;
        node.photoNormW = 1.0;
        node.photoNormH = 1.0;
    }
}

// ---------------------------------------------------------------------------
// Layout 1: Picture Pile (Mitchell's best-candidate sampling + fan rotation)
// ---------------------------------------------------------------------------
QVector<CollageNode> buildPicturePile(const QVector<CollagePhoto>& photos,
                                      const CollageSettings& settings,
                                      double sheetW,
                                      double sheetH) {
    QVector<CollageNode> nodes;
    const int n = photos.size();
    if (n == 0) return nodes;

    Rng rng(settings.seed);
    const double minSide = std::min(sheetW, sheetH);

    // Adaptive base size so 2-4 photos fill the canvas generously and 25+ stay legible
    double baseScale = 0.36;
    if (n == 1) {
        baseScale = 0.62;
    } else if (n <= 4) {
        baseScale = 0.44 - (n - 2) * 0.03;
    } else {
        baseScale = std::clamp(0.46 / std::pow(static_cast<double>(n), 0.24), 0.16, 0.38);
    }

    struct PlacedCenter {
        double cx;
        double cy;
    };
    QVector<PlacedCenter> placed;
    placed.reserve(n);

    constexpr int kCandidates = 5; // Mitchell best-candidate count (PicasaPy/pile.py)

    for (int i = 0; i < n; ++i) {
        const CollagePhoto& p = photos[i];

        // Gentle size decay across the pile for organic depth
        const double progress = (n > 1) ? static_cast<double>(i) / static_cast<double>(n - 1) : 0.0;
        const double decay = 1.0 - 0.12 * progress;
        const double targetMajor = minSide * baseScale * decay;

        double photoW = targetMajor;
        double photoH = targetMajor;

        if (settings.borderStyle == CollageBorderStyle::Polaroid) {
            // Classic Polaroid photo window is near-square (clamped aspect so panoramas still look iconic)
            const double rawAspect = p.effectiveAspect();
            const double polaroidAspect = std::clamp(rawAspect, 0.88, 1.15);
            if (polaroidAspect >= 1.0) {
                photoW = targetMajor;
                photoH = targetMajor / polaroidAspect;
            } else {
                photoH = targetMajor;
                photoW = targetMajor * polaroidAspect;
            }
        } else {
            const double aspect = std::clamp(p.effectiveAspect(), 0.45, 2.2);
            if (aspect >= 1.0) {
                photoW = targetMajor * 1.12;
                photoH = photoW / aspect;
            } else {
                photoH = targetMajor * 1.12;
                photoW = photoH * aspect;
            }
        }

        CollageNode node;
        node.mediaId = p.mediaId;
        node.fullPath = p.fullPath;
        node.thumbUrl = p.thumbUrl;
        node.caption = p.caption;
        node.editStackJson = p.editStackJson;
        node.photoRotation = p.rotation;
        node.cropToFill = (settings.borderStyle == CollageBorderStyle::Polaroid);
        populateFrameGeometry(node, photoW, photoH, settings.borderStyle);

        // Safe margin band so rotated frames stay mostly inside the sheet
        const double padX = std::min(sheetW * 0.42, node.width * 0.56 + sheetW * 0.03);
        const double padY = std::min(sheetH * 0.42, node.height * 0.56 + sheetH * 0.03);
        const double minX = padX;
        const double maxX = std::max(minX, sheetW - padX);
        const double minY = padY;
        const double maxY = std::max(minY, sheetH - padY);

        double bestCx = sheetW * 0.5;
        double bestCy = sheetH * 0.5;

        if (n == 1) {
            bestCx = sheetW * 0.5;
            bestCy = sheetH * 0.5;
        } else if (placed.isEmpty()) {
            bestCx = minX + (maxX - minX) * (0.25 + 0.5 * rng.uniform01());
            bestCy = minY + (maxY - minY) * (0.25 + 0.5 * rng.uniform01());
        } else {
            double bestMinDistSq = -1.0;
            for (int c = 0; c < kCandidates; ++c) {
                const double candX = minX + (maxX - minX) * rng.uniform01();
                const double candY = minY + (maxY - minY) * rng.uniform01();
                double minDistSq = std::numeric_limits<double>::max();
                for (const auto& prev : placed) {
                    const double dx = candX - prev.cx;
                    const double dy = candY - prev.cy;
                    const double d2 = dx * dx + dy * dy;
                    if (d2 < minDistSq) minDistSq = d2;
                }
                if (minDistSq > bestMinDistSq) {
                    bestMinDistSq = minDistSq;
                    bestCx = candX;
                    bestCy = candY;
                }
            }
        }

        placed.push_back({bestCx, bestCy});

        // Fan-out rotation modulated by horizontal position (inspired by PicasaPy/pile.py)
        const double normX = (sheetW > 0.0) ? (bestCx / sheetW) : 0.5;
        const double u = 0.35 + 0.65 * rng.uniform01();
        double angle = -36.0 * u * (0.08 - (normX - 0.5) * 0.72);
        // Add subtle organic jitter so center photos still have slight hand-placed tilt
        angle += (rng.uniform01() - 0.5) * 10.0;
        node.angleDeg = std::clamp(angle, -24.0, 24.0);

        node.x = bestCx - node.width * 0.5;
        node.y = bestCy - node.height * 0.5;
        nodes.push_back(node);
    }

    return nodes;
}

// ---------------------------------------------------------------------------
// Layout 2: Auto-Fitted Mosaic (Binary Guillotine Space-Partitioning Tree)
// Adapted from PicasaPy/packing.py
// ---------------------------------------------------------------------------
struct MosaicTree {
    bool isLeaf = true;
    int photoIndex = -1;
    bool sideBySide = true; // true: left|right (aspect = a1 + a2), false: top/bottom (aspect = a1*a2/(a1+a2))
    double aspect = 1.0;
    std::unique_ptr<MosaicTree> left;
    std::unique_ptr<MosaicTree> right;
};

std::unique_ptr<MosaicTree> buildGreedyTree(const QVector<int>& order,
                                            int begin,
                                            int end,
                                            const QVector<double>& aspects,
                                            double targetAspect,
                                            Rng& rng,
                                            bool randomizedSplits) {
    auto node = std::make_unique<MosaicTree>();
    const int count = end - begin;
    if (count <= 1) {
        node->isLeaf = true;
        node->photoIndex = order[begin];
        node->aspect = aspects[order[begin]];
        return node;
    }

    node->isLeaf = false;

    // Choose split point: balanced or slightly varied for exploration
    int mid = begin + count / 2;
    if (randomizedSplits && count > 2) {
        const int jitter = std::max(1, count / 4);
        const int lo = std::max(begin + 1, mid - jitter);
        const int hi = std::min(end - 1, mid + jitter);
        mid = rng.uniformInt(lo, hi);
    }

    // Decide cut orientation based on target aspect ratio (wide targets split side-by-side, tall split stacked)
    // With slight randomness when randomizedSplits is true to escape local minima.
    const double sumLeft = [&]() {
        double s = 0.0;
        for (int i = begin; i < mid; ++i) s += aspects[order[i]];
        return s;
    }();
    const double sumRight = [&]() {
        double s = 0.0;
        for (int i = mid; i < end; ++i) s += aspects[order[i]];
        return s;
    }();
    const double weightLeft = sumLeft / std::max(1e-9, sumLeft + sumRight);
    const double weightRight = 1.0 - weightLeft;

    bool chooseSideBySide = (targetAspect >= 1.0);
    if (randomizedSplits && rng.uniform01() < 0.25) {
        chooseSideBySide = !chooseSideBySide;
    }

    const double childTargetLeft = chooseSideBySide
        ? targetAspect * weightLeft
        : targetAspect / std::max(0.15, weightLeft);
    const double childTargetRight = chooseSideBySide
        ? targetAspect * weightRight
        : targetAspect / std::max(0.15, weightRight);

    node->left = buildGreedyTree(order, begin, mid, aspects, childTargetLeft, rng, randomizedSplits);
    node->right = buildGreedyTree(order, mid, end, aspects, childTargetRight, rng, randomizedSplits);

    const double a1 = node->left->aspect;
    const double a2 = node->right->aspect;
    const double aspectSide = a1 + a2;
    const double aspectStack = (a1 * a2) / std::max(1e-9, a1 + a2);

    const double errSide = std::abs(std::log(std::max(1e-6, aspectSide / targetAspect)));
    const double errStack = std::abs(std::log(std::max(1e-6, aspectStack / targetAspect)));

    node->sideBySide = (errSide <= errStack);
    node->aspect = node->sideBySide ? aspectSide : aspectStack;
    return node;
}

struct MosaicCell {
    int photoIndex = 0;
    QRectF rect;
};

void layoutMosaicTree(const MosaicTree* node, const QRectF& bounds, QVector<MosaicCell>& outCells) {
    if (!node) return;
    if (node->isLeaf) {
        outCells.push_back({node->photoIndex, bounds});
        return;
    }

    const double a1 = node->left->aspect;
    const double a2 = node->right->aspect;
    if (node->sideBySide) {
        const double frac = a1 / std::max(1e-9, a1 + a2);
        const double w1 = bounds.width() * frac;
        layoutMosaicTree(node->left.get(), QRectF(bounds.x(), bounds.y(), w1, bounds.height()), outCells);
        layoutMosaicTree(node->right.get(), QRectF(bounds.x() + w1, bounds.y(), bounds.width() - w1, bounds.height()), outCells);
    } else {
        // For stacked cells of equal width W, h1 = W/a1, h2 = W/a2 => h1/(h1+h2) = a2/(a1+a2)
        const double frac = a2 / std::max(1e-9, a1 + a2);
        const double h1 = bounds.height() * frac;
        layoutMosaicTree(node->left.get(), QRectF(bounds.x(), bounds.y(), bounds.width(), h1), outCells);
        layoutMosaicTree(node->right.get(), QRectF(bounds.x(), bounds.y() + h1, bounds.width(), bounds.height() - h1), outCells);
    }
}

// Cost = sum of wasted/cropped area ratio across all cells (0.0 is a mathematically perfect fit)
double evaluateMosaicCells(const QVector<MosaicCell>& cells,
                           const QVector<double>& aspects,
                           double totalArea) {
    double cost = 0.0;
    for (const auto& cell : cells) {
        const double cellW = cell.rect.width();
        const double cellH = cell.rect.height();
        if (cellW <= 1e-6 || cellH <= 1e-6) return 1e9;
        const double cellAspect = cellW / cellH;
        const double photoAspect = aspects[cell.photoIndex];
        // Ratio of wasted area when fitting photo inside cell (symmetric with cover crop loss)
        const double ratio = (cellAspect > photoAspect)
            ? (photoAspect / cellAspect)
            : (cellAspect / photoAspect);
        const double cellArea = cellW * cellH;
        cost += (1.0 - ratio) * (cellArea / std::max(1e-9, totalArea));
    }
    return cost;
}

QVector<CollageNode> buildMosaic(const QVector<CollagePhoto>& photos,
                                 const CollageSettings& settings,
                                 double sheetW,
                                 double sheetH) {
    QVector<CollageNode> nodes;
    const int n = photos.size();
    if (n == 0) return nodes;

    const double gap = std::clamp(settings.gridSpacing, 0.0, 0.06) * sheetW;
    const QRectF usable(gap, gap, std::max(10.0, sheetW - 2.0 * gap), std::max(10.0, sheetH - 2.0 * gap));
    const double targetAspect = usable.width() / std::max(1.0, usable.height());
    const double totalArea = usable.width() * usable.height();

    QVector<double> aspects(n);
    for (int i = 0; i < n; ++i) {
        aspects[i] = std::clamp(photos[i].effectiveAspect(), 0.25, 4.0);
    }

    QVector<int> baseOrder(n);
    std::iota(baseOrder.begin(), baseOrder.end(), 0);

    Rng rng(settings.seed);
    QVector<MosaicCell> bestCells;
    double bestCost = std::numeric_limits<double>::max();

    QElapsedTimer timer;
    timer.start();
    const int maxIterations = (n <= 2) ? 4 : 180;

    for (int iter = 0; iter < maxIterations; ++iter) {
        if (iter > 12 && timer.elapsed() > 140) break; // Keep UI instant (<140ms)

        QVector<int> order = baseOrder;
        if (iter > 0) {
            rng.shuffle(order);
        }

        auto tree = buildGreedyTree(order, 0, n, aspects, targetAspect, rng, iter > 0);
        QVector<MosaicCell> cells;
        cells.reserve(n);
        layoutMosaicTree(tree.get(), usable, cells);

        const double cost = evaluateMosaicCells(cells, aspects, totalArea);
        if (cost < bestCost) {
            bestCost = cost;
            bestCells = std::move(cells);
            if (bestCost < 1e-4) break;
        }
    }

    // Quick local swap refinement: swap photo assignments between cells if it reduces crop mismatch
    if (bestCells.size() >= 2) {
        bool improved = true;
        int passes = 0;
        while (improved && passes < 4) {
            improved = false;
            ++passes;
            for (int i = 0; i < bestCells.size(); ++i) {
                for (int j = i + 1; j < bestCells.size(); ++j) {
                    std::swap(bestCells[i].photoIndex, bestCells[j].photoIndex);
                    const double swappedCost = evaluateMosaicCells(bestCells, aspects, totalArea);
                    if (swappedCost + 1e-6 < bestCost) {
                        bestCost = swappedCost;
                        improved = true;
                    } else {
                        std::swap(bestCells[i].photoIndex, bestCells[j].photoIndex);
                    }
                }
            }
        }
    }

    const double halfGap = gap * 0.5;
    for (const auto& cell : bestCells) {
        const CollagePhoto& p = photos[cell.photoIndex];
        const QRectF inset = cell.rect.adjusted(halfGap, halfGap, -halfGap, -halfGap);

        CollageNode node;
        node.mediaId = p.mediaId;
        node.fullPath = p.fullPath;
        node.thumbUrl = p.thumbUrl;
        node.caption = p.caption;
        node.editStackJson = p.editStackJson;
        node.photoRotation = p.rotation;
        node.x = inset.x();
        node.y = inset.y();
        node.width = std::max(4.0, inset.width());
        node.height = std::max(4.0, inset.height());
        node.angleDeg = 0.0;
        node.borderStyle = CollageBorderStyle::None;
        node.cropToFill = true;
        node.photoNormX = 0.0;
        node.photoNormY = 0.0;
        node.photoNormW = 1.0;
        node.photoNormH = 1.0;
        nodes.push_back(node);
    }

    return nodes;
}

// ---------------------------------------------------------------------------
// Layout 3: Regular Grid (optimal rows x cols minimizing empty cells & aspect error)
// Adapted from PicasaPy/regular_grid.py
// ---------------------------------------------------------------------------
QVector<CollageNode> buildRegularGrid(const QVector<CollagePhoto>& photos,
                                      const CollageSettings& settings,
                                      double sheetW,
                                      double sheetH) {
    QVector<CollageNode> nodes;
    const int n = photos.size();
    if (n == 0) return nodes;

    const double gap = std::clamp(settings.gridSpacing, 0.0, 0.06) * sheetW;
    const double usableW = std::max(10.0, sheetW - 2.0 * gap);
    const double usableH = std::max(10.0, sheetH - 2.0 * gap);
    const double pageAspect = usableW / usableH;

    // Average photo aspect ratio so grid cells match the dominant photo orientation
    double avgAspect = 0.0;
    for (const auto& p : photos) {
        avgAspect += std::clamp(p.effectiveAspect(), 0.4, 2.5);
    }
    avgAspect /= static_cast<double>(n);

    int bestRows = 1;
    int bestCols = n;
    double bestScore = std::numeric_limits<double>::max();

    const int maxRows = std::min(n, 12);
    for (int rows = 1; rows <= maxRows; ++rows) {
        const int cols = (n + rows - 1) / rows;
        const int emptyCells = rows * cols - n;
        const double cellAspect = (pageAspect * rows) / static_cast<double>(cols);
        const double aspectErr = std::abs(std::log(std::max(1e-6, cellAspect / avgAspect)));
        const double emptyPenalty = static_cast<double>(emptyCells) / static_cast<double>(rows * cols);
        const double score = aspectErr * 1.4 + emptyPenalty * 1.8;
        if (score < bestScore) {
            bestScore = score;
            bestRows = rows;
            bestCols = cols;
        }
    }

    const double cellW = (usableW - gap * (bestCols - 1)) / static_cast<double>(bestCols);
    const double cellH = (usableH - gap * (bestRows - 1)) / static_cast<double>(bestRows);

    for (int i = 0; i < n; ++i) {
        const int r = i / bestCols;
        const int c = i % bestCols;
        const CollagePhoto& p = photos[i];

        CollageNode node;
        node.mediaId = p.mediaId;
        node.fullPath = p.fullPath;
        node.thumbUrl = p.thumbUrl;
        node.caption = p.caption;
        node.editStackJson = p.editStackJson;
        node.photoRotation = p.rotation;
        node.x = gap + c * (cellW + gap);
        node.y = gap + r * (cellH + gap);
        node.width = std::max(4.0, cellW);
        node.height = std::max(4.0, cellH);
        node.angleDeg = 0.0;
        node.borderStyle = CollageBorderStyle::None;
        node.cropToFill = true;
        node.photoNormX = 0.0;
        node.photoNormY = 0.0;
        node.photoNormW = 1.0;
        node.photoNormH = 1.0;
        nodes.push_back(node);
    }

    return nodes;
}

// Fast 3-pass separable box blur on an Alpha8 shadow buffer (approximates Gaussian blur)
void blurAlphaImage(QImage& alphaImg, int radius) {
    if (radius < 1 || alphaImg.isNull()) return;
    const int w = alphaImg.width();
    const int h = alphaImg.height();
    QVector<uchar> tmp(w * h);

    for (int pass = 0; pass < 3; ++pass) {
        // Horizontal pass
        for (int y = 0; y < h; ++y) {
            const uchar* src = alphaImg.constScanLine(y);
            uchar* dst = tmp.data() + y * w;
            int sum = 0;
            const int window = 2 * radius + 1;
            for (int x = -radius; x <= radius; ++x) {
                sum += src[std::clamp(x, 0, w - 1)];
            }
            for (int x = 0; x < w; ++x) {
                dst[x] = static_cast<uchar>(sum / window);
                const int outIdx = std::clamp(x - radius, 0, w - 1);
                const int inIdx = std::clamp(x + radius + 1, 0, w - 1);
                sum += src[inIdx] - src[outIdx];
            }
        }
        // Vertical pass
        for (int x = 0; x < w; ++x) {
            int sum = 0;
            const int window = 2 * radius + 1;
            for (int y = -radius; y <= radius; ++y) {
                sum += tmp[std::clamp(y, 0, h - 1) * w + x];
            }
            for (int y = 0; y < h; ++y) {
                alphaImg.scanLine(y)[x] = static_cast<uchar>(sum / window);
                const int outIdx = std::clamp(y - radius, 0, h - 1);
                const int inIdx = std::clamp(y + radius + 1, 0, h - 1);
                sum += tmp[inIdx * w + x] - tmp[outIdx * w + x];
            }
        }
    }
}

void drawSoftShadow(QPainter& painter, double rectW, double rectH, double blurPx, double offsetPx, int alpha) {
    if (blurPx < 1.0) return;

    // Render shadow at 1/2 resolution for speed and ultra-smooth blur
    constexpr double kDownscale = 0.5;
    const int pad = std::max(4, static_cast<int>(std::ceil(blurPx * 2.2 * kDownscale)));
    const int sw = std::max(4, static_cast<int>(std::round(rectW * kDownscale)));
    const int sh = std::max(4, static_cast<int>(std::round(rectH * kDownscale)));
    const int bufW = sw + 2 * pad;
    const int bufH = sh + 2 * pad;

    QImage mask(bufW, bufH, QImage::Format_Grayscale8);
    mask.fill(0);
    for (int y = pad; y < pad + sh; ++y) {
        std::memset(mask.scanLine(y) + pad, static_cast<uchar>(std::clamp(alpha, 0, 255)), sw);
    }

    const int blurRadius = std::max(1, static_cast<int>(std::round(blurPx * 0.55 * kDownscale)));
    blurAlphaImage(mask, blurRadius);

    QImage shadowRgba(bufW, bufH, QImage::Format_ARGB32_Premultiplied);
    for (int y = 0; y < bufH; ++y) {
        const uchar* mLine = mask.constScanLine(y);
        QRgb* dst = reinterpret_cast<QRgb*>(shadowRgba.scanLine(y));
        for (int x = 0; x < bufW; ++x) {
            dst[x] = qRgba(0, 0, 0, mLine[x]);
        }
    }

    const double padFull = pad / kDownscale;
    const QRectF targetRect(-rectW * 0.5 - padFull + offsetPx,
                            -rectH * 0.5 - padFull + offsetPx,
                            rectW + 2.0 * padFull,
                            rectH + 2.0 * padFull);
    painter.drawImage(targetRect, shadowRgba);
}

QRectF computeCoverSourceRect(const QSize& imgSize, const QRectF& destRect) {
    if (imgSize.isEmpty() || destRect.width() <= 0.0 || destRect.height() <= 0.0) {
        return QRectF(0, 0, imgSize.width(), imgSize.height());
    }
    const double imgAspect = static_cast<double>(imgSize.width()) / static_cast<double>(imgSize.height());
    const double dstAspect = destRect.width() / destRect.height();

    if (imgAspect > dstAspect) {
        const double cropW = imgSize.height() * dstAspect;
        const double x = (imgSize.width() - cropW) * 0.5;
        return QRectF(x, 0.0, cropW, imgSize.height());
    }
    const double cropH = imgSize.width() / dstAspect;
    const double y = (imgSize.height() - cropH) * 0.5;
    return QRectF(0.0, y, imgSize.width(), cropH);
}

// Fast 3-pass separable box blur on an RGB32 image for soft photo backgrounds
void blurRgbImage(QImage& img, int radius) {
    if (radius < 1 || img.isNull()) return;
    if (img.format() != QImage::Format_RGB32 && img.format() != QImage::Format_ARGB32) {
        img = img.convertToFormat(QImage::Format_RGB32);
    }
    const int w = img.width();
    const int h = img.height();
    QVector<QRgb> tmp(w * h);
    const int window = 2 * radius + 1;

    for (int pass = 0; pass < 3; ++pass) {
        for (int y = 0; y < h; ++y) {
            const QRgb* src = reinterpret_cast<const QRgb*>(img.constScanLine(y));
            QRgb* dst = tmp.data() + y * w;
            int sumR = 0, sumG = 0, sumB = 0;
            for (int x = -radius; x <= radius; ++x) {
                const QRgb px = src[std::clamp(x, 0, w - 1)];
                sumR += qRed(px); sumG += qGreen(px); sumB += qBlue(px);
            }
            for (int x = 0; x < w; ++x) {
                dst[x] = qRgb(sumR / window, sumG / window, sumB / window);
                const QRgb outPx = src[std::clamp(x - radius, 0, w - 1)];
                const QRgb inPx = src[std::clamp(x + radius + 1, 0, w - 1)];
                sumR += qRed(inPx) - qRed(outPx);
                sumG += qGreen(inPx) - qGreen(outPx);
                sumB += qBlue(inPx) - qBlue(outPx);
            }
        }
        for (int x = 0; x < w; ++x) {
            int sumR = 0, sumG = 0, sumB = 0;
            for (int y = -radius; y <= radius; ++y) {
                const QRgb px = tmp[std::clamp(y, 0, h - 1) * w + x];
                sumR += qRed(px); sumG += qGreen(px); sumB += qBlue(px);
            }
            for (int y = 0; y < h; ++y) {
                reinterpret_cast<QRgb*>(img.scanLine(y))[x] = qRgb(sumR / window, sumG / window, sumB / window);
                const QRgb outPx = tmp[std::clamp(y - radius, 0, h - 1) * w + x];
                const QRgb inPx = tmp[std::clamp(y + radius + 1, 0, h - 1) * w + x];
                sumR += qRed(inPx) - qRed(outPx);
                sumG += qGreen(inPx) - qGreen(outPx);
                sumB += qBlue(inPx) - qBlue(outPx);
            }
        }
    }
}

} // namespace

// ---------------------------------------------------------------------------
// CollageSettings / CollageNode helpers
// ---------------------------------------------------------------------------
CollageSettings CollageSettings::fromVariantMap(const QVariantMap& map) {
    CollageSettings s;
    const int layoutInt = map.value(QStringLiteral("layoutType"), 0).toInt();
    if (layoutInt == 1) s.layoutType = CollageLayoutType::Mosaic;
    else if (layoutInt == 2) s.layoutType = CollageLayoutType::RegularGrid;
    else s.layoutType = CollageLayoutType::PicturePile;

    s.pageFormatKey = map.value(QStringLiteral("pageFormatKey"), QStringLiteral("Desktop4x3")).toString();
    s.landscape = map.value(QStringLiteral("landscape"), true).toBool();

    const int borderInt = map.value(QStringLiteral("borderStyle"), 2).toInt();
    if (borderInt == 0) s.borderStyle = CollageBorderStyle::None;
    else if (borderInt == 1) s.borderStyle = CollageBorderStyle::WhiteBorder;
    else s.borderStyle = CollageBorderStyle::Polaroid;

    s.gridSpacing = std::clamp(map.value(QStringLiteral("gridSpacing"), 0.015).toDouble(), 0.0, 0.06);
    s.shadows = map.value(QStringLiteral("shadows"), true).toBool();
    s.showCaptions = map.value(QStringLiteral("showCaptions"), false).toBool();
    s.backgroundMode = map.value(QStringLiteral("backgroundMode"), QStringLiteral("solid")).toString();
    const QString bgHex = map.value(QStringLiteral("backgroundColor"), QStringLiteral("#1e293b")).toString();
    QColor c(bgHex);
    if (c.isValid()) s.backgroundColor = c;
    s.backgroundPhotoPath = map.value(QStringLiteral("backgroundPhotoPath")).toString();
    s.backgroundPhotoRotation = map.value(QStringLiteral("backgroundPhotoRotation"), 0).toInt();
    s.backgroundPhotoEditStack = map.value(QStringLiteral("backgroundPhotoEditStack")).toString();
    s.backgroundDim = std::clamp(map.value(QStringLiteral("backgroundDim"), 0.55).toDouble(), 0.0, 0.90);
    s.backgroundBlur = map.value(QStringLiteral("backgroundBlur"), true).toBool();
    s.seed = map.value(QStringLiteral("seed"), 1).toUInt();
    return s;
}

QVariantMap CollageNode::toVariantMap() const {
    QVariantMap m;
    m[QStringLiteral("mediaId")] = mediaId;
    m[QStringLiteral("fullPath")] = fullPath;
    m[QStringLiteral("thumbUrl")] = thumbUrl;
    m[QStringLiteral("caption")] = caption;
    m[QStringLiteral("photoRotation")] = photoRotation;
    m[QStringLiteral("x")] = x;
    m[QStringLiteral("y")] = y;
    m[QStringLiteral("width")] = width;
    m[QStringLiteral("height")] = height;
    m[QStringLiteral("angleDeg")] = angleDeg;
    m[QStringLiteral("photoNormX")] = photoNormX;
    m[QStringLiteral("photoNormY")] = photoNormY;
    m[QStringLiteral("photoNormW")] = photoNormW;
    m[QStringLiteral("photoNormH")] = photoNormH;
    m[QStringLiteral("borderStyle")] = static_cast<int>(borderStyle);
    m[QStringLiteral("cropToFill")] = cropToFill;
    return m;
}

// ---------------------------------------------------------------------------
// CollageEngine public API
// ---------------------------------------------------------------------------
QVector<CollagePageFormat> CollageEngine::pageFormats() {
    return {
        {QStringLiteral("Desktop4x3"), QStringLiteral("4:3"), QStringLiteral("Standard Screen"), 4.0, 3.0},
        {QStringLiteral("HDTV16x9"), QStringLiteral("16:9"), QStringLiteral("Widescreen HD"), 16.0, 9.0},
        {QStringLiteral("Photo3x2"), QStringLiteral("3:2"), QStringLiteral("Classic Photo"), 3.0, 2.0},
        {QStringLiteral("4x6"), QStringLiteral("4 × 6"), QStringLiteral("Small Print"), 6.0, 4.0},
        {QStringLiteral("5x7"), QStringLiteral("5 × 7"), QStringLiteral("Large Print"), 7.0, 5.0},
        {QStringLiteral("8x10"), QStringLiteral("8 × 10"), QStringLiteral("Frame Print"), 10.0, 8.0},
        {QStringLiteral("A4"), QStringLiteral("A4"), QStringLiteral("Full Page"), 297.0, 210.0},
        {QStringLiteral("Square"), QStringLiteral("1:1"), QStringLiteral("Square"), 1.0, 1.0},
    };
}

double CollageEngine::pageAspectRatio(const QString& formatKey, bool landscape) {
    const auto formats = pageFormats();
    for (const auto& f : formats) {
        if (f.key == formatKey) {
            return landscape ? (f.longSide / f.shortSide) : (f.shortSide / f.longSide);
        }
    }
    return landscape ? (4.0 / 3.0) : (3.0 / 4.0);
}

QColor CollageEngine::computeAverageColor(const QVector<CollagePhoto>& photos) {
    if (photos.isEmpty()) return QColor(QStringLiteral("#334155"));

    quint64 sumR = 0, sumG = 0, sumB = 0;
    int count = 0;
    for (const auto& p : photos) {
        if (p.avgColor != 0) {
            sumR += qRed(p.avgColor);
            sumG += qGreen(p.avgColor);
            sumB += qBlue(p.avgColor);
            ++count;
        }
    }
    if (count == 0) return QColor(QStringLiteral("#334155"));
    return QColor(static_cast<int>(sumR / count),
                  static_cast<int>(sumG / count),
                  static_cast<int>(sumB / count));
}

CollageLayoutResult CollageEngine::buildLayout(const QVector<CollagePhoto>& photos,
                                               const CollageSettings& settings) {
    CollageLayoutResult res;
    res.pageAspect = pageAspectRatio(settings.pageFormatKey, settings.landscape);
    res.sheetWidth = SHEET_UNITS;
    res.sheetHeight = SHEET_UNITS / res.pageAspect;

    switch (settings.layoutType) {
        case CollageLayoutType::PicturePile:
            res.nodes = buildPicturePile(photos, settings, res.sheetWidth, res.sheetHeight);
            break;
        case CollageLayoutType::Mosaic:
            res.nodes = buildMosaic(photos, settings, res.sheetWidth, res.sheetHeight);
            break;
        case CollageLayoutType::RegularGrid:
            res.nodes = buildRegularGrid(photos, settings, res.sheetWidth, res.sheetHeight);
            break;
    }
    return res;
}

QImage CollageEngine::renderToImage(const CollageLayoutResult& layout,
                                    const CollageSettings& settings,
                                    const QColor& resolvedBackground,
                                    int outputWidth,
                                    MediaImageProvider* mediaProvider,
                                    const std::function<void(int, int, const QString&)>& progressCb,
                                    const std::atomic_bool& cancelRequested) {
    const int outW = std::clamp(outputWidth, 640, 8192);
    const int outH = std::max(320, static_cast<int>(std::round(outW / std::max(0.1, layout.pageAspect))));
    const double scale = static_cast<double>(outW) / layout.sheetWidth;

    QImage canvas(outW, outH, QImage::Format_RGB32);
    canvas.fill(resolvedBackground.isValid() ? resolvedBackground : QColor(QStringLiteral("#1e293b")));

    QPainter painter(&canvas);
    painter.setRenderHint(QPainter::Antialiasing, true);
    painter.setRenderHint(QPainter::SmoothPixmapTransform, true);
    painter.setRenderHint(QPainter::TextAntialiasing, true);

    // Optional photo-as-background (cover-cropped, softly blurred, and dimmed)
    if (settings.backgroundMode == QStringLiteral("image") && !settings.backgroundPhotoPath.isEmpty()) {
        CollageNode bgProxy;
        bgProxy.fullPath = settings.backgroundPhotoPath;
        bgProxy.photoRotation = settings.backgroundPhotoRotation;
        bgProxy.editStackJson = settings.backgroundPhotoEditStack;
        QImage bgImg = loadPhotoForCollage(bgProxy, mediaProvider);
        if (!bgImg.isNull()) {
            const QRectF canvasRect(0.0, 0.0, outW, outH);
            const QRectF srcRect = computeCoverSourceRect(bgImg.size(), canvasRect);
            if (settings.backgroundBlur) {
                QImage cropped = bgImg.copy(srcRect.toAlignedRect());
                const int blurW = std::min(360, outW);
                const int blurH = std::max(1, static_cast<int>(std::round(blurW / std::max(0.1, layout.pageAspect))));
                QImage small = cropped.scaled(blurW, blurH, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
                blurRgbImage(small, 7);
                painter.drawImage(canvasRect, small);
            } else {
                painter.drawImage(canvasRect, bgImg, srcRect);
            }
            const int dimAlpha = std::clamp(static_cast<int>(std::round(settings.backgroundDim * 255.0)), 0, 240);
            if (dimAlpha > 0) {
                painter.fillRect(canvasRect, QColor(0, 0, 0, dimAlpha));
            }
        }
    }

    const int total = layout.nodes.size();
    for (int i = 0; i < total; ++i) {
        if (cancelRequested.load()) {
            return {};
        }

        const CollageNode& node = layout.nodes[i];
        if (progressCb) {
            progressCb(i, total, QStringLiteral("Rendering photo %1 of %2...").arg(i + 1).arg(total));
        }

        QImage photoImg = loadPhotoForCollage(node, mediaProvider);

        const double pxW = node.width * scale;
        const double pxH = node.height * scale;
        const double centerX = (node.x + node.width * 0.5) * scale;
        const double centerY = (node.y + node.height * 0.5) * scale;

        painter.save();
        painter.translate(centerX, centerY);
        if (!qFuzzyIsNull(node.angleDeg)) {
            painter.rotate(node.angleDeg);
        }

        // 1. Soft drop shadow
        if (settings.shadows) {
            const double blurPx = std::clamp(std::min(pxW, pxH) * 0.045, 4.0, 28.0);
            const double offsetPx = std::clamp(blurPx * 0.35, 2.0, 12.0);
            drawSoftShadow(painter, pxW, pxH, blurPx, offsetPx, 115);
        }

        const QRectF outerRect(-pxW * 0.5, -pxH * 0.5, pxW, pxH);

        // 2. Paper frame background (Polaroid or White Border)
        if (node.borderStyle == CollageBorderStyle::Polaroid) {
            painter.fillRect(outerRect, QColor(QStringLiteral("#f8f7f4")));
            painter.setPen(QPen(QColor(0, 0, 0, 34), std::max(1.0, scale * 0.9)));
            painter.drawRect(outerRect);
        } else if (node.borderStyle == CollageBorderStyle::WhiteBorder) {
            painter.fillRect(outerRect, Qt::white);
            painter.setPen(QPen(QColor(0, 0, 0, 28), std::max(1.0, scale * 0.8)));
            painter.drawRect(outerRect);
        }

        // 3. Photo opening rect
        const QRectF photoRect(outerRect.x() + node.photoNormX * pxW,
                               outerRect.y() + node.photoNormY * pxH,
                               node.photoNormW * pxW,
                               node.photoNormH * pxH);

        if (!photoImg.isNull()) {
            painter.save();
            painter.setClipRect(photoRect);
            if (node.cropToFill) {
                const QRectF srcRect = computeCoverSourceRect(photoImg.size(), photoRect);
                painter.drawImage(photoRect, photoImg, srcRect);
            } else {
                const QSizeF fitted = QSizeF(photoImg.size()).scaled(photoRect.size(), Qt::KeepAspectRatio);
                const QRectF fitRect(photoRect.center().x() - fitted.width() * 0.5,
                                     photoRect.center().y() - fitted.height() * 0.5,
                                     fitted.width(),
                                     fitted.height());
                painter.drawImage(fitRect, photoImg);
            }
            painter.restore();
        } else {
            painter.fillRect(photoRect, QColor(QStringLiteral("#cbd5e1")));
        }

        // Subtle inner rim around photo opening for Polaroid realism
        if (node.borderStyle == CollageBorderStyle::Polaroid) {
            painter.setPen(QPen(QColor(0, 0, 0, 32), std::max(1.0, scale * 0.7)));
            painter.drawRect(photoRect);

            // Optional Polaroid caption in the bottom chin
            if (settings.showCaptions && !node.caption.isEmpty()) {
                const double chinTop = photoRect.bottom();
                const double chinH = outerRect.bottom() - chinTop;
                if (chinH > 8.0) {
                    const QRectF captionRect(photoRect.left(),
                                             chinTop + chinH * 0.14,
                                             photoRect.width(),
                                             chinH * 0.72);
                    QFont font(QStringLiteral("Segoe Print"));
                    font.setStyleHint(QFont::SansSerif);
                    font.setPixelSize(std::max(10, static_cast<int>(std::round(chinH * 0.34))));
                    painter.setFont(font);
                    painter.setPen(QColor(QStringLiteral("#475569")));
                    const QFontMetrics fm(font);
                    const QString elided = fm.elidedText(node.caption, Qt::ElideRight,
                                                         static_cast<int>(captionRect.width()));
                    painter.drawText(captionRect, Qt::AlignCenter, elided);
                }
            }
        }

        painter.restore();
    }

    if (progressCb) {
        progressCb(total, total, QStringLiteral("Saving collage image..."));
    }

    return canvas;
}
