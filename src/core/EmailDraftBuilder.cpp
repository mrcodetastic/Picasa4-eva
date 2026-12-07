#include "EmailDraftBuilder.h"
#include "cache/WinImageDecoder.h"

#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QMimeDatabase>
#include <QSet>
#include <QStandardPaths>
#include <QTransform>
#include <QUuid>

namespace {

QByteArray toBase64Lines(const QByteArray& raw) {
    QByteArray b64 = raw.toBase64();
    QByteArray out;
    out.reserve(b64.size() + (b64.size() / 76) * 2 + 4);
    for (int i = 0; i < b64.size(); i += 76) {
        out.append(b64.mid(i, 76));
        out.append("\r\n");
    }
    return out;
}

QImage decodeFullImage(const QString& fullPath, int userRotation) {
    QImageReader reader(fullPath);
    reader.setAutoTransform(true);
    QImage img = reader.read();
    if (img.isNull()) {
        img = WinImageDecoder::loadWicImage(fullPath);
    }
    if (img.isNull()) {
        img = WinImageDecoder::loadShellThumbnail(fullPath, 1024);
    }
    int rot = ((userRotation % 360) + 360) % 360;
    if (!img.isNull() && rot != 0) {
        img = img.transformed(QTransform().rotate(rot), Qt::SmoothTransformation);
    }
    return img;
}

QByteArray encodeJpeg(const QImage& img, int maxEdge, int quality) {
    QImage scaled = img;
    if (maxEdge > 0 && (scaled.width() > maxEdge || scaled.height() > maxEdge)) {
        scaled = scaled.scaled(maxEdge, maxEdge, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    }
    QByteArray bytes;
    QBuffer buf(&bytes);
    buf.open(QIODevice::WriteOnly);
    scaled.save(&buf, "JPEG", quality);
    return bytes;
}

struct PreparedAttachment {
    QString filename;
    QString mimeType;
    QByteArray data;
    QByteArray thumbJpeg;
    bool isImage = true;
};

QString htmlEscape(const QString& s) {
    QString out = s;
    out.replace('&', "&amp;");
    out.replace('<', "&lt;");
    out.replace('>', "&gt;");
    out.replace('"', "&quot;");
    return out;
}

} // namespace

EmailDraftResult EmailDraftBuilder::buildDraftEml(const QVariantList& selectionTray,
                                                  qint64 maxTotalBytes,
                                                  const QHash<qint64, QString>& collectionDescriptions) {
    EmailDraftResult res;
    if (selectionTray.isEmpty()) {
        res.errorMessage = "Selection tray is empty.";
        return res;
    }

    // Determine album / collection title and optional description from selected items
    QSet<QString> collectionNames;
    QStringList descriptions;
    QSet<QString> seenDescriptions;
    qint64 totalOriginalBytes = 0;
    for (const auto& v : selectionTray) {
        QVariantMap m = v.toMap();
        QString col = m.value("collectionName").toString().trimmed();
        if (col.isEmpty()) {
            col = QFileInfo(m.value("fullPath").toString()).dir().dirName();
        }
        if (!col.isEmpty()) collectionNames.insert(col);

        const qint64 colId = m.value("collectionId").toLongLong();
        QString desc = (colId > 0 && collectionDescriptions.contains(colId))
            ? collectionDescriptions.value(colId).trimmed()
            : m.value("collectionDescription").toString().trimmed();
        if (!desc.isEmpty() && !seenDescriptions.contains(desc)) {
            seenDescriptions.insert(desc);
            descriptions.push_back(desc);
        }

        totalOriginalBytes += QFileInfo(m.value("fullPath").toString()).size();
    }

    QString albumLabel;
    if (collectionNames.size() == 1) {
        albumLabel = *collectionNames.constBegin();
    } else if (collectionNames.size() > 1) {
        QStringList list = collectionNames.values();
        list.sort();
        albumLabel = list.size() <= 2 ? list.join(" & ") : (list.first() + " and other albums");
    } else {
        albumLabel = "Picasa 4 (ever)";
    }

    const QString albumDescription = descriptions.join(" • ");

    QMimeDatabase mimeDb;
    QVector<PreparedAttachment> items;
    QVector<QImage> decodedImages;
    items.reserve(selectionTray.size());
    decodedImages.resize(selectionTray.size());

    const bool needsResize = (totalOriginalBytes > maxTotalBytes);

    for (int i = 0; i < selectionTray.size(); ++i) {
        QVariantMap m = selectionTray[i].toMap();
        QString fullPath = m.value("fullPath").toString();
        QString filename = m.value("filename").toString();
        int mediaType = m.value("mediaType", 0).toInt();
        int rot = m.value("rotation", 0).toInt();
        QFileInfo fi(fullPath);

        PreparedAttachment att;
        att.filename = filename.isEmpty() ? fi.fileName() : filename;
        att.isImage = (mediaType == 0);
        QMimeType mt = mimeDb.mimeTypeForFile(fi, QMimeDatabase::MatchExtension);
        att.mimeType = mt.isValid() ? mt.name() : "application/octet-stream";

        // Generate inline thumbnail JPEG (max 280px)
        QImage thumbImg = att.isImage
            ? decodeFullImage(fullPath, rot)
            : WinImageDecoder::loadShellThumbnail(fullPath, 280);
        if (!thumbImg.isNull()) {
            att.thumbJpeg = encodeJpeg(thumbImg, 280, 80);
            if (att.isImage && needsResize) {
                decodedImages[i] = thumbImg; // Keep full-res decoded image for resizing pass
            }
        }

        if (!needsResize || !att.isImage) {
            QFile f(fullPath);
            if (f.open(QIODevice::ReadOnly)) {
                att.data = f.readAll();
            }
        }
        items.push_back(att);
    }

    // Smart iterative resizing across all images if total exceeds 20 MB threshold
    if (needsResize) {
        res.wasResized = true;
        struct ResizeStep { int maxEdge; int quality; };
        const ResizeStep steps[] = {
            {2048, 85}, {1600, 82}, {1280, 78}, {1024, 75}, {800, 70}, {640, 65}
        };

        for (const auto& step : steps) {
            qint64 runningTotal = 0;
            for (int i = 0; i < items.size(); ++i) {
                if (items[i].isImage && !decodedImages[i].isNull()) {
                    items[i].data = encodeJpeg(decodedImages[i], step.maxEdge, step.quality);
                    items[i].mimeType = "image/jpeg";
                    QFileInfo fi(items[i].filename);
                    items[i].filename = fi.completeBaseName() + ".jpg";
                }
                runningTotal += items[i].data.size();
            }
            if (runningTotal <= maxTotalBytes) {
                break;
            }
        }
    }

    // Compute final total attachment size
    qint64 finalBytes = 0;
    for (const auto& att : items) finalBytes += att.data.size();
    res.totalAttachmentBytes = finalBytes;
    res.itemCount = items.size();

    // Build HTML email body with embedded CID thumbnails
    QString html;
    html += "<!DOCTYPE html><html><head><meta charset=\"utf-8\"></head>"
            "<body style=\"margin:0;padding:20px;background-color:#f1f5f9;font-family:-apple-system,BlinkMacSystemFont,'Segoe UI',Roboto,Arial,sans-serif;color:#1e293b;\">"
            "<div style=\"max-width:680px;margin:0 auto;\">"
            "<p style=\"margin:0 0 12px 0;font-size:14px;line-height:1.5;color:#1e293b;\">Hello.</p>"
            "<p style=\"margin:0 0 16px 0;font-size:14px;line-height:1.5;\">&nbsp;</p>"
            "<div style=\"background:#ffffff;border-radius:10px;border:1px solid #e2e8f0;overflow:hidden;\">"
            "<div style=\"background:linear-gradient(135deg,#2563eb,#1d4ed8);padding:20px 24px;color:#ffffff;\">"
            "<h2 style=\"margin:0;font-size:20px;font-weight:600;\">Photos from " + htmlEscape(albumLabel) + "</h2>";
    if (!albumDescription.isEmpty()) {
        html += "<p style=\"margin:6px 0 0 0;font-size:13px;line-height:1.45;color:#e0e7ff;\">" + htmlEscape(albumDescription) + "</p>";
    }
    html += "</div>"
            "<div style=\"padding:20px 24px;\">"
            "<p style=\"margin:0 0 16px 0;font-size:14px;line-height:1.5;color:#334155;\">"
            "Attached are photos from <strong>" + htmlEscape(albumLabel) + "</strong>. Please find below thumbnail images."
            "</p>"
            "<table role=\"presentation\" cellpadding=\"6\" cellspacing=\"0\" width=\"100%\" style=\"border-collapse:collapse;\">";

    const int cols = 3;
    for (int i = 0; i < items.size(); ++i) {
        if (i % cols == 0) html += "<tr>";
        html += "<td width=\"33%\" align=\"center\" valign=\"top\" style=\"padding:6px;\">";
        html += "<div style=\"background:#f8fafc;border:1px solid #e2e8f0;border-radius:6px;padding:6px;\">";
        if (!items[i].thumbJpeg.isEmpty()) {
            html += QString("<img src=\"cid:thumb_%1@picasa4eva\" alt=\"%2\" style=\"display:block;max-width:180px;max-height:150px;width:auto;height:auto;border-radius:4px;margin:0 auto 6px auto;\"/>")
                        .arg(i)
                        .arg(htmlEscape(items[i].filename));
        }
        html += QString("<div style=\"font-size:11px;color:#475569;word-break:break-word;\">%1</div>")
                    .arg(htmlEscape(items[i].filename));
        html += "</div></td>";
        if (i % cols == cols - 1 || i == items.size() - 1) {
            int rem = (i % cols == cols - 1) ? 0 : (cols - 1 - (i % cols));
            for (int r = 0; r < rem; ++r) html += "<td width=\"33%\"></td>";
            html += "</tr>";
        }
    }

    html += "</table>";
    if (res.wasResized) {
        double mb = finalBytes / (1024.0 * 1024.0);
        html += QString("<p style=\"margin:16px 0 0 0;font-size:11px;color:#64748b;\">"
                        "Note: Attached images were automatically resized to stay under the 20 MB email limit (total: %1 MB).</p>")
                    .arg(mb, 0, 'f', 1);
    }
    html += "</div>"
            "<div style=\"background:#f8fafc;border-top:1px solid #e2e8f0;padding:12px 24px;font-size:11px;color:#94a3b8;\">"
            "Sent with Picasa 4 (ever)"
            "</div></div></div></body></html>";

    // Assemble RFC 5322 .eml with X-Unsent: 1 so email clients open it directly in Compose mode
    QString mixedBoundary = "LUMINA_MIXED_" + QUuid::createUuid().toString(QUuid::Id128);
    QString relatedBoundary = "LUMINA_REL_" + QUuid::createUuid().toString(QUuid::Id128);

    QByteArray eml;
    eml.append("X-Unsent: 1\r\n");
    eml.append("MIME-Version: 1.0\r\n");
    eml.append(("Subject: Photos from " + albumLabel + "\r\n").toUtf8());
    eml.append(("Content-Type: multipart/mixed; boundary=\"" + mixedBoundary + "\"\r\n\r\n").toUtf8());

    // Part 1: multipart/related (HTML + inline CID thumbnails)
    eml.append(("--" + mixedBoundary + "\r\n").toUtf8());
    eml.append(("Content-Type: multipart/related; boundary=\"" + relatedBoundary + "\"\r\n\r\n").toUtf8());

    eml.append(("--" + relatedBoundary + "\r\n").toUtf8());
    eml.append("Content-Type: text/html; charset=\"utf-8\"\r\n");
    eml.append("Content-Transfer-Encoding: base64\r\n\r\n");
    eml.append(toBase64Lines(html.toUtf8()));
    eml.append("\r\n");

    for (int i = 0; i < items.size(); ++i) {
        if (items[i].thumbJpeg.isEmpty()) continue;
        eml.append(("--" + relatedBoundary + "\r\n").toUtf8());
        eml.append("Content-Type: image/jpeg; name=\"thumb_" + QByteArray::number(i) + ".jpg\"\r\n");
        eml.append("Content-Transfer-Encoding: base64\r\n");
        eml.append("Content-ID: <thumb_" + QByteArray::number(i) + "@picasa4eva>\r\n");
        eml.append("Content-Disposition: inline; filename=\"thumb_" + QByteArray::number(i) + ".jpg\"\r\n\r\n");
        eml.append(toBase64Lines(items[i].thumbJpeg));
        eml.append("\r\n");
    }
    eml.append(("--" + relatedBoundary + "--\r\n\r\n").toUtf8());

    // Part 2..N: Full (or smart-resized) file attachments
    for (const auto& att : items) {
        if (att.data.isEmpty()) continue;
        QString safeName = att.filename;
        safeName.replace('"', '_');
        eml.append(("--" + mixedBoundary + "\r\n").toUtf8());
        eml.append(("Content-Type: " + att.mimeType + "; name=\"" + safeName + "\"\r\n").toUtf8());
        eml.append("Content-Transfer-Encoding: base64\r\n");
        eml.append(("Content-Disposition: attachment; filename=\"" + safeName + "\"\r\n\r\n").toUtf8());
        eml.append(toBase64Lines(att.data));
        eml.append("\r\n");
    }
    eml.append(("--" + mixedBoundary + "--\r\n").toUtf8());

    QString tempDir = QStandardPaths::writableLocation(QStandardPaths::TempLocation);
    QString emlPath = QDir(tempDir).filePath(
        QString("Picasa4-eva_Email_%1.eml").arg(QDateTime::currentSecsSinceEpoch()));

    QFile outFile(emlPath);
    if (!outFile.open(QIODevice::WriteOnly)) {
        res.errorMessage = "Could not write email draft file to temp directory.";
        return res;
    }
    outFile.write(eml);
    outFile.close();

    res.success = true;
    res.emlPath = emlPath;
    return res;
}
