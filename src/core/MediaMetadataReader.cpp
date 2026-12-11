#include "MediaMetadataReader.h"

#include <QBuffer>
#include <QCryptographicHash>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QProcess>
#include <QRegularExpression>
#include <QVector>
#include <QtEndian>
#include <cmath>

namespace {

// Reads an unsigned 16-bit integer from `data` at `offset` using the specified TIFF byte order.
// Returns 0 if `offset` is negative or fewer than 2 bytes remain in the buffer.
quint16 readU16(const QByteArray& data, int offset, bool littleEndian) {
    if (offset < 0 || offset + 2 > data.size()) return 0;
    const uchar* p = reinterpret_cast<const uchar*>(data.constData() + offset);
    return littleEndian ? qFromLittleEndian<quint16>(p) : qFromBigEndian<quint16>(p);
}

// Reads an unsigned 32-bit integer from `data` at `offset` using the specified TIFF byte order.
// Returns 0 if `offset` is negative or fewer than 4 bytes remain in the buffer.
quint32 readU32(const QByteArray& data, int offset, bool littleEndian) {
    if (offset < 0 || offset + 4 > data.size()) return 0;
    const uchar* p = reinterpret_cast<const uchar*>(data.constData() + offset);
    return littleEndian ? qFromLittleEndian<quint32>(p) : qFromBigEndian<quint32>(p);
}

// Reads an 8-byte TIFF unsigned rational (32-bit numerator / 32-bit denominator) at `offset`.
// Returns 0.0 when out of bounds or when the denominator is zero to avoid division by zero.
double readRational(const QByteArray& data, int offset, bool littleEndian) {
    if (offset < 0 || offset + 8 > data.size()) return 0.0;
    quint32 num = readU32(data, offset, littleEndian);
    quint32 den = readU32(data, offset + 4, littleEndian);
    return den != 0 ? static_cast<double>(num) / static_cast<double>(den) : 0.0;
}

// Reads an EXIF ASCII string tag from a 12-byte IFD entry:
// - If `count <= 4`, the characters are stored inline in the entry's 4-byte value field (entryOffset + 8).
// - Otherwise, the value field holds a TIFF-relative offset to the string data.
// Clamps to buffer bounds, truncates at the first NUL byte, and trims whitespace.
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

// Walks a TIFF Image File Directory (IFD) starting at `tiffStart + ifdRelOffset`:
// 1. Reads the 16-bit entry count and iterates each 12-byte tag entry within buffer bounds.
// 2. Decodes camera metadata (Make, Model, Orientation), capture timestamps (giving
//    DateTimeOriginal > DateTimeDigitized > DateTime precedence for `dateTaken`),
//    exposure settings (shutter speed, aperture, ISO, focal length / 35mm equiv), and
//    fallback pixel dimensions (PixelXDimension/PixelYDimension) into `out`.
// 3. Captures relative offsets to the Exif (0x8769) and GPS (0x8825) sub-IFDs for the caller.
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
                if (type == 2) {
                    const QString val = readAscii(data, tiffStart, entry, numVals, littleEndian);
                    if (!val.isEmpty()) {
                        out["exifDateTime"] = val;
                        if (!out.contains("dateTaken")) out["dateTaken"] = val;
                    }
                }
                break;
            case 0x9003: // DateTimeOriginal
                if (type == 2) {
                    const QString val = readAscii(data, tiffStart, entry, numVals, littleEndian);
                    if (!val.isEmpty()) {
                        out["exifDateTimeOriginal"] = val;
                        out["dateTaken"] = val;
                    }
                }
                break;
            case 0x9004: // DateTimeDigitized
                if (type == 2) {
                    const QString val = readAscii(data, tiffStart, entry, numVals, littleEndian);
                    if (!val.isEmpty()) {
                        out["exifDateTimeDigitized"] = val;
                        if (!out.contains("exifDateTimeOriginal")) out["dateTaken"] = val;
                    }
                }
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

// Walks the TIFF GPS Info sub-IFD to extract geographic coordinates:
// 1. Scans entries for hemisphere refs (GPSLatitudeRef 0x0001, GPSLongitudeRef 0x0003) and
//    3-rational DMS arrays (GPSLatitude 0x0002, GPSLongitude 0x0004), converting DMS to decimal degrees.
// 2. Negates latitude for South and longitude for West, validates finite [-90..90] / [-180..180]
//    bounds, and rejects Null Island (0, 0) placeholders before populating `hasGps`, `gpsLat`, `gpsLon`,
//    and formatted `gpsText` in `out`.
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
        const bool validRange = qIsFinite(lat) && qIsFinite(lon)
                                && lat >= -90.0 && lat <= 90.0
                                && lon >= -180.0 && lon <= 180.0;
        const bool isNullIsland = (qAbs(lat) < 1e-6 && qAbs(lon) < 1e-6);
        if (validRange && !isNullIsland) {
            out["hasGps"] = true;
            out["gpsLat"] = lat;
            out["gpsLon"] = lon;
            out["gpsText"] = QString("%1, %2").arg(lat, 0, 'f', 5).arg(lon, 0, 'f', 5);
        }
    }
}

