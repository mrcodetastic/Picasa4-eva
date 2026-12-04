#pragma once

#include <QDateTime>
#include <QString>
#include <QVariantMap>

class MediaMetadataReader {
public:
    struct ScanMetadata {
        qint64 dateTaken = 0; // Unix epoch seconds (0 if unavailable)
        bool hasGps = false;
    };

    static QVariantMap readMetadata(const QString& fullPath, int mediaType);
    static ScanMetadata readScanMetadata(const QString& fullPath, int mediaType, qint64 fallbackMtime = 0);
    static QDateTime extractDateFromFilename(const QString& filename);
    static bool hasEmbeddedGps(const QString& fullPath, int mediaType);
    static QString formatFileSize(qint64 bytes);
};
