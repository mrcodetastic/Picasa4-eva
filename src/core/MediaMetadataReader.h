#pragma once

#include <QDateTime>
#include <QString>
#include <QVariantMap>

class MediaMetadataReader {
public:
    struct ScanMetadata {
        qint64 dateTaken = 0; // Unix epoch seconds (0 if unavailable)
        bool hasGps = false;
        double gpsLat = 0.0;
        double gpsLon = 0.0;
        int width = 0;
        int height = 0;
        QString fileFingerprint;
        QString metadataJson;
    };

    static QVariantMap readMetadata(const QString& fullPath, int mediaType);
    static ScanMetadata readScanMetadata(const QString& fullPath, int mediaType, qint64 fallbackMtime = 0);
    static QString serializeMetadataJson(const QVariantMap& metadata);
    static QVariantMap buildMetadataFromCache(const QString& fullPath, int mediaType,
                                              qint64 fileSize, qint64 fileMtime,
                                              int width, int height, qint64 dateTaken,
                                              bool hasGps, const QString& metadataJson,
                                              bool* isCompleteOut = nullptr,
                                              double gpsLat = 0.0, double gpsLon = 0.0);
    static QDateTime extractDateFromFilename(const QString& filename);
    static bool hasEmbeddedGps(const QString& fullPath, int mediaType);
    static QString formatFileSize(qint64 bytes);
};
