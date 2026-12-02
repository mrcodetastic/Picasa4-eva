#pragma once

#include <QObject>
#include <QVector>
#include <QString>
#include <atomic>
#include "db/DatabaseManager.h"

class HtmlGalleryExporter : public QObject {
    Q_OBJECT
public:
    explicit HtmlGalleryExporter(QObject* parent = nullptr);

    void exportCollectionAsync(const QString& galleryTitle,
                               const QVector<MediaRecord>& media,
                               const QString& outputFilePath,
                               int maxDimension = 1600,
                               int jpegQuality = 85);
    void cancel();

signals:
    void exportProgress(int current, int total, const QString& status);
    void exportFinished(bool success, const QString& outputPath, const QString& message);

private:
    std::atomic_bool m_cancelRequested{false};
};
