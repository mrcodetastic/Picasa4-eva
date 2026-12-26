#include "MapClusterModel.h"
#include "cache/ThumbnailProvider.h"

#include <QDateTime>
#include <QHash>
#include <QSet>
#include <QUrl>
#include <QtMath>
#include <algorithm>
#include <cmath>
#include <functional>

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kMaxMercatorLat = 85.05112878;

inline double wrapLon(double lon) {
    return std::fmod(std::fmod(lon + 180.0, 360.0) + 360.0, 360.0) - 180.0;
}

inline double lonToNormX(double lon) {
    return (wrapLon(lon) + 180.0) / 360.0;
}

inline double latToNormY(double lat) {
    const double clamped = qBound(-kMaxMercatorLat, lat, kMaxMercatorLat);
    const double rad = clamped * (kPi / 180.0);
    return (1.0 - std::log(std::tan(rad) + 1.0 / std::cos(rad)) / kPi) * 0.5;
}

inline double normXToLon(double nx) {
    return wrapLon(nx * 360.0 - 180.0);
}

inline double normYToLat(double ny) {
    const double clamped = qBound(0.0, ny, 1.0);
    const double n = kPi - 2.0 * kPi * clamped;
    return qBound(-kMaxMercatorLat, 180.0 / kPi * std::atan(0.5 * (std::exp(n) - std::exp(-n))), kMaxMercatorLat);
}

inline double lonToWorldX(double lon, double worldSize) {
    return lonToNormX(lon) * worldSize;
}

inline double latToWorldY(double lat, double worldSize) {
    return latToNormY(lat) * worldSize;
}

inline quint64 cellKey(int cx, int cy) {
    return (static_cast<quint64>(static_cast<quint32>(cx)) << 32)
         | static_cast<quint64>(static_cast<quint32>(cy));
}

} // namespace

MapClusterModel::MapClusterModel(QObject* parent) : QAbstractListModel(parent) {}

int MapClusterModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) return 0;
    return static_cast<int>(m_clusters.size());
}

QVariant MapClusterModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= m_clusters.size()) {
        return {};
    }
    const Cluster& c = m_clusters[index.row()];
    const GeotaggedMediaPoint* rep = (c.representativePointIdx >= 0 && c.representativePointIdx < m_allPoints.size())
        ? &m_allPoints[c.representativePointIdx]
        : nullptr;

    switch (role) {
        case ClusterIndexRole: return index.row();
        case ScreenXRole: return c.screenX;
        case ScreenYRole: return c.screenY;
        case LatRole: return c.lat;
        case LonRole: return c.lon;
        case MinLatRole: return c.minLat;
        case MaxLatRole: return c.maxLat;
        case MinLonRole: return c.minLon;
        case MaxLonRole: return c.maxLon;
        case CountRole: return static_cast<int>(c.pointIndices.size());
        case IsSingleRole: return c.pointIndices.size() == 1;
        case CanExpandRole: return c.canExpand;
        case IsVideoRole: return rep ? (rep->mediaType == 1) : false;
        case IsStarredRole: return rep ? rep->isStarred : false;
        case ThumbUrlRole: {
            if (!rep) return QString();
            return ThumbnailProvider::buildThumbUrl(rep->fullPath, rep->fileFingerprint);
        }
        case RotationRole: return rep ? rep->rotation : 0;
        case MediaIdRole: return rep ? rep->id : 0;
        case FilenameRole: return rep ? rep->filename : QString();
        case CollectionNameRole: return rep ? rep->collectionName : QString();
        case DateTextRole: {
            if (!rep || rep->dateTaken <= 0) return QString();
            return QDateTime::fromSecsSinceEpoch(rep->dateTaken).toString(QStringLiteral("dd MMM yyyy"));
        }
        default: return {};
    }
}

