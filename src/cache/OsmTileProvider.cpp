#include "OsmTileProvider.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QUrl>

class OsmTileResponse : public QQuickImageResponse {
public:
    OsmTileResponse(const QString& tileKey, const QString& diskPath, const QUrl& tileUrl,
                    QMutex* cacheMutex, QHash<QString, QImage>* memCache)
        : m_tileKey(tileKey), m_diskPath(diskPath), m_cacheMutex(cacheMutex), m_memCache(memCache) {
        // 1. Check in-memory cache
        {
            QMutexLocker lock(m_cacheMutex);
            auto it = m_memCache->constFind(m_tileKey);
            if (it != m_memCache->constEnd()) {
                m_image = it.value();
                QMetaObject::invokeMethod(this, [this]() { emit finished(); }, Qt::QueuedConnection);
                return;
            }
        }

        // 2. Check disk cache
        if (!m_diskPath.isEmpty() && QFileInfo::exists(m_diskPath)) {
            QImage diskImg;
            if (diskImg.load(m_diskPath)) {
                m_image = diskImg;
                {
                    QMutexLocker lock(m_cacheMutex);
                    if (m_memCache->size() > 512) m_memCache->clear();
                    m_memCache->insert(m_tileKey, m_image);
                }
                QMetaObject::invokeMethod(this, [this]() { emit finished(); }, Qt::QueuedConnection);
                return;
            }
        }

        if (!tileUrl.isValid() || tileUrl.isEmpty()) {
            QMetaObject::invokeMethod(this, [this]() { emit finished(); }, Qt::QueuedConnection);
            return;
        }

        // 3. Fetch asynchronously from OpenStreetMap with compliant User-Agent
        m_nam = new QNetworkAccessManager(this);
        QNetworkRequest req(tileUrl);
        req.setHeader(QNetworkRequest::UserAgentHeader, "Picasa4-eva/1.5 (https://github.com/mrcodetastic/Picasa4-eva)");
        QNetworkReply* reply = m_nam->get(req);
        connect(reply, &QNetworkReply::finished, this, [this, reply]() {
            if (reply->error() == QNetworkReply::NoError) {
                QByteArray data = reply->readAll();
                QImage img;
                if (img.loadFromData(data)) {
                    m_image = img;
                    QDir().mkpath(QFileInfo(m_diskPath).absolutePath());
                    QFile f(m_diskPath);
                    if (f.open(QIODevice::WriteOnly)) {
                        f.write(data);
                    }
                    QMutexLocker lock(m_cacheMutex);
                    if (m_memCache->size() > 512) m_memCache->clear();
                    m_memCache->insert(m_tileKey, m_image);
                }
            }
            reply->deleteLater();
            emit finished();
        });
    }

    QQuickTextureFactory* textureFactory() const override {
        return QQuickTextureFactory::textureFactoryForImage(m_image);
    }

private:
    QString m_tileKey;
    QString m_diskPath;
    QMutex* m_cacheMutex;
    QHash<QString, QImage>* m_memCache;
    QNetworkAccessManager* m_nam = nullptr;
    QImage m_image;
};

OsmTileProvider::OsmTileProvider(const QString& cacheDir)
    : m_cacheDir(cacheDir) {
    QDir().mkpath(m_cacheDir);
}

QQuickImageResponse* OsmTileProvider::requestImageResponse(const QString& id, const QSize&) {
    // Expected id format: "{z}/{x}/{y}" or "cached/{z}/{x}/{y}" (cache-only backdrop)
    QStringList parts = id.split('/', Qt::SkipEmptyParts);
    bool cacheOnly = false;
    if (parts.size() == 4 && parts[0] == QLatin1String("cached")) {
        cacheOnly = true;
        parts.removeFirst();
    }
    if (parts.size() != 3) {
        auto* empty = new OsmTileResponse(id, QString(), QUrl(), &m_cacheMutex, &m_memCache);
        return empty;
    }
    int z = parts[0].toInt();
    int x = parts[1].toInt();
    int y = parts[2].toInt();

    const QString tileKey = QStringLiteral("%1/%2/%3").arg(z).arg(x).arg(y);
    QString diskPath = QString("%1/%2/%3/%4.png").arg(m_cacheDir).arg(z).arg(x).arg(y);
    QUrl url = cacheOnly
        ? QUrl()
        : QUrl(QString("https://tile.openstreetmap.org/%1/%2/%3.png").arg(z).arg(x).arg(y));
    return new OsmTileResponse(tileKey, diskPath, url, &m_cacheMutex, &m_memCache);
}