// Parses a raw TIFF header and its EXIF/GPS directories starting at `tiffStart`:
// 1. Checks the 2-byte byte-order marker ("II" little-endian or "MM" big-endian) and magic number 42.
// 2. Reads the first IFD offset, parses IFD0 via `parseIfd`, and then follows any discovered
//    Exif sub-IFD (`parseIfd`) and GPS sub-IFD (`parseGpsIfd`) pointers.
bool parseTiffBuffer(const QByteArray& data, int tiffStart, QVariantMap& out) {
    if (tiffStart < 0 || tiffStart + 8 > data.size()) return false;

    bool littleEndian = false;
    if (data[tiffStart] == 'I' && data[tiffStart + 1] == 'I') {
        littleEndian = true;
    } else if (data[tiffStart] == 'M' && data[tiffStart + 1] == 'M') {
        littleEndian = false;
    } else {
        return false;
    }

    if (readU16(data, tiffStart + 2, littleEndian) != 42) return false;
    int firstIfd = static_cast<int>(readU32(data, tiffStart + 4, littleEndian));

    int exifIfdRel = -1;
    int gpsIfdRel = -1;
    parseIfd(data, tiffStart, firstIfd, littleEndian, out, exifIfdRel, gpsIfdRel);
    if (exifIfdRel > 0) {
        int dummy1 = -1, dummy2 = -1;
        parseIfd(data, tiffStart, exifIfdRel, littleEndian, out, dummy1, dummy2);
    }
    if (gpsIfdRel > 0) {
        parseGpsIfd(data, tiffStart, gpsIfdRel, littleEndian, out);
    }
    return true;
}

// Reads a variable-width big-endian unsigned integer (1..8 bytes) from `data` at `offset`.
// Used for ISO BMFF (HEIF/MP4) 64-bit box sizes and variable-width `iloc` offset/length fields.
quint64 readUintNBE(const QByteArray& data, int offset, int numBytes) {
    if (numBytes <= 0 || offset < 0 || offset + numBytes > data.size()) return 0;
    quint64 val = 0;
    for (int i = 0; i < numBytes; ++i) {
        val = (val << 8) | static_cast<uchar>(data[offset + i]);
    }
    return val;
}

// Parse ISO BMFF (HEIC/HEIF) meta -> iinf (Exif item_id) -> iloc (offset, length) -> TIFF payload
// 1. Walks top-level ISO BMFF boxes in `file` until it locates and loads the `meta` box (up to 4 MB).
// 2. Inside `meta`, scans `iinf`/`infe` entries to find the item ID whose type is "Exif", and saves
//    the `iloc` box payload.
// 3. Parses `iloc` item extents (handling versions 0-2 and variable field widths) to locate the
//    Exif item's absolute file offset and length, reads the raw item bytes, and strips the leading
//    4-byte TIFF header offset (or falls back to scanning for an "Exif\0\0" prefix) into `outTiff`.
bool extractHeifExifTiff(QFile& file, QByteArray& outTiff) {
    const qint64 fileSize = file.size();
    qint64 pos = 0;
    QByteArray metaBuf;

    while (pos + 8 <= fileSize) {
        if (!file.seek(pos)) break;
        QByteArray hdr = file.read(16);
        if (hdr.size() < 8) break;
        quint64 boxSize = readU32(hdr, 0, false);
        QByteArray boxType = hdr.mid(4, 4);
        int headerLen = 8;
        if (boxSize == 1) {
            if (hdr.size() < 16) break;
            boxSize = readUintNBE(hdr, 8, 8);
            headerLen = 16;
        } else if (boxSize == 0) {
            boxSize = static_cast<quint64>(fileSize - pos);
        }
        if (boxSize < static_cast<quint64>(headerLen) || pos + static_cast<qint64>(boxSize) > fileSize) break;

        if (boxType == "meta") {
            const qint64 payloadSize = static_cast<qint64>(boxSize) - headerLen;
            if (payloadSize > 4 && payloadSize <= 4 * 1024 * 1024) {
                file.seek(pos + headerLen);
                metaBuf = file.read(payloadSize);
            }
            break;
        }
        pos += static_cast<qint64>(boxSize);
    }

    if (metaBuf.size() < 12) return false;

    // meta is a FullBox: skip 4-byte version/flags
    quint32 exifItemId = 0;
    bool foundExifId = false;
    QByteArray ilocPayload;

    int mpos = 4;
    while (mpos + 8 <= metaBuf.size()) {
        quint32 sz = readU32(metaBuf, mpos, false);
        QByteArray type = metaBuf.mid(mpos + 4, 4);
        if (sz < 8 || mpos + static_cast<int>(sz) > metaBuf.size()) break;

        if (type == "iinf" && sz > 14) {
            int p = mpos + 8;
            int version = static_cast<uchar>(metaBuf[p]);
            p += 4; // version + flags
            quint32 entryCount = (version == 0) ? readU16(metaBuf, p, false) : readU32(metaBuf, p, false);
            p += (version == 0) ? 2 : 4;
            int iinfEnd = mpos + static_cast<int>(sz);
            for (quint32 i = 0; i < entryCount && p + 8 <= iinfEnd; ++i) {
                quint32 esz = readU32(metaBuf, p, false);
                QByteArray etype = metaBuf.mid(p + 4, 4);
                if (esz < 8 || p + static_cast<int>(esz) > iinfEnd) break;
                if (etype == "infe" && esz >= 20) {
                    int ep = p + 8;
                    int ev = static_cast<uchar>(metaBuf[ep]);
                    ep += 4;
                    if (ev == 2 && ep + 8 <= p + static_cast<int>(esz)) {
                        quint16 id = readU16(metaBuf, ep, false);
                        QByteArray itemType = metaBuf.mid(ep + 4, 4);
                        if (itemType == "Exif") { exifItemId = id; foundExifId = true; }
                    } else if (ev >= 3 && ep + 10 <= p + static_cast<int>(esz)) {
                        quint32 id = readU32(metaBuf, ep, false);
                        QByteArray itemType = metaBuf.mid(ep + 6, 4);
                        if (itemType == "Exif") { exifItemId = id; foundExifId = true; }
                    }
                }
                p += static_cast<int>(esz);
            }
        } else if (type == "iloc" && sz > 16) {
            ilocPayload = metaBuf.mid(mpos + 8, static_cast<int>(sz) - 8);
        }
        mpos += static_cast<int>(sz);
    }

    if (!foundExifId || ilocPayload.size() < 8) return false;

    int ip = 0;
    int version = static_cast<uchar>(ilocPayload[ip]);
    ip += 4; // version + flags
    int offsetSize = (static_cast<uchar>(ilocPayload[ip]) >> 4) & 0x0F;
    int lengthSize = static_cast<uchar>(ilocPayload[ip]) & 0x0F;
    int baseOffsetSize = (static_cast<uchar>(ilocPayload[ip + 1]) >> 4) & 0x0F;
    int indexSize = (version == 1 || version == 2) ? (static_cast<uchar>(ilocPayload[ip + 1]) & 0x0F) : 0;
    ip += 2;

    quint32 itemCount = (version < 2) ? readU16(ilocPayload, ip, false) : readU32(ilocPayload, ip, false);
    ip += (version < 2) ? 2 : 4;

    for (quint32 i = 0; i < itemCount && ip < ilocPayload.size(); ++i) {
        quint32 itemId = (version < 2) ? readU16(ilocPayload, ip, false) : readU32(ilocPayload, ip, false);
        ip += (version < 2) ? 2 : 4;
        if (version == 1 || version == 2) ip += 2; // construction_method
        ip += 2; // data_reference_index
        quint64 baseOffset = readUintNBE(ilocPayload, ip, baseOffsetSize);
        ip += baseOffsetSize;
        if (ip + 2 > ilocPayload.size()) break;
        quint16 extentCount = readU16(ilocPayload, ip, false);
        ip += 2;

        for (quint16 e = 0; e < extentCount; ++e) {
            if (version == 1 || version == 2) ip += indexSize;
            quint64 extOffset = readUintNBE(ilocPayload, ip, offsetSize);
            ip += offsetSize;
            quint64 extLen = readUintNBE(ilocPayload, ip, lengthSize);
            ip += lengthSize;

            if (itemId == exifItemId && extLen > 8 && extLen <= 2 * 1024 * 1024) {
                const qint64 absOff = static_cast<qint64>(baseOffset + extOffset);
                if (absOff >= 0 && absOff + static_cast<qint64>(extLen) <= fileSize) {
                    if (!file.seek(absOff)) return false;
                    QByteArray rawExif = file.read(static_cast<qint64>(extLen));
                    if (rawExif.size() < 8) return false;
                    // HEIF Exif item starts with 4-byte exif_tiff_header_offset
                    quint32 tiffRel = readU32(rawExif, 0, false);
                    int tiffOff = 4 + static_cast<int>(tiffRel);
                    if (tiffOff >= 4 && tiffOff + 8 <= rawExif.size()) {
                        outTiff = rawExif.mid(tiffOff);
                        return true;
                    }
                    int exifMagic = rawExif.indexOf(QByteArray("Exif\0\0", 6));
                    if (exifMagic >= 0 && exifMagic + 6 < rawExif.size()) {
                        outTiff = rawExif.mid(exifMagic + 6);
                        return true;
                    }
                }
            }
        }
    }
    return false;
}