QHash<int, QByteArray> MapClusterModel::roleNames() const {
    return {
        {ClusterIndexRole, "clusterIndex"},
        {ScreenXRole, "screenX"},
        {ScreenYRole, "screenY"},
        {LatRole, "lat"},
        {LonRole, "lon"},
        {MinLatRole, "minLat"},
        {MaxLatRole, "maxLat"},
        {MinLonRole, "minLon"},
        {MaxLonRole, "maxLon"},
        {CountRole, "count"},
        {IsSingleRole, "isSingle"},
        {CanExpandRole, "canExpand"},
        {IsVideoRole, "isVideo"},
        {IsStarredRole, "isStarred"},
        {ThumbUrlRole, "thumbUrl"},
        {RotationRole, "rotation"},
        {MediaIdRole, "mediaId"},
        {FilenameRole, "filename"},
        {CollectionNameRole, "collectionName"},
        {DateTextRole, "dateText"}
    };
}

void MapClusterModel::setYearFilter(int year) {
    if (m_yearFilter == year) return;
    m_yearFilter = year;
    m_filteredIndices.clear();
    m_filteredIndices.reserve(m_allPoints.size());
    for (int i = 0; i < m_allPoints.size(); ++i) {
        if (m_yearFilter <= 0 || m_pointYears[i] == m_yearFilter) {
            m_filteredIndices.push_back(i);
        }
    }
    emit dataStatsChanged();
    recluster();
}

void MapClusterModel::setPoints(QVector<GeotaggedMediaPoint> points) {
    m_allPoints = std::move(points);
    rebuildYearIndexAndFilter();
    emit dataStatsChanged();
    recluster(true);
}

void MapClusterModel::clear() {
    m_allPoints.clear();
    m_pointYears.clear();
    m_filteredIndices.clear();
    m_availableYears.clear();
    m_yearFilter = 0;
    m_visiblePointCount = 0;
    beginResetModel();
    m_clusters.clear();
    endResetModel();
    emit dataStatsChanged();
    emit clustersChanged();
}

void MapClusterModel::rebuildYearIndexAndFilter() {
    m_pointYears.resize(m_allPoints.size());
    QSet<int> yearSet;
    for (int i = 0; i < m_allPoints.size(); ++i) {
        int yr = 0;
        if (m_allPoints[i].dateTaken > 0) {
            yr = QDateTime::fromSecsSinceEpoch(m_allPoints[i].dateTaken).date().year();
            if (yr > 1900 && yr < 2200) {
                yearSet.insert(yr);
            } else {
                yr = 0;
            }
        }
        m_pointYears[i] = yr;
    }

    QVector<int> sortedYears(yearSet.cbegin(), yearSet.cend());
    std::sort(sortedYears.begin(), sortedYears.end(), std::greater<int>());

    m_availableYears.clear();
    m_availableYears.reserve(sortedYears.size());
    for (int yr : sortedYears) {
        m_availableYears.push_back(yr);
    }

    if (m_yearFilter > 0 && !yearSet.contains(m_yearFilter)) {
        m_yearFilter = 0;
    }

    m_filteredIndices.clear();
    m_filteredIndices.reserve(m_allPoints.size());
    for (int i = 0; i < m_allPoints.size(); ++i) {
        if (m_yearFilter <= 0 || m_pointYears[i] == m_yearFilter) {
            m_filteredIndices.push_back(i);
        }
    }
}

void MapClusterModel::updateViewport(double centerLat, double centerLon, double zoomLevel,
                                     double viewportWidth, double viewportHeight,
                                     double cellSizePx) {
    m_centerLat = qBound(-kMaxMercatorLat, centerLat, kMaxMercatorLat);
    m_centerLon = wrapLon(centerLon);
    m_zoomLevel = qBound(2.0, zoomLevel, 18.0);
    m_viewportWidth = viewportWidth;
    m_viewportHeight = viewportHeight;
    m_cellSizePx = qMax(32.0, cellSizePx);
    m_hasViewport = (viewportWidth > 1.0 && viewportHeight > 1.0);
    recluster();
}

