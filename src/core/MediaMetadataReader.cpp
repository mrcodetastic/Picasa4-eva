#include "MediaMetadataReader.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QtEndian>
#include <cmath>

namespace {

quint16 readU16(const QByteArray& data, int offset, bool littleEndian) {
    if (offset < 0 || offset + 2 > data.size()) return 0;
    const uchar* p = reinterpret_cast<const uchar*>(data.constData() + offset);
    return littleEndian ? qFromLittleEndian<quint16>(p) : qFromBigEndian<quint16>(p);
}

quint32 readU32(const QByteArray& data, int offset, bool littleEndian) {
    if (offset < 0 || offset + 4 > data.size()) return 0;
    const uchar* p = reinterpret_cast<const uchar*>(data.constData() + offset);
    return littleEndian ? qFromLittleEndian<quint32>(p) : qFromBigEndian<quint32>(p);
}

double readRational(const QByteArray& data, int offset, bool littleEndian) {
    if (offset < 0 || offset + 8 > data.size()) return 0.0;
    quint32 num = readU32(data, offset, littleEndian);
    quint32 den = readU32(data, offset + 4, littleEndian);
    return den != 0 ? static_cast<double>(num) / static_cast<double>(den) : 0.0;
}

QString readAscii(const QByteArray& data, int tiffStart, int entryOffset, quint32 count, bool littleEndian) {
    int valOffset = (count <= 4)
        ? (entryOffset + 8)
        : (tiffStart + static_cast<int>(readU32(data, entryOffset + 8, littleEndian)));
    if (valOffset < 0 || valOffset >= data.size()) return {};
    int len = qMin(static_cast<int>(count), data.size() - valOffset);
    QByteArray raw = data.mid(valOffset, len);
    int nul = raw.indexOf('\0');
    if (nul >= 0) raw.truncate(nul);
    return QString::fromLatin1(raw).trimmed();
}

void parseIfd(const QByteArray& data, int tiffStart, int ifdRelOffset, bool littleEndian,
              QVariantMap& out, int& exifIfdRel, int& gpsIfdRel) {
    int ifdOffset = tiffStart + ifdRelOffset;
    if (ifdOffset < tiffStart || ifdOffset + 2 > data.size()) return;
    quint16 count = readU16(data, ifdOffset, littleEndian);
    int pos = ifdOffset + 2;

    for (quint16 i = 0; i < count; ++i) {
        int entry = pos + i * 12;
        if (entry + 12 > data.size()) break;

        quint16 tag = readU16(data, entry, littleEndian);
        quint16 type = readU16(data, entry + 2, littleEndian);
        quint32 numVals = readU32(data, entry + 4, littleEndian);

        switch (tag) {
            case 0x010F: // Make
                if (type == 2) out["cameraMake"] = readAscii(data, tiffStart, entry, numVals, littleEndian);
                break;
            case 0x0110: // Model
                if (type == 2) out["cameraModel"] = readAscii(data, tiffStart, entry, numVals, littleEndian);
                break;
            case 0x0112: // Orientation
                if (type == 3) out["orientation"] = static_cast<int>(readU16(data, entry + 8, littleEndian));
                break;
            case 0x0132: // DateTime
                if (type == 2 && !out.contains("dateTaken")) {
                    out["dateTaken"] = readAscii(data, tiffStart, entry, numVals, littleEndian);
                }
                break;
            case 0x9003: // DateTimeOriginal
                if (type == 2) out["dateTaken"] = readAscii(data, tiffStart, entry, numVals, littleEndian);
                break;
            case 0x829A: // ExposureTime
                if (type == 5) {
                    int off = tiffStart + static_cast<int>(readU32(data, entry + 8, littleEndian));
                    quint32 num = readU32(data, off, littleEndian);
                    quint32 den = readU32(data, off + 4, littleEndian);
                    if (num > 0 && den > 0) {
                        if (num < den) {
                            int denom = qRound(static_cast<double>(den) / static_cast<double>(num));
                            out["shutterSpeed"] = QString("1/%1s").arg(denom);
                        } else {
                            out["shutterSpeed"] = QString("%1s").arg(static_cast<double>(num) / den, 0, 'g', 3);
                        }
                    }
                }
                break;
            case 0x829D: // FNumber
                if (type == 5) {
                    int off = tiffStart + static_cast<int>(readU32(data, entry + 8, littleEndian));
                    double f = readRational(data, off, littleEndian);
                    if (f > 0.0) out["aperture"] = QString("f/%1").arg(f, 0, 'f', 1);
                }
                break;
            case 0x8827: // ISOSpeedRatings
                if (type == 3) {
                    int iso = static_cast<int>(readU16(data, entry + 8, littleEndian));
                    if (iso > 0) out["iso"] = QString("ISO %1").arg(iso);
                }
                break;
            case 0x920A: // FocalLength
                if (type == 5) {
                    int off = tiffStart + static_cast<int>(readU32(data, entry + 8, littleEndian));
                    double fl = readRational(data, off, littleEndian);
                    if (fl > 0.0) out["focalLength"] = QString("%1mm").arg(fl, 0, 'f', 1);
                }
                break;
            case 0xA405: // FocalLengthIn35mmFilm
                if (type == 3) {
                    int fl35 = static_cast<int>(readU16(data, entry + 8, littleEndian));
                    if (fl35 > 0) out["focalLength35mm"] = QString("%1mm").arg(fl35);
                }
                break;
            case 0xA002: // PixelXDimension
                if (!out.contains("width") || out["width"].toInt() <= 0) {
                    int w = (type == 3) ? readU16(data, entry + 8, littleEndian) : static_cast<int>(readU32(data, entry + 8, littleEndian));
                    if (w > 0) out["width"] = w;
                }
                break;
            case 0xA003: // PixelYDimension
                if (!out.contains("height") || out["height"].toInt() <= 0) {
                    int h = (type == 3) ? readU16(data, entry + 8, littleEndian) : static_cast<int>(readU32(data, entry + 8, littleEndian));
                    if (h > 0) out["height"] = h;
                }
                break;
            case 0x8769: // ExifIFDPointer
                exifIfdRel = static_cast<int>(readU32(data, entry + 8, littleEndian));
                break;
            case 0x8825: // GPSInfoIFDPointer
                gpsIfdRel = static_cast<int>(readU32(data, entry + 8, littleEndian));
                break;
            default:
                break;
        }
    }
}

void parseGpsIfd(const QByteArray& data, int tiffStart, int gpsRelOffset, bool littleEndian, QVariantMap& out) {
    int ifdOffset = tiffStart + gpsRelOffset;
    if (ifdOffset < tiffStart || ifdOffset + 2 > data.size()) return;
    quint16 count = readU16(data, ifdOffset, littleEndian);
    int pos = ifdOffset + 2;

    QString latRef, lonRef;
    bool hasLat = false, hasLon = false;
    double lat = 0.0, lon = 0.0;

    for (quint16 i = 0; i < count; ++i) {
        int entry = pos + i * 12;
        if (entry + 12 > data.size()) break;
        quint16 tag = readU16(data, entry, littleEndian);
        quint16 type = readU16(data, entry + 2, littleEndian);
        quint32 numVals = readU32(data, entry + 4, littleEndian);

        if (tag == 0x0001 && type == 2) {
            latRef = readAscii(data, tiffStart, entry, numVals, littleEndian);
        } else if (tag == 0x0003 && type == 2) {
            lonRef = readAscii(data, tiffStart, entry, numVals, littleEndian);
        } else if (tag == 0x0002 && type == 5 && numVals >= 3) {
            int off = tiffStart + static_cast<int>(readU32(data, entry + 8, littleEndian));
            double d = readRational(data, off, littleEndian);
            double m = readRational(data, off + 8, littleEndian);
            double s = readRational(data, off + 16, littleEndian);
            lat = d + m / 60.0 + s / 3600.0;
            hasLat = true;
        } else if (tag == 0x0004 && type == 5 && numVals >= 3) {
            int off = tiffStart + static_cast<int>(readU32(data, entry + 8, littleEndian));
            double d = readRational(data, off, littleEndian);
            double m = readRational(data, off + 8, littleEndian);
            double s = readRational(data, off + 16, littleEndian);
            lon = d + m / 60.0 + s / 3600.0;
            hasLon = true;
        }
    }

    if (hasLat && hasLon) {
        if (latRef.compare("S", Qt::CaseInsensitive) == 0) lat = -lat;
        if (lonRef.compare("W", Qt::CaseInsensitive) == 0) lon = -lon;
        out["hasGps"] = true;
        out["gpsLat"] = lat;
        out["gpsLon"] = lon;
        out["gpsText"] = QString("%1, %2").arg(lat, 0, 'f', 5).arg(lon, 0, 'f', 5);
    }
}

void parseExifFromFile(const QString& fullPath, QVariantMap& out) {
    QFile file(fullPath);
    if (!file.open(QIODevice::ReadOnly)) return;

    // Read up to 256 KB from the beginning (covers JPEG APP1 and HEIC/HEIF Exif boxes)
    QByteArray header = file.read(262144);
    int exifPos = header.indexOf(QByteArray("Exif\0\0", 6));
    int tiffStart = -1;

    if (exifPos >= 0) {
        tiffStart = exifPos + 6;
    } else if (header.size() >= 8 && ((header[0] == 'I' && header[1] == 'I') || (header[0] == 'M' && header[1] == 'M'))) {
        // Raw TIFF file
        tiffStart = 0;
    }

    if (tiffStart < 0 || tiffStart + 8 > header.size()) return;

    bool littleEndian = false;
    if (header[tiffStart] == 'I' && header[tiffStart + 1] == 'I') {
        littleEndian = true;
    } else if (header[tiffStart] == 'M' && header[tiffStart + 1] == 'M') {
        littleEndian = false;
    } else {
        return;
    }

    if (readU16(header, tiffStart + 2, littleEndian) != 42) return;
    int firstIfd = static_cast<int>(readU32(header, tiffStart + 4, littleEndian));

    int exifIfdRel = -1;
    int gpsIfdRel = -1;
    parseIfd(header, tiffStart, firstIfd, littleEndian, out, exifIfdRel, gpsIfdRel);
    if (exifIfdRel > 0) {
        int dummy1 = -1, dummy2 = -1;
        parseIfd(header, tiffStart, exifIfdRel, littleEndian, out, dummy1, dummy2);
    }
    if (gpsIfdRel > 0) {
        parseGpsIfd(header, tiffStart, gpsIfdRel, littleEndian, out);
    }
}

void probeVideoMetadata(const QString& fullPath, QVariantMap& out) {
    QProcess proc;
    proc.start("ffprobe", {"-v", "quiet", "-print_format", "json", "-show_format", "-show_streams", fullPath});
    if (!proc.waitForFinished(1500) || proc.exitCode() != 0) return;

    QJsonDocument doc = QJsonDocument::fromJson(proc.readAllStandardOutput());
    if (!doc.isObject()) return;

    QJsonObject root = doc.object();
    QJsonObject fmt = root.value("format").toObject();
    if (fmt.contains("duration")) {
        double dur = fmt.value("duration").toString().toDouble();
        if (dur > 0.0) {
            int totalSec = qRound(dur);
            int mins = totalSec / 60;
            int secs = totalSec % 60;
            out["duration"] = QString("%1:%2").arg(mins).arg(secs, 2, 10, QChar('0'));
        }
    }

    QJsonArray streams = root.value("streams").toArray();
    for (const QJsonValue& v : streams) {
        QJsonObject s = v.toObject();
        if (s.value("codec_type").toString() == "video") {
            int w = s.value("width").toInt();
            int h = s.value("height").toInt();
            if (w > 0 && h > 0) {
                out["width"] = w;
                out["height"] = h;
            }
            QString codec = s.value("codec_name").toString().toUpper();
            if (!codec.isEmpty()) out["videoCodec"] = codec;
            break;
        }
    }
}

} // namespace