// Standalone EXIF extractor that opens `fullPath` and tries four container layouts in order:
// 1. Scans the first 256 KB for an "Exif\0\0" APP1 marker (covers JPEG, WebP, PNG, etc.).
// 2. Checks for a raw TIFF header ("II" or "MM") at byte 0.
// 3. Detects ISO BMFF ("ftyp" at offset 4) and extracts the HEIC/HEIF Exif item via `extractHeifExifTiff`.
// 4. Falls back to scanning the last 256 KB of the file for trailing EXIF blocks.
void parseExifFromFile(const QString& fullPath, QVariantMap& out) {
    QFile file(fullPath);
    if (!file.open(QIODevice::ReadOnly)) return;

    // Read up to 256 KB from the beginning (covers JPEG APP1 and header-first files)
    QByteArray header = file.read(262144);
    int exifPos = header.indexOf(QByteArray("Exif\0\0", 6));
    if (exifPos >= 0 && parseTiffBuffer(header, exifPos + 6, out)) {
        return;
    }

    // Raw TIFF file
    if (header.size() >= 8 && ((header[0] == 'I' && header[1] == 'I') || (header[0] == 'M' && header[1] == 'M'))) {
        if (parseTiffBuffer(header, 0, out)) return;
    }

    // ISO BMFF (HEIC/HEIF): locate Exif item via meta -> iinf/iloc (handles Exif stored after mdat)
    if (header.size() >= 12 && header.mid(4, 4) == "ftyp") {
        QByteArray tiffBuf;
        if (extractHeifExifTiff(file, tiffBuf) && parseTiffBuffer(tiffBuf, 0, out)) {
            return;
        }
    }

    // Fallback: check tail 256 KB for trailing Exif blocks
    const qint64 sz = file.size();
    if (sz > 262144) {
        file.seek(qMax<qint64>(0, sz - 262144));
        QByteArray tail = file.read(262144);
        int tailExif = tail.indexOf(QByteArray("Exif\0\0", 6));
        if (tailExif >= 0) {
            parseTiffBuffer(tail, tailExif + 6, out);
        }
    }
}

// Parses ISO-8601 and space-separated video timestamp strings (trying Qt::ISODate, Qt::ISODateWithMs,
// and truncated 19-char "yyyy-MM-ddTHH:mm:ss" / "yyyy-MM-dd HH:mm:ss" formats).
// Returns an invalid QDateTime if parsing fails or the year falls outside [1970, 2100].
QDateTime parseIsoLikeDateTime(const QString& raw) {
    const QString s = raw.trimmed();
    if (s.isEmpty()) return {};
    QDateTime dt = QDateTime::fromString(s, Qt::ISODate);
    if (!dt.isValid()) dt = QDateTime::fromString(s, Qt::ISODateWithMs);
    if (!dt.isValid() && s.size() >= 19) {
        dt = QDateTime::fromString(s.left(19), "yyyy-MM-ddTHH:mm:ss");
    }
    if (!dt.isValid() && s.size() >= 19) {
        dt = QDateTime::fromString(s.left(19), "yyyy-MM-dd HH:mm:ss");
    }
    if (dt.isValid() && dt.date().year() >= 1970 && dt.date().year() <= 2100) {
        return dt;
    }
    return {};
}

