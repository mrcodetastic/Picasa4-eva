#pragma once

#include <QString>
#include <QVariantMap>

class MediaMetadataReader {
public:
    static QVariantMap readMetadata(const QString& fullPath, int mediaType);
    static bool hasEmbeddedGps(const QString& fullPath, int mediaType);
    static QString formatFileSize(qint64 bytes);
};