bool MediaMetadataReader::hasEmbeddedGps(const QString& fullPath, int mediaType) {
    if (mediaType == 0) {
        QVariantMap tmp;
        parseExifFromFile(fullPath, tmp);
        return tmp.value("hasGps", false).toBool();
    }
    // For MP4/MOV/3GP videos, check for QuickTime ISO 6709 location atom ("\xA9xyz" or "loci") in header/tail
    QFile file(fullPath);
    if (!file.open(QIODevice::ReadOnly)) return false;
    const QByteArray xyzAtom("\xA9xyz", 4);
    const QByteArray lociAtom("loci", 4);
    QByteArray head = file.read(131072);
    if (head.contains(xyzAtom) || head.contains(lociAtom)) return true;
    qint64 sz = file.size();
    if (sz > 131072) {
        file.seek(qMax<qint64>(0, sz - 131072));
        QByteArray tail = file.read(131072);
        if (tail.contains(xyzAtom) || tail.contains(lociAtom)) return true;
    }
    return false;
}

QString MediaMetadataReader::formatFileSize(qint64 bytes) {
    if (bytes < 1024) return QString("%1 B").arg(bytes);
    if (bytes < 1024 * 1024) return QString("%1 KB").arg(bytes / 1024.0, 0, 'f', 1);
    if (bytes < 1024LL * 1024 * 1024) return QString("%1 MB").arg(bytes / (1024.0 * 1024.0), 0, 'f', 1);
    return QString("%1 GB").arg(bytes / (1024.0 * 1024.0 * 1024.0), 0, 'f', 2);
}