void MapClusterModel::recluster(bool forceReset) {
    QVector<Cluster> nextClusters;
    int visibleCount = 0;

    if (m_hasViewport && !m_filteredIndices.isEmpty()) {
        const double worldSize = 256.0 * std::pow(2.0, m_zoomLevel);
        const double centerPx = lonToWorldX(m_centerLon, worldSize);
        const double centerPy = latToWorldY(m_centerLat, worldSize);
        const double halfW = m_viewportWidth * 0.5;
        const double halfH = m_viewportHeight * 0.5;

        double effectiveCell = m_cellSizePx;
        if (m_zoomLevel >= 17.75) {
            effectiveCell = 24.0;
        } else if (m_zoomLevel >= 16.75) {
            effectiveCell = qMin(m_cellSizePx, 44.0);
        }
        const double pad = qMax(effectiveCell * 2.0, 140.0);

        struct Bucket {
            double sumSx = 0.0;
            double sumSy = 0.0;
            double minLat = 90.0;
            double maxLat = -90.0;
            double minLon = 180.0;
            double maxLon = -180.0;
            int repIdx = -1;
            bool repStarred = false;
            QVector<int> indices;
        };

        QVector<Bucket> buckets;
        QHash<quint64, int> cellToBucket;
        cellToBucket.reserve(128);

        for (int idx : m_filteredIndices) {
            const GeotaggedMediaPoint& p = m_allPoints[idx];
            double dx = lonToWorldX(p.gpsLon, worldSize) - centerPx;
            if (dx > worldSize * 0.5) dx -= worldSize;
            else if (dx < -worldSize * 0.5) dx += worldSize;

            const double dy = latToWorldY(p.gpsLat, worldSize) - centerPy;
            const double sx = halfW + dx;
            const double sy = halfH + dy;

            if (sx < -pad || sx > m_viewportWidth + pad || sy < -pad || sy > m_viewportHeight + pad) {
                continue;
            }
            if (sx >= 0.0 && sx <= m_viewportWidth && sy >= 0.0 && sy <= m_viewportHeight) {
                ++visibleCount;
            }

            const int cx = static_cast<int>(std::floor(sx / effectiveCell));
            const int cy = static_cast<int>(std::floor(sy / effectiveCell));
            const quint64 key = cellKey(cx, cy);

            auto it = cellToBucket.constFind(key);
            int bIdx = -1;
            if (it == cellToBucket.constEnd()) {
                bIdx = static_cast<int>(buckets.size());
                cellToBucket.insert(key, bIdx);
                buckets.push_back(Bucket{});
            } else {
                bIdx = it.value();
            }

            Bucket& b = buckets[bIdx];
            b.sumSx += sx;
            b.sumSy += sy;
            b.minLat = qMin(b.minLat, p.gpsLat);
            b.maxLat = qMax(b.maxLat, p.gpsLat);
            b.minLon = qMin(b.minLon, p.gpsLon);
            b.maxLon = qMax(b.maxLon, p.gpsLon);
            if (b.repIdx < 0 || (!b.repStarred && p.isStarred)) {
                b.repIdx = idx;
                b.repStarred = p.isStarred;
            }
            b.indices.push_back(idx);
        }

        // Second pass: merge adjacent bucket centroids that fall too close visually
        QVector<int> order(buckets.size());
        for (int i = 0; i < buckets.size(); ++i) order[i] = i;
        std::sort(order.begin(), order.end(), [&](int a, int b) {
            return buckets[a].indices.size() > buckets[b].indices.size();
        });

        const double mergeDistSq = (effectiveCell * 0.72) * (effectiveCell * 0.72);
        QVector<bool> absorbed(buckets.size(), false);
        nextClusters.reserve(buckets.size());

        for (int oi = 0; oi < order.size(); ++oi) {
            const int bi = order[oi];
            if (absorbed[bi]) continue;

            Bucket merged = std::move(buckets[bi]);
            absorbed[bi] = true;

            double nA = static_cast<double>(merged.indices.size());
            double cxA = merged.sumSx / nA;
            double cyA = merged.sumSy / nA;

            for (int oj = oi + 1; oj < order.size(); ++oj) {
                const int bj = order[oj];
                if (absorbed[bj]) continue;
                const Bucket& other = buckets[bj];
                const double nB = static_cast<double>(other.indices.size());
                const double cxB = other.sumSx / nB;
                const double cyB = other.sumSy / nB;
                const double ddx = cxA - cxB;
                const double ddy = cyA - cyB;
                if (ddx * ddx + ddy * ddy <= mergeDistSq) {
                    absorbed[bj] = true;
                    merged.sumSx += other.sumSx;
                    merged.sumSy += other.sumSy;
                    merged.minLat = qMin(merged.minLat, other.minLat);
                    merged.maxLat = qMax(merged.maxLat, other.maxLat);
                    merged.minLon = qMin(merged.minLon, other.minLon);
                    merged.maxLon = qMax(merged.maxLon, other.maxLon);
                    if (!merged.repStarred && other.repStarred) {
                        merged.repIdx = other.repIdx;
                        merged.repStarred = true;
                    }
                    merged.indices.append(other.indices);
                    nA = static_cast<double>(merged.indices.size());
                    cxA = merged.sumSx / nA;
                    cyA = merged.sumSy / nA;
                }
            }

            Cluster c;
            const double countD = static_cast<double>(merged.indices.size());
            c.screenX = merged.sumSx / countD;
            c.screenY = merged.sumSy / countD;
            if (merged.indices.size() == 1) {
                const GeotaggedMediaPoint& singlePt = m_allPoints[merged.indices[0]];
                c.lat = singlePt.gpsLat;
                c.lon = singlePt.gpsLon;
            } else {
                const double worldX = centerPx + (c.screenX - halfW);
                const double worldY = centerPy + (c.screenY - halfH);
                c.lon = normXToLon(worldX / worldSize);
                c.lat = normYToLat(worldY / worldSize);
            }
            c.minLat = merged.minLat;
            c.maxLat = merged.maxLat;
            c.minLon = merged.minLon;
            c.maxLon = merged.maxLon;
            c.representativePointIdx = merged.repIdx;
            const bool hasSpread = (c.maxLat - c.minLat) > 0.00008 || (c.maxLon - c.minLon) > 0.00008;
            c.canExpand = (merged.indices.size() > 1) && (m_zoomLevel < 17.99) && hasSpread;
            c.pointIndices = std::move(merged.indices);
            nextClusters.push_back(std::move(c));
        }

        // Draw larger clusters on top of smaller ones (ascending order in Repeater)
        std::sort(nextClusters.begin(), nextClusters.end(), [](const Cluster& a, const Cluster& b) {
            return a.pointIndices.size() < b.pointIndices.size();
        });
    }

    const bool visibleCountChanged = (m_visiblePointCount != visibleCount);
    m_visiblePointCount = visibleCount;

    if (forceReset || m_clusters.isEmpty() || nextClusters.isEmpty()) {
        beginResetModel();
        m_clusters = std::move(nextClusters);
        endResetModel();
        emit clustersChanged();
        return;
    }

    // Incremental diff keyed by unique representativePointIdx so surviving photo cards/clusters
    // keep their QML delegates and never reload/blink their thumbnails during zoom or pan.
    QHash<int, int> nextByRep;
    nextByRep.reserve(nextClusters.size());
    for (int i = 0; i < nextClusters.size(); ++i) {
        nextByRep.insert(nextClusters[i].representativePointIdx, i);
    }

    bool anyRemoved = false;
    for (int i = static_cast<int>(m_clusters.size()) - 1; i >= 0; --i) {
        if (!nextByRep.contains(m_clusters[i].representativePointIdx)) {
            beginRemoveRows(QModelIndex(), i, i);
            m_clusters.removeAt(i);
            endRemoveRows();
            anyRemoved = true;
        }
    }

    QVector<bool> usedNext(nextClusters.size(), false);
    for (int i = 0; i < m_clusters.size(); ++i) {
        const int ni = nextByRep.value(m_clusters[i].representativePointIdx, -1);
        if (ni < 0) continue;
        usedNext[ni] = true;

        const Cluster& oldC = m_clusters[i];
        Cluster& newC = nextClusters[ni];

        QList<int> changedRoles;
        if (anyRemoved) changedRoles.push_back(ClusterIndexRole);
        if (std::abs(oldC.screenX - newC.screenX) > 1e-6) changedRoles.push_back(ScreenXRole);
        if (std::abs(oldC.screenY - newC.screenY) > 1e-6) changedRoles.push_back(ScreenYRole);
        if (std::abs(oldC.lat - newC.lat) > 1e-9) changedRoles.push_back(LatRole);
        if (std::abs(oldC.lon - newC.lon) > 1e-9) changedRoles.push_back(LonRole);
        if (std::abs(oldC.minLat - newC.minLat) > 1e-9) changedRoles.push_back(MinLatRole);
        if (std::abs(oldC.maxLat - newC.maxLat) > 1e-9) changedRoles.push_back(MaxLatRole);
        if (std::abs(oldC.minLon - newC.minLon) > 1e-9) changedRoles.push_back(MinLonRole);
        if (std::abs(oldC.maxLon - newC.maxLon) > 1e-9) changedRoles.push_back(MaxLonRole);
        if (oldC.pointIndices.size() != newC.pointIndices.size()) {
            changedRoles.push_back(CountRole);
            changedRoles.push_back(IsSingleRole);
        }
        if (oldC.canExpand != newC.canExpand) changedRoles.push_back(CanExpandRole);

        m_clusters[i] = std::move(newC);
        if (!changedRoles.isEmpty()) {
            const QModelIndex mi = index(i);
            emit dataChanged(mi, mi, changedRoles);
        }
    }

    QVector<Cluster> toInsert;
    toInsert.reserve(nextClusters.size());
    for (int ni = 0; ni < nextClusters.size(); ++ni) {
        if (!usedNext[ni]) {
            toInsert.push_back(std::move(nextClusters[ni]));
        }
    }
    bool anyInserted = false;
    if (!toInsert.isEmpty()) {
        const int first = static_cast<int>(m_clusters.size());
        const int last = first + static_cast<int>(toInsert.size()) - 1;
        beginInsertRows(QModelIndex(), first, last);
        for (auto& c : toInsert) {
            m_clusters.push_back(std::move(c));
        }
        endInsertRows();
        anyInserted = true;
    }

    if (visibleCountChanged || anyRemoved || anyInserted) {
        emit clustersChanged();
    }
}

