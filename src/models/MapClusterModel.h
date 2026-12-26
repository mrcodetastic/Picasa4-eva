#pragma once

#include <QAbstractListModel>
#include <QSet>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>
#include "db/DatabaseManager.h"

class MapClusterModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int totalPointCount READ totalPointCount NOTIFY dataStatsChanged)
    Q_PROPERTY(int filteredPointCount READ filteredPointCount NOTIFY dataStatsChanged)
    Q_PROPERTY(int visiblePointCount READ visiblePointCount NOTIFY clustersChanged)
    Q_PROPERTY(int clusterCount READ clusterCount NOTIFY clustersChanged)
    Q_PROPERTY(QVariantList availableYears READ availableYears NOTIFY dataStatsChanged)
    Q_PROPERTY(int yearFilter READ yearFilter WRITE setYearFilter NOTIFY dataStatsChanged)

public:
    enum Roles {
        ClusterIndexRole = Qt::UserRole + 1,
        ScreenXRole,
        ScreenYRole,
        LatRole,
        LonRole,
        MinLatRole,
        MaxLatRole,
        MinLonRole,
        MaxLonRole,
        CountRole,
        IsSingleRole,
        CanExpandRole,
        IsVideoRole,
        IsStarredRole,
        ThumbUrlRole,
        RotationRole,
        MediaIdRole,
        FilenameRole,
        CollectionNameRole,
        DateTextRole
    };

    explicit MapClusterModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int totalPointCount() const { return static_cast<int>(m_allPoints.size()); }
    int filteredPointCount() const { return static_cast<int>(m_filteredIndices.size()); }
    int visiblePointCount() const { return m_visiblePointCount; }
    int clusterCount() const { return static_cast<int>(m_clusters.size()); }
    QVariantList availableYears() const { return m_availableYears; }
    int yearFilter() const { return m_yearFilter; }
    void setYearFilter(int year);

    void setPoints(QVector<GeotaggedMediaPoint> points);
    void clear();

    Q_INVOKABLE void updateViewport(double centerLat, double centerLon, double zoomLevel,
                                    double viewportWidth, double viewportHeight,
                                    double cellSizePx = 76.0);
    Q_INVOKABLE QVariantMap activeBounds() const;
    Q_INVOKABLE QVariantMap clusterExpansionTarget(int clusterIndex, double currentZoom,
                                                   double viewportWidth, double viewportHeight,
                                                   double paddingPx = 110.0) const;
    Q_INVOKABLE QVariantList itemsForCluster(int clusterIndex) const;
    Q_INVOKABLE QVariantMap itemById(qint64 mediaId) const;

    bool updateMediaProperty(qint64 mediaId, const QString& key, const QVariant& value);
    bool updateMediaProperties(const QHash<qint64, QVariant>& valuesById, const QString& key);
    bool removeMediaByIds(const QSet<qint64>& mediaIds);

signals:
    void dataStatsChanged();
    void clustersChanged();

private:
    struct Cluster {
        double screenX = 0.0;
        double screenY = 0.0;
        double lat = 0.0;
        double lon = 0.0;
        double minLat = 0.0;
        double maxLat = 0.0;
        double minLon = 0.0;
        double maxLon = 0.0;
        int representativePointIdx = -1;
        bool canExpand = false;
        QVector<int> pointIndices;
    };

    void rebuildYearIndexAndFilter();
    void recluster(bool forceReset = false);
    static QVariantMap makeItemMap(const GeotaggedMediaPoint& p);

    QVector<GeotaggedMediaPoint> m_allPoints;
    QVector<int> m_pointYears;
    QVector<int> m_filteredIndices;
    QVariantList m_availableYears;
    int m_yearFilter = 0; // 0 = All Years

    double m_centerLat = 0.0;
    double m_centerLon = 0.0;
    double m_zoomLevel = 2.0;
    double m_viewportWidth = 0.0;
    double m_viewportHeight = 0.0;
    double m_cellSizePx = 76.0;
    bool m_hasViewport = false;

    QVector<Cluster> m_clusters;
    int m_visiblePointCount = 0;
};
