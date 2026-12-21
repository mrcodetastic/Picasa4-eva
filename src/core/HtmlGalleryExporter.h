#pragma once

#include <QObject>
#include <QThreadPool>
#include <QVector>
#include <QString>
#include <atomic>
#include "db/DatabaseManager.h"

class MediaImageProvider;

class HtmlGalleryExporter : public QObject {
    Q_OBJECT
public:
    explicit HtmlGalleryExporter(QObject* parent = nullptr);
    ~HtmlGalleryExporter() override;

    void exportCollectionAsync(const QString& galleryTitle,
                               const QVector<MediaRecord>& media,
                               const QString& outputFilePath,
                               int maxDimension = 1600,
                               int jpegQuality = 85,
                               MediaImageProvider* mediaProvider = nullptr);
    void cancel();
    void waitForFinished();

signals:
    void exportProgress(int current, int total, const QString& status);
    void exportFinished(bool success, const QString& outputPath, const QString& message);

private:
    std::atomic_bool m_cancelRequested{false};
    // Not the global pool, so that the destructor can join the worker.
    QThreadPool m_pool;
};
