#pragma once

#include <QImage>
#include <QString>

namespace WinImageDecoder {
// Uses Windows Shell IShellItemImageFactory (supports HEIC/HEIF and HVC1/HEVC video thumbnails natively on Windows).
QImage loadShellThumbnail(const QString& filePath, int targetSize);

// Uses Windows Imaging Component (WIC) for full-resolution image decoding (supports HEIC/HEIF natively on Windows).
QImage loadWicImage(const QString& filePath);
}