QVariantMap MapClusterModel::activeBounds() const {
    QVariantMap out;
    if (m_filteredIndices.isEmpty()) {
        out["valid"] = false;
        out["count"] = 0;
        return out;
    }

    double minLat = 90.0;
    double maxLat = -90.0;
    double minLon = 180.0;
    double maxLon = -180.0;
    for (int idx : m_filteredIndices) {
        const auto& p = m_allPoints[idx];
        minLat = qMin(minLat, p.gpsLat);
        maxLat = qMax(maxLat, p.gpsLat);
        minLon = qMin(minLon, p.gpsLon);
        maxLon = qMax(maxLon, p.gpsLon);
    }

    out["valid"] = true;
    out["count"] = static_cast<int>(m_filteredIndices.size());
    out["minLat"] = minLat;
    out["maxLat"] = maxLat;
    out["minLon"] = minLon;
    out["maxLon"] = maxLon;
    out["centerLat"] = (minLat + maxLat) * 0.5;
    out["centerLon"] = (minLon + maxLon) * 0.5;
    return out;
}

QVariantMap MapClusterModel::clusterExpansionTarget(int clusterIndex, double currentZoom,
                                                    double viewportWidth, double viewportHeight,
                                                    double paddingPx) const {
    QVariantMap out;
    out["valid"] = false;
    if (clusterIndex < 0 || clusterIndex >= m_clusters.size() || viewportWidth <= 1.0 || viewportHeight <= 1.0) {
        return out;
    }
    const Cluster& c = m_clusters[clusterIndex];
    if (c.pointIndices.isEmpty()) {
        return out;
    }

    // Compute antimeridian-safe Mercator bounding box across all points in this cluster
    const double refNx = lonToNormX(c.lon);
    double minDx = 1.0;
    double maxDx = -1.0;
    double minNy = 1.0;
    double maxNy = 0.0;

    for (int idx : c.pointIndices) {
        if (idx < 0 || idx >= m_allPoints.size()) continue;
        const GeotaggedMediaPoint& p = m_allPoints[idx];
        double dx = lonToNormX(p.gpsLon) - refNx;
        if (dx > 0.5) dx -= 1.0;
        else if (dx < -0.5) dx += 1.0;
        const double ny = latToNormY(p.gpsLat);
        minDx = qMin(minDx, dx);
        maxDx = qMax(maxDx, dx);
        minNy = qMin(minNy, ny);
        maxNy = qMax(maxNy, ny);
    }

    const double centerNx = refNx + (minDx + maxDx) * 0.5;
    const double centerNy = (minNy + maxNy) * 0.5;
    const double targetLon = normXToLon(centerNx);
    const double targetLat = normYToLat(centerNy);

    const double spanNx = qMax(0.0, maxDx - minDx);
    const double spanNy = qMax(0.0, maxNy - minNy);
    const double pad = qMax(48.0, paddingPx);
    const double availW = qMax(64.0, viewportWidth - pad * 2.0);
    const double availH = qMax(64.0, viewportHeight - pad * 2.2);

    double targetZ = 18.0;
    if (spanNx > 1e-9 || spanNy > 1e-9) {
        const double zX = (spanNx > 1e-9) ? std::log2(availW / (spanNx * 256.0)) : 18.0;
        const double zY = (spanNy > 1e-9) ? std::log2(availH / (spanNy * 256.0)) : 18.0;
        const double fitZ = std::min(zX, zY);
        targetZ = std::floor(fitZ);
    } else {
        targetZ = qMin(18.0, qMax(std::floor(currentZoom) + 2.0, 15.0));
    }

    // Always advance at least 1 zoom level from currentZoom
    targetZ = qMax(targetZ, std::floor(currentZoom) + 1.0);
    targetZ = qBound(2.0, targetZ, 18.0);

    // Ensure the cluster spans wide enough to actually split into sub-clusters or thumbnails
    const double maxSpanN = qMax(spanNx, spanNy);
    if (maxSpanN > 1e-9) {
        while (targetZ < 18.0) {
            const double effCell = (targetZ >= 17.75) ? 24.0
                                 : (targetZ >= 16.75 ? qMin(m_cellSizePx, 44.0) : m_cellSizePx);
            const double pxSpan = maxSpanN * 256.0 * std::pow(2.0, targetZ);
            if (pxSpan >= effCell * 1.35) {
                break;
            }
            targetZ = qMin(18.0, targetZ + 1.0);
        }
    }

    const double deltaZ = qMax(0.0, targetZ - currentZoom);
    const int durationMs = qBound(1400, static_cast<int>(std::round(1400.0 + deltaZ * 140.0)), 2200);

    out["valid"] = true;
    out["lat"] = targetLat;
    out["lon"] = targetLon;
    out["zoom"] = targetZ;
    out["durationMs"] = durationMs;
    return out;
}