QVariantMap MediaMetadataReader::readMetadata(const QString& fullPath, int mediaType) {
    QVariantMap out;
    QFileInfo fi(fullPath);
    out["filename"] = fi.fileName();
    out["fullPath"] = fullPath;
    out["folderName"] = fi.dir().dirName();
    out["fileExtension"] = fi.suffix().toUpper();
    out["fileType"] = (mediaType == 1) ? "Video" : "Image";
    out["fileSizeBytes"] = fi.size();
    out["fileSizeText"] = formatFileSize(fi.size());
    out["modifiedDate"] = fi.lastModified().toString("dd/MM/yyyy HH:mm:ss");
    out["hasGps"] = false;

    if (mediaType == 0) {
        QImageReader reader(fullPath);
        reader.setAutoTransform(true);
        QSize sz = reader.size();
        if (sz.isValid()) {
            out["width"] = sz.width();
            out["height"] = sz.height();
        }
        parseExifFromFile(fullPath, out);
    } else {
        probeVideoMetadata(fullPath, out);
    }

    int w = out.value("width", 0).toInt();
    int h = out.value("height", 0).toInt();
    if (w > 0 && h > 0) {
        out["dimensions"] = QString("%1x%2 pixels").arg(w).arg(h);
    }

    QString dateTaken = out.value("dateTaken").toString();
    if (dateTaken.size() >= 19 && dateTaken[4] == ':') {
        // Convert EXIF "YYYY:MM:DD HH:MM:SS" -> "DD/MM/YYYY HH:MM:SS"
        QDateTime dt = QDateTime::fromString(dateTaken.left(19), "yyyy:MM:dd HH:mm:ss");
        if (dt.isValid()) {
            out["displayDate"] = dt.toString("dd/MM/yyyy HH:mm:ss");
        }
    }
    if (!out.contains("displayDate")) {
        out["displayDate"] = out["modifiedDate"];
    }

    QString make = out.value("cameraMake").toString();
    QString model = out.value("cameraModel").toString();
    if (!make.isEmpty() && !model.isEmpty()) {
        out["camera"] = model.startsWith(make, Qt::CaseInsensitive) ? model : (make + " " + model);
    } else if (!model.isEmpty()) {
        out["camera"] = model;
    } else if (!make.isEmpty()) {
        out["camera"] = make;
    }

    return out;
}