// Fast native MP4/MOV/M4V/3GP capture date extractor (walks top-level boxes, skips mdat)
// 1. Steps through top-level ISO BMFF box headers on the already-open `file` until it finds `moov`
//    and loads its payload (capped at 16 MB).
// 2. Searches `moov` for a QuickTime "©day" creation-date atom (supporting both "data" sub-atoms
//    and Pascal-style length-prefixed strings) and parses it via `parseIsoLikeDateTime`.
// 3. Falls back to the `mvhd` Movie Header Box creation_time (32-bit v0 or 64-bit v1), converting
//    from the 1904-01-01 QuickTime epoch to Unix time and sanity-checking the year [1970, 2100].
QDateTime parseVideoDateFromOpenFile(QFile& file, qint64 fileSize) {
    qint64 pos = 0;
    QByteArray moovBuf;

    while (pos + 8 <= fileSize) {
        if (!file.seek(pos)) break;
        QByteArray hdr = file.read(16);
        if (hdr.size() < 8) break;
        quint64 boxSize = readU32(hdr, 0, false);
        QByteArray boxType = hdr.mid(4, 4);
        int headerLen = 8;
        if (boxSize == 1) {
            if (hdr.size() < 16) break;
            boxSize = readUintNBE(hdr, 8, 8);
            headerLen = 16;
        } else if (boxSize == 0) {
            boxSize = static_cast<quint64>(fileSize - pos);
        }
        if (boxSize < static_cast<quint64>(headerLen) || pos + static_cast<qint64>(boxSize) > fileSize) break;

        if (boxType == "moov") {
            const qint64 payloadSize = static_cast<qint64>(boxSize) - headerLen;
            if (payloadSize > 0 && payloadSize <= 16 * 1024 * 1024) {
                file.seek(pos + headerLen);
                moovBuf = file.read(payloadSize);
            }
            break;
        }
        pos += static_cast<qint64>(boxSize);
    }

    if (moovBuf.isEmpty()) return {};

    // 1. Check QuickTime "©day" or "com.apple.quicktime.creationdate" in moov
    QDateTime bestDt;
    const int dayIdx = moovBuf.indexOf(QByteArray("\xA9""day", 4));
    if (dayIdx >= 4 && dayIdx + 8 <= moovBuf.size()) {
        const quint32 atomSz = readU32(moovBuf, dayIdx - 4, false);
        if (atomSz > 12 && dayIdx - 4 + static_cast<int>(atomSz) <= moovBuf.size()) {
            const QByteArray payload = moovBuf.mid(dayIdx + 4, static_cast<int>(atomSz) - 8);
            // QuickTime string atom: 2-byte length + 2-byte lang + text, or "data" sub-atom
            int dataPos = payload.indexOf("data");
            if (dataPos >= 0 && dataPos + 12 < payload.size()) {
                bestDt = parseIsoLikeDateTime(QString::fromUtf8(payload.mid(dataPos + 12)));
            } else if (payload.size() > 4) {
                const quint16 strLen = readU16(payload, 0, false);
                if (strLen > 0 && 4 + strLen <= payload.size()) {
                    bestDt = parseIsoLikeDateTime(QString::fromUtf8(payload.mid(4, strLen)));
                }
            }
        }
    }
    if (bestDt.isValid()) return bestDt;

    // 2. Fallback to mvhd (Movie Header Box) creation_time (seconds since 1904-01-01 UTC)
    int mpos = 0;
    while (mpos + 8 <= moovBuf.size()) {
        quint32 sz = readU32(moovBuf, mpos, false);
        QByteArray type = moovBuf.mid(mpos + 4, 4);
        if (sz < 8 || mpos + static_cast<int>(sz) > moovBuf.size()) break;
        if (type == "mvhd" && sz >= 24) {
            int version = static_cast<uchar>(moovBuf[mpos + 8]);
            quint64 qtSecs = 0;
            if (version == 0 && sz >= 20) {
                qtSecs = readU32(moovBuf, mpos + 12, false);
            } else if (version == 1 && sz >= 28) {
                qtSecs = readUintNBE(moovBuf, mpos + 12, 8);
            }
            // Seconds between 1904-01-01 and 1970-01-01
            constexpr quint64 kQtEpochOffset = 2082844800ULL;
            if (qtSecs > kQtEpochOffset) {
                const qint64 unixSecs = static_cast<qint64>(qtSecs - kQtEpochOffset);
                QDateTime dt = QDateTime::fromSecsSinceEpoch(unixSecs);
                if (dt.isValid() && dt.date().year() >= 1970 && dt.date().year() <= 2100) {
                    return dt;
                }
            }
            break;
        }
        mpos += static_cast<int>(sz);
    }

    return {};
}

// Convenience wrapper that opens `fullPath` read-only and delegates to `parseVideoDateFromOpenFile`.
QDateTime parseVideoDateFromFile(const QString& fullPath) {
    QFile file(fullPath);
    if (!file.open(QIODevice::ReadOnly)) return {};
    return parseVideoDateFromOpenFile(file, file.size());
}

// Parses an ISO 6709 coordinate string (e.g., "+37.7749-122.4194/") via regex into decimal degrees.
// Rejects out-of-range coordinates ([-90..90], [-180..180]) and Null Island (0, 0).
bool parseIso6709Location(const QString& raw, double& latOut, double& lonOut) {
    static const QRegularExpression re(
        QStringLiteral("([+-]\\d+(?:\\.\\d+)?)([+-]\\d+(?:\\.\\d+)?)")
    );
    const QRegularExpressionMatch m = re.match(raw);
    if (!m.hasMatch()) return false;
    bool okLat = false, okLon = false;
    const double lat = m.captured(1).toDouble(&okLat);
    const double lon = m.captured(2).toDouble(&okLon);
    if (!okLat || !okLon) return false;
    if (lat < -90.0 || lat > 90.0 || lon < -180.0 || lon > 180.0) return false;
    if (qFuzzyIsNull(lat) && qFuzzyIsNull(lon)) return false;
    latOut = lat;
    lonOut = lon;
    return true;
}