QVariantMap MapClusterModel::makeItemMap(const GeotaggedMediaPoint& p) {
    const QString encodedPath = QString::fromUtf8(QUrl::toPercentEncoding(p.fullPath));
    QVariantMap map;
    map["id"] = p.id;
    map["collectionId"] = p.folderCollectionId;
    map["collectionType"] = QStringLiteral("folder");
    map["collectionName"] = p.collectionName;
    map["collectionDescription"] = QString();
    map["filename"] = p.filename;
    map["fullPath"] = p.fullPath;
    map["thumbUrl"] = ThumbnailProvider::buildThumbUrl(p.fullPath, p.fileFingerprint);
    map["mediaUrlBase"] = QStringLiteral("image://media/") + encodedPath;
    map["fileSize"] = p.fileSize;
    map["width"] = p.width;
    map["height"] = p.height;
    map["rotation"] = p.rotation;
    map["isStarred"] = p.isStarred;
    map["isHidden"] = p.isHidden;
    map["hasGps"] = true;
    map["gpsLat"] = p.gpsLat;
    map["gpsLon"] = p.gpsLon;
    map["mediaType"] = p.mediaType;
    map["dateTaken"] = p.dateTaken;
    map["captureDateText"] = p.dateTaken > 0
        ? QDateTime::fromSecsSinceEpoch(p.dateTaken).toString(QStringLiteral("dd/MM/yyyy HH:mm:ss"))
        : QString();
    map["editStackJson"] = p.editStackJson;
    return map;
}

