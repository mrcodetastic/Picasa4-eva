#pragma once

#include <QColor>
#include <QImage>
#include <QString>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>
#include <atomic>
#include <functional>

class MediaImageProvider;

enum class CollageLayoutType {
    PicturePile = 0,
    Mosaic = 1,
    RegularGrid = 2
};

enum class CollageBorderStyle {
    None = 0,
    WhiteBorder = 1,
    Polaroid = 2
};

struct CollagePageFormat {
    QString key;
    QString label;
    QString description;
    double longSide = 4.0;
    double shortSide = 3.0;
};

struct CollagePhoto {
    qint64 mediaId = 0;
    QString fullPath;
    QString filename;
    QString thumbUrl;
    QString caption;
    int width = 1600;
    int height = 1200;
    int rotation = 0;        // 0, 90, 180, 270
    quint32 avgColor = 0xFF333333;
    QString editStackJson;

    double effectiveAspect() const {
        const int w = width > 0 ? width : 4;
        const int h = height > 0 ? height : 3;
        const int normRot = ((rotation % 360) + 360) % 360;
        if (normRot == 90 || normRot == 270) {
            return static_cast<double>(h) / static_cast<double>(w);
        }
        return static_cast<double>(w) / static_cast<double>(h);
    }
};

struct CollageSettings {
    CollageLayoutType layoutType = CollageLayoutType::PicturePile;
    QString pageFormatKey = QStringLiteral("Desktop4x3");
    bool landscape = true;
    CollageBorderStyle borderStyle = CollageBorderStyle::Polaroid;
    double gridSpacing = 0.015;   // Normalized fraction of sheet width (0.0 .. 0.06)
    bool shadows = true;
    bool showCaptions = false;
    QString backgroundMode = QStringLiteral("solid"); // "solid", "avgcolor", or "image"
    QColor backgroundColor = QColor(QStringLiteral("#1e293b"));
    QString backgroundPhotoPath;
    int backgroundPhotoRotation = 0;
    QString backgroundPhotoEditStack;
    double backgroundDim = 0.55;  // 0.0 .. 0.90
    bool backgroundBlur = true;
    quint32 seed = 1;

    static CollageSettings fromVariantMap(const QVariantMap& map);
};

// Resolution-independent node in sheet coordinates:
// Sheet width is always SHEET_UNITS (1024.0), sheet height is SHEET_UNITS / pageAspect.
struct CollageNode {
    qint64 mediaId = 0;
    QString fullPath;
    QString thumbUrl;
    QString caption;
    QString editStackJson;
    int photoRotation = 0;

    // Outer frame geometry in sheet units
    double x = 0.0;
    double y = 0.0;
    double width = 200.0;
    double height = 200.0;
    double angleDeg = 0.0;

    // Inner photo opening relative to outer frame (normalized 0..1 of node width/height)
    double photoNormX = 0.0;
    double photoNormY = 0.0;
    double photoNormW = 1.0;
    double photoNormH = 1.0;

    CollageBorderStyle borderStyle = CollageBorderStyle::None;
    bool cropToFill = true;

    QVariantMap toVariantMap() const;
};

struct CollageLayoutResult {
    QVector<CollageNode> nodes;
    double pageAspect = 4.0 / 3.0;
    double sheetWidth = 1024.0;
    double sheetHeight = 768.0;
};

class CollageEngine {
public:
    static constexpr double SHEET_UNITS = 1024.0;

    // Classic Picasa Polaroid & White Border ratios (from PicasaPy/frames.py)
    static constexpr double POLAROID_WIDTH_RATIO = 1.145;
    static constexpr double POLAROID_HEIGHT_RATIO = 1.374;
    static constexpr double POLAROID_MARGIN_RATIO = 0.0725;
    static constexpr double WHITE_BORDER_RATIO = 0.05;

    static QVector<CollagePageFormat> pageFormats();
    static double pageAspectRatio(const QString& formatKey, bool landscape);
    static QColor computeAverageColor(const QVector<CollagePhoto>& photos);

    static CollageLayoutResult buildLayout(const QVector<CollagePhoto>& photos,
                                           const CollageSettings& settings);

    static QImage renderToImage(const CollageLayoutResult& layout,
                                const CollageSettings& settings,
                                const QColor& resolvedBackground,
                                int outputWidth,
                                MediaImageProvider* mediaProvider,
                                const std::function<void(int, int, const QString&)>& progressCb,
                                const std::atomic_bool& cancelRequested);
};