// Scans a raw byte buffer for embedded QuickTime/MP4 GPS metadata:
// 1. Searches all occurrences of the "©xyz" atom tag and inspects up to 96 bytes following each tag.
// 2. If not found, searches for the "com.apple.quicktime.location.ISO6709" metadata key and inspects
//    up to 128 bytes after it.
// Delegates candidate snippets to `parseIso6709Location` and returns true on the first valid fix.
bool extractIso6709FromAtomBuffer(const QByteArray& buf, double& latOut, double& lonOut) {
    const QByteArray xyzAtom("\xA9xyz", 4);
    int pos = 0;
    while ((pos = buf.indexOf(xyzAtom, pos)) != -1) {
        // Check a small window after the atom tag for an ISO 6709 coordinate string
        const int start = pos + 4;
        const int len = qMin(96, buf.size() - start);
        if (len > 4) {
            const QString snippet = QString::fromLatin1(buf.mid(start, len));
            if (parseIso6709Location(snippet, latOut, lonOut)) {
                return true;
            }
        }
        pos += 4;
    }

    const QByteArray qtLocKey("com.apple.quicktime.location.ISO6709");
    pos = buf.indexOf(qtLocKey);
    if (pos != -1) {
        const int start = pos + qtLocKey.size();
        const int len = qMin(128, buf.size() - start);
        if (len > 4) {
            const QString snippet = QString::fromLatin1(buf.mid(start, len));
            if (parseIso6709Location(snippet, latOut, lonOut)) {
                return true;
            }
        }
    }
    return false;
}

// Standalone native video GPS extractor:
// Opens `fullPath`, scans the first 256 KB via `extractIso6709FromAtomBuffer`, and if no location
// is found in the header, seeks to and scans the last 256 KB (where trailing `moov` boxes live).
// Populates `hasGps`, `gpsLat`, `gpsLon`, and formatted `gpsText` in `out` when found.
bool parseVideoGpsFromFile(const QString& fullPath, QVariantMap& out) {
    QFile file(fullPath);
    if (!file.open(QIODevice::ReadOnly)) return false;

    double lat = 0.0, lon = 0.0;
    constexpr qint64 chunkSize = 262144; // 256 KB head & tail
    const QByteArray head = file.read(chunkSize);
    bool found = extractIso6709FromAtomBuffer(head, lat, lon);
    if (!found) {
        const qint64 sz = file.size();
        if (sz > chunkSize) {
            file.seek(qMax<qint64>(0, sz - chunkSize));
            const QByteArray tail = file.read(chunkSize);
            found = extractIso6709FromAtomBuffer(tail, lat, lon);
        }
    }

    if (found) {
        out["hasGps"] = true;
        out["gpsLat"] = lat;
        out["gpsLon"] = lon;
        out["gpsText"] = QString("%1, %2").arg(lat, 0, 'f', 5).arg(lon, 0, 'f', 5);
        return true;
    }
    return false;
}