QVariantList MapClusterModel::itemsForCluster(int clusterIndex) const {
    QVariantList list;
    if (clusterIndex < 0 || clusterIndex >= m_clusters.size()) {
        return list;
    }
    const auto& indices = m_clusters[clusterIndex].pointIndices;
    list.reserve(indices.size());
    for (int idx : indices) {
        if (idx >= 0 && idx < m_allPoints.size()) {
            list.push_back(makeItemMap(m_allPoints[idx]));
        }
    }
    return list;
}

QVariantMap MapClusterModel::itemById(qint64 mediaId) const {
    if (mediaId <= 0) return {};
    for (const auto& p : m_allPoints) {
        if (p.id == mediaId) {
            return makeItemMap(p);
        }
    }
    return {};
}

bool MapClusterModel::updateMediaProperty(qint64 mediaId, const QString& key, const QVariant& value) {
    if (mediaId <= 0 || m_allPoints.isEmpty()) return false;
    QHash<qint64, QVariant> single;
    single.insert(mediaId, value);
    return updateMediaProperties(single, key);
}

bool MapClusterModel::updateMediaProperties(const QHash<qint64, QVariant>& valuesById, const QString& key) {
    if (valuesById.isEmpty() || m_allPoints.isEmpty()) return false;
    bool changed = false;
    for (auto& p : m_allPoints) {
        auto it = valuesById.constFind(p.id);
        if (it != valuesById.constEnd()) {
            const QVariant& value = it.value();
            if (key == QLatin1String("rotation")) p.rotation = value.toInt();
            else if (key == QLatin1String("isStarred")) p.isStarred = value.toBool();
            else if (key == QLatin1String("isHidden")) p.isHidden = value.toBool();
            else if (key == QLatin1String("editStackJson")) p.editStackJson = value.toString();
            changed = true;
        }
    }
    if (changed && !m_clusters.isEmpty()) {
        emit dataChanged(index(0), index(static_cast<int>(m_clusters.size()) - 1));
    }
    return changed;
}

bool MapClusterModel::removeMediaByIds(const QSet<qint64>& mediaIds) {
    if (mediaIds.isEmpty() || m_allPoints.isEmpty()) return false;
    bool removed = false;
    for (int i = m_allPoints.size() - 1; i >= 0; --i) {
        if (mediaIds.contains(m_allPoints[i].id)) {
            m_allPoints.removeAt(i);
            removed = true;
        }
    }
    if (removed) {
        rebuildYearIndexAndFilter();
        emit dataStatsChanged();
        recluster(true);
    }
    return removed;
}