// Invokes external `ffprobe` (with a 1.5 s timeout) to retrieve JSON format and stream metadata:
// 1. Extracts and formats `duration` as "M:SS" from format.duration.
// 2. Reads creation date (`com.apple.quicktime.creationdate` -> `creation_time`) and ISO 6709 GPS
//    tags (`com.apple.quicktime.location.ISO6709` -> `location` -> `location-eng`) from format.tags.
// 3. Iterates streams to capture pixel `width`, `height`, and uppercase `videoCodec` from the first
//    video stream.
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
    const QJsonObject tags = fmt.value("tags").toObject();
    QString videoDate = tags.value("com.apple.quicktime.creationdate").toString();
    if (videoDate.isEmpty()) videoDate = tags.value("creation_time").toString();
    if (!videoDate.isEmpty()) {
        out["videoCreationTime"] = videoDate;
    }

    QString locTag = tags.value("com.apple.quicktime.location.ISO6709").toString();
    if (locTag.isEmpty()) locTag = tags.value("location").toString();
    if (locTag.isEmpty()) locTag = tags.value("location-eng").toString();
    if (!locTag.isEmpty()) {
        double lat = 0.0, lon = 0.0;
        if (parseIso6709Location(locTag, lat, lon)) {
            out["hasGps"] = true;
            out["gpsLat"] = lat;
            out["gpsLon"] = lon;
            out["gpsText"] = QString("%1, %2").arg(lat, 0, 'f', 5).arg(lon, 0, 'f', 5);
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

// Parses a standard 19-character EXIF timestamp ("yyyy:MM:dd HH:mm:ss") and validates that the
// resulting year lies within [1970, 2100].
QDateTime parseExifDateString(const QString& raw) {
    if (raw.size() < 19) return {};
    // Standard EXIF format: "YYYY:MM:DD HH:MM:SS"
    QDateTime dt = QDateTime::fromString(raw.left(19), "yyyy:MM:dd HH:mm:ss");
    if (dt.isValid() && dt.date().year() >= 1970 && dt.date().year() <= 2100) {
        return dt;
    }
    return {};
}

// Selects the highest-priority valid capture timestamp from an EXIF map, checking
// `exifDateTimeOriginal`, `exifDateTimeDigitized`, `exifDateTime`, and `dateTaken` in order.
QDateTime extractExifDateTime(const QVariantMap& exif) {
    static const char* const keys[] = {
        "exifDateTimeOriginal",
        "exifDateTimeDigitized",
        "exifDateTime",
        "dateTaken"
    };
    for (const char* key : keys) {
        QDateTime dt = parseExifDateString(exif.value(QLatin1String(key)).toString());
        if (dt.isValid()) return dt;
    }
    return {};
}

} // namespace

// Fallback capture-date parser that matches the file's base name (without extension) against an
// ordered list of regex patterns (e.g., YYYYMMDD_HHMMSS with optional prefixes/suffixes).
// Validates the extracted year [1970, 2100], calendar date, and clock time before returning.
QDateTime MediaMetadataReader::extractDateFromFilename(const QString& filename) {
    struct FilenameDatePattern {
        QRegularExpression regex;
        // Capture group indices: year, month, day, hour, minute, second (-1 if omitted)
        int yearGroup;
        int monthGroup;
        int dayGroup;
        int hourGroup;
        int minuteGroup;
        int secondGroup;
    };

    // Extensible list of filename date regexes tried in order when EXIF capture date is unavailable.
    // New patterns can be appended here over time.
    static const QVector<FilenameDatePattern> patterns = {
        // YYYYMMDD_HHMMSS... (ignores any trailing sub-second digits, counters, or suffixes)
        // e.g., "20260205_065042.jpg", "IMG_20251225_123151225_HDR.jpg", "PXL_20260205_065042123456.jpg"
        {
            QRegularExpression(QStringLiteral("(?:^|[^0-9])(\\d{4})(\\d{2})(\\d{2})_(\\d{2})(\\d{2})(\\d{2})")),
            1, 2, 3, 4, 5, 6
        }
    };

    const QString baseName = QFileInfo(filename).completeBaseName();
    for (const auto& pat : patterns) {
        const QRegularExpressionMatch m = pat.regex.match(baseName);
        if (!m.hasMatch()) continue;

        const int year = m.captured(pat.yearGroup).toInt();
        const int month = m.captured(pat.monthGroup).toInt();
        const int day = m.captured(pat.dayGroup).toInt();
        const int hour = pat.hourGroup >= 0 ? m.captured(pat.hourGroup).toInt() : 0;
        const int minute = pat.minuteGroup >= 0 ? m.captured(pat.minuteGroup).toInt() : 0;
        const int second = pat.secondGroup >= 0 ? m.captured(pat.secondGroup).toInt() : 0;

        if (year < 1970 || year > 2100) continue;
        const QDate d(year, month, day);
        const QTime t(hour, minute, second);
        if (d.isValid() && t.isValid()) {
            const QDateTime dt(d, t);
            if (dt.isValid()) return dt;
        }
    }
    return {};
}

// Fast single-open metadata & fingerprint extractor used during folder indexing:
// 1. Opens `fullPath` once, reads up to 256 KB from the head, and defines a lazy `ensureTail`
//    helper so the file's tail is only seeked/read when needed.
// 2. For images (`mediaType == 0`):
//    - Extracts EXIF/GPS from the head (APP1 "Exif\0\0", raw TIFF, HEIF `ftyp`) or 256 KB tail.
//    - Reads pixel dimensions via `QImageReader` on an in-memory `QBuffer` over `head`, falling
//      back to the same open `QFile` handle only if the header extends past 256 KB.
//    - Normalizes the combined `camera` label and serializes cached UI fields to `metadataJson`.
// 3. For videos (`mediaType != 0`):
//    - Scans head (and lazily tail) for QuickTime/ISO 6709 GPS coordinates.
//    - Extracts capture date from `moov` via `parseVideoDateFromOpenFile`.
// 4. Computes the SHA-256 `fileFingerprint` from (fileSize + first 64 KB + last 64 KB) reusing the
//    already-buffered head/tail slices without reopening the file.
// 5. Resolves final `dateTaken` with fallback chain: embedded date -> filename date -> `fallbackMtime`.
MediaMetadataReader::ScanMetadata MediaMetadataReader::readScanMetadata(const QString& fullPath, int mediaType, qint64 fallbackMtime) {
    ScanMetadata result;
    QDateTime captureDt;

    QFile file(fullPath);
    if (file.open(QIODevice::ReadOnly)) {
        constexpr qint64 kScanHeadSize = 262144; // 256 KB
        constexpr qint64 kFpChunkSize = 65536;   // 64 KB
        const qint64 fileSize = file.size();
        QByteArray head = file.read(kScanHeadSize);
        QByteArray tail;
        qint64 tailOffset = -1;

        auto ensureTail = [&](qint64 bytesWanted) -> const QByteArray& {
            if (fileSize <= kScanHeadSize) {
                return head;
            }
            const qint64 clampedWanted = qMin(bytesWanted, fileSize);
            if (tailOffset < 0 || tail.size() < clampedWanted) {
                tailOffset = qMax<qint64>(0, fileSize - clampedWanted);
                if (file.seek(tailOffset)) {
                    tail = file.read(fileSize - tailOffset);
                } else {
                    tail.clear();
                    tailOffset = -1;
                }
            }
            return tail;
        };

        if (mediaType == 0) {
            QVariantMap exif;
            bool exifParsed = false;

            const int exifPos = head.indexOf(QByteArray("Exif\0\0", 6));
            if (exifPos >= 0 && parseTiffBuffer(head, exifPos + 6, exif)) {
                exifParsed = true;
            } else if (head.size() >= 8 && ((head[0] == 'I' && head[1] == 'I') || (head[0] == 'M' && head[1] == 'M'))) {
                exifParsed = parseTiffBuffer(head, 0, exif);
            } else if (head.size() >= 12 && head.mid(4, 4) == "ftyp") {
                QByteArray tiffBuf;
                if (extractHeifExifTiff(file, tiffBuf) && parseTiffBuffer(tiffBuf, 0, exif)) {
                    exifParsed = true;
                }
            }

            if (!exifParsed && fileSize > kScanHeadSize) {
                const QByteArray& tailBuf = ensureTail(kScanHeadSize);
                const int tailExif = tailBuf.indexOf(QByteArray("Exif\0\0", 6));
                if (tailExif >= 0) {
                    parseTiffBuffer(tailBuf, tailExif + 6, exif);
                }
            }

            result.hasGps = exif.value("hasGps", false).toBool();
            if (result.hasGps) {
                result.gpsLat = exif.value("gpsLat", 0.0).toDouble();
                result.gpsLon = exif.value("gpsLon", 0.0).toDouble();
            }
            captureDt = extractExifDateTime(exif);

            // Read pixel dimensions from already-buffered head bytes (zero extra file open);
            // fall back to the same open QFile handle only if the header lies past 256 KB.
            {
                QBuffer headBuf(&head);
                headBuf.open(QIODevice::ReadOnly);
                QImageReader reader(&headBuf);
                QSize sz = reader.size();
                if (!sz.isValid() && fileSize > head.size()) {
                    if (file.seek(0)) {
                        QImageReader fileReader(&file);
                        sz = fileReader.size();
                    }
                }
                if (sz.isValid()) {
                    result.width = sz.width();
                    result.height = sz.height();
                }
            }

            const QString make = exif.value("cameraMake").toString();
            const QString model = exif.value("cameraModel").toString();
            if (!make.isEmpty() && !model.isEmpty()) {
                exif["camera"] = model.startsWith(make, Qt::CaseInsensitive) ? model : (make + " " + model);
            } else if (!model.isEmpty()) {
                exif["camera"] = model;
            } else if (!make.isEmpty()) {
                exif["camera"] = make;
            }
            result.metadataJson = serializeMetadataJson(exif);
        } else {
            double lat = 0.0, lon = 0.0;
            bool foundGps = extractIso6709FromAtomBuffer(head, lat, lon);
            if (!foundGps && fileSize > kScanHeadSize) {
                const QByteArray& tailBuf = ensureTail(kScanHeadSize);
                foundGps = extractIso6709FromAtomBuffer(tailBuf, lat, lon);
            }
            if (foundGps) {
                result.hasGps = true;
                result.gpsLat = lat;
                result.gpsLon = lon;
            }
            captureDt = parseVideoDateFromOpenFile(file, fileSize);
        }

        // Compute SHA-256 content fingerprint (size + first 64 KB + last 64 KB) reusing the same open file & buffers
        QCryptographicHash hash(QCryptographicHash::Sha256);
        hash.addData(QByteArray::number(fileSize));
        hash.addData(QByteArrayView(head.constData(), qMin<qsizetype>(head.size(), static_cast<qsizetype>(kFpChunkSize))));
        if (fileSize > kFpChunkSize) {
            if (fileSize <= kScanHeadSize) {
                const qsizetype tailStart = static_cast<qsizetype>(qMax<qint64>(kFpChunkSize, fileSize - kFpChunkSize));
                if (tailStart < head.size()) {
                    const qsizetype tailLen = qMin<qsizetype>(head.size() - tailStart, static_cast<qsizetype>(kFpChunkSize));
                    hash.addData(QByteArrayView(head.constData() + tailStart, tailLen));
                }
            } else {
                const QByteArray& tailBuf = ensureTail(kFpChunkSize);
                const qsizetype fpLen = qMin<qsizetype>(tailBuf.size(), static_cast<qsizetype>(kFpChunkSize));
                if (fpLen > 0) {
                    hash.addData(QByteArrayView(tailBuf.constData() + (tailBuf.size() - fpLen), fpLen));
                }
            }
        }
        result.fileFingerprint = QString::fromLatin1(hash.result().toHex());
    }

    if (!captureDt.isValid()) {
        captureDt = extractDateFromFilename(QFileInfo(fullPath).fileName());
    }

    if (captureDt.isValid()) {
        result.dateTaken = captureDt.toSecsSinceEpoch();
    } else {
        result.dateTaken = fallbackMtime;
    }
    return result;
}

// Serializes the allow-listed UI metadata fields from `metadata` into a compact JSON string for
// storage in `media_items.metadata_json`, omitting null/empty values and tagging the object with
// schema version `_v: 1` so cache readers can distinguish complete records from legacy rows.
QString MediaMetadataReader::serializeMetadataJson(const QVariantMap& metadata) {
    static const char* const persistedKeys[] = {
        "cameraMake", "cameraModel", "camera",
        "focalLength", "focalLength35mm", "aperture", "shutterSpeed", "iso", "orientation",
        "width", "height", "dimensions",
        "videoCodec", "duration", "videoCreationTime",
        "hasGps", "gpsLat", "gpsLon", "gpsText",
        "displayDate"
    };

    QJsonObject obj;
    obj.insert(QStringLiteral("_v"), 1);
    for (const char* key : persistedKeys) {
        const QString k = QLatin1String(key);
        if (!metadata.contains(k)) continue;
        const QVariant v = metadata.value(k);
        if (!v.isValid() || v.isNull()) continue;
        if (v.metaType().id() == QMetaType::QString && v.toString().isEmpty()) continue;
        obj.insert(k, QJsonValue::fromVariant(v));
    }
    return QString::fromUtf8(QJsonDocument(obj).toJson(QJsonDocument::Compact));
}

// Builds the UI metadata map purely from cached SQLite columns and `metadataJson` (zero disk I/O):
// 1. Derives filename, parent folder name, and uppercase extension by string-slicing `fullPath`.
// 2. Populates file type, formatted size, modified/display dates, pixel dimensions, and GPS fields
//    from the typed DB columns.
// 3. Parses `metadataJson` (if present), marks `*isCompleteOut = true` when the `_v` marker exists,
//    overlays all persisted keys onto `out`, and backfills the formatted `dimensions` string if needed.
QVariantMap MediaMetadataReader::buildMetadataFromCache(const QString& fullPath, int mediaType,
                                                        qint64 fileSize, qint64 fileMtime,
                                                        int width, int height, qint64 dateTaken,
                                                        bool hasGps, const QString& metadataJson,
                                                        bool* isCompleteOut,
                                                        double gpsLat, double gpsLon) {
    QVariantMap out;
    const QString cleanPath = QDir::cleanPath(fullPath);
    const int lastSlash = cleanPath.lastIndexOf('/');
    const QString filename = (lastSlash >= 0) ? cleanPath.mid(lastSlash + 1) : cleanPath;
    QString folderName;
    if (lastSlash > 0) {
        const int prevSlash = cleanPath.lastIndexOf('/', lastSlash - 1);
        folderName = (prevSlash >= 0) ? cleanPath.mid(prevSlash + 1, lastSlash - prevSlash - 1) : cleanPath.left(lastSlash);
    }
    const int lastDot = filename.lastIndexOf('.');
    const QString ext = (lastDot > 0 && lastDot + 1 < filename.size()) ? filename.mid(lastDot + 1).toUpper() : QString();

    out["filename"] = filename;
    out["fullPath"] = fullPath;
    out["folderName"] = folderName;
    out["fileExtension"] = ext;
    out["fileType"] = (mediaType == 1) ? QStringLiteral("Video") : QStringLiteral("Image");
    if (fileSize > 0) {
        out["fileSizeBytes"] = fileSize;
        out["fileSizeText"] = formatFileSize(fileSize);
    }
    if (fileMtime > 0) {
        out["modifiedDate"] = QDateTime::fromSecsSinceEpoch(fileMtime).toString("dd/MM/yyyy HH:mm:ss");
    }
    const qint64 effectiveTs = (dateTaken > 0) ? dateTaken : fileMtime;
    if (effectiveTs > 0) {
        out["displayDate"] = QDateTime::fromSecsSinceEpoch(effectiveTs).toString("dd/MM/yyyy HH:mm:ss");
    }
    if (width > 0 && height > 0) {
        out["width"] = width;
        out["height"] = height;
        out["dimensions"] = QString("%1x%2 pixels").arg(width).arg(height);
    }
    out["hasGps"] = hasGps;
    if (hasGps && (gpsLat != 0.0 || gpsLon != 0.0)) {
        out["gpsLat"] = gpsLat;
        out["gpsLon"] = gpsLon;
        out["gpsText"] = QString("%1, %2").arg(gpsLat, 0, 'f', 5).arg(gpsLon, 0, 'f', 5);
    }

    bool complete = false;
    if (!metadataJson.isEmpty()) {
        QJsonParseError err;
        const QJsonDocument doc = QJsonDocument::fromJson(metadataJson.toUtf8(), &err);
        if (err.error == QJsonParseError::NoError && doc.isObject()) {
            const QJsonObject obj = doc.object();
            if (obj.contains(QStringLiteral("_v"))) {
                complete = true;
            }
            for (auto it = obj.constBegin(); it != obj.constEnd(); ++it) {
                if (it.key() == QLatin1String("_v")) continue;
                out.insert(it.key(), it.value().toVariant());
            }
            const int w = out.value("width", 0).toInt();
            const int h = out.value("height", 0).toInt();
            if (w > 0 && h > 0 && !out.contains("dimensions")) {
                out["dimensions"] = QString("%1x%2 pixels").arg(w).arg(h);
            }
        }
    }

    if (isCompleteOut) {
        *isCompleteOut = complete;
    }
    return out;
}

// Lightweight check for whether a media file contains embedded GPS metadata:
// - Images: delegates to `parseExifFromFile` and checks `hasGps`.
// - Videos: scans the first 128 KB and (if larger) last 128 KB for QuickTime "©xyz" or 3GPP "loci" atoms.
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

// Formats a byte count into a human-readable size string using B, KB, MB, or GB units.
QString MediaMetadataReader::formatFileSize(qint64 bytes) {
    if (bytes < 1024) return QString("%1 B").arg(bytes);
    if (bytes < 1024 * 1024) return QString("%1 KB").arg(bytes / 1024.0, 0, 'f', 1);
    if (bytes < 1024LL * 1024 * 1024) return QString("%1 MB").arg(bytes / (1024.0 * 1024.0), 0, 'f', 1);
    return QString("%1 GB").arg(bytes / (1024.0 * 1024.0 * 1024.0), 0, 'f', 2);
}

// Full on-disk metadata extraction used asynchronously on cache misses or legacy DB rows:
// 1. Collects filesystem attributes (name, folder, extension, size, modified time) via `QFileInfo`.
// 2. For images, reads auto-transformed pixel dimensions via `QImageReader` and parses EXIF/GPS
//    via `parseExifFromFile`. For videos, runs `probeVideoMetadata` (`ffprobe`) and falls back to
//    native `parseVideoGpsFromFile` if `ffprobe` did not find GPS coordinates.
// 3. Resolves `displayDate` with precedence: EXIF / video creation date -> filename date ->
//    file birth time -> file modified time.
// 4. Combines `cameraMake` and `cameraModel` into a deduplicated `camera` display string.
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
        if (!out.value("hasGps", false).toBool()) {
            parseVideoGpsFromFile(fullPath, out);
        }
    }

    int w = out.value("width", 0).toInt();
    int h = out.value("height", 0).toInt();
    if (w > 0 && h > 0) {
        out["dimensions"] = QString("%1x%2 pixels").arg(w).arg(h);
    }

    QDateTime captureDt;
    if (mediaType == 0) {
        captureDt = extractExifDateTime(out);
    } else {
        captureDt = parseIsoLikeDateTime(out.value("videoCreationTime").toString());
        if (!captureDt.isValid()) {
            captureDt = parseVideoDateFromFile(fullPath);
        }
    }
    if (!captureDt.isValid()) {
        captureDt = extractDateFromFilename(fi.fileName());
    }
    if (captureDt.isValid()) {
        out["displayDate"] = captureDt.toString("dd/MM/yyyy HH:mm:ss");
    } else if (fi.birthTime().isValid()) {
        out["displayDate"] = fi.birthTime().toString("dd/MM/yyyy HH:mm:ss");
    } else {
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
