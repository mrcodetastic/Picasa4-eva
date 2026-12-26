#pragma once

#include <QAbstractListModel>
#include <QCache>
#include <QHash>
#include <QVariantList>
#include <QVector>
#include "db/DatabaseManager.h"

class UnifiedGalleryModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int columns READ columns WRITE setColumns NOTIFY gridLayoutChanged)
    Q_PROPERTY(double thumbSize READ thumbSize WRITE setThumbSize NOTIFY gridLayoutChanged)
    Q_PROPERTY(double headerHeight READ headerHeight WRITE setHeaderHeight NOTIFY gridLayoutChanged)
    Q_PROPERTY(double scrollY READ scrollY WRITE setScrollY NOTIFY viewportChanged)
    Q_PROPERTY(double viewportHeight READ viewportHeight WRITE setViewportHeight NOTIFY viewportChanged)
    Q_PROPERTY(double contentHeight READ totalContentHeight NOTIFY viewportChanged)

public:
    enum Roles {
        IsHeaderRole = Qt::UserRole + 1,
        CollectionIdRole,
        CollectionTypeRole,
        TitleRole,
        DateTextRole,
        DescriptionRole,
        SourcePathRole,
        ItemCountRole,
        ItemsRole,
        RowHeightRole,
        SlotVisibleRole,
        SlotYRole,
        HasCustomDateRole,
        DisplayDateEpochRole,
        GpsCountRole,
        IsHiddenRole
    };

    explicit UnifiedGalleryModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int columns() const { return m_columns; }
    void setColumns(int cols);

    double thumbSize() const { return m_thumbSize; }
    void setThumbSize(double sz);
    double headerHeight() const { return m_headerHeight; }
    void setHeaderHeight(double h);
    Q_INVOKABLE void setGridLayout(int cols, double sz);

    double scrollY() const { return m_scrollY; }
    Q_INVOKABLE void setScrollY(double y);
    Q_INVOKABLE void scrollBy(double deltaY);

    double viewportHeight() const { return m_viewportHeight; }
    Q_INVOKABLE void setViewportHeight(double h);

    Q_INVOKABLE QVariantMap viewportAnchor() const;
    Q_INVOKABLE bool restoreViewportAnchor(qint64 collectionId, int mediaIndex, double pixelOffset);

    QVector<CollectionRecord> rebuild(DatabaseManager* db, const QVector<CollectionRecord>& collections,
                                      const QString& searchFilter, bool starredOnly, bool showHidden,
                                      bool videosOnly = false, bool geotaggedOnly = false,
                                      int mediaSortMode = 0, bool mediaSortReversed = false,
                                      const QHash<qint64, FilteredCollectionCount>* precomputedCounts = nullptr);

    Q_INVOKABLE double yOffsetForCollection(qint64 collectionId) const;
    Q_INVOKABLE int rowIndexForCollection(qint64 collectionId) const;
    Q_INVOKABLE double yOffsetForRow(int rowIndex) const;
    Q_INVOKABLE double totalContentHeight() const;
    Q_INVOKABLE int rowAtY(double y) const;
    Q_INVOKABLE double collectionHeightAtY(double y) const;
    Q_INVOKABLE qint64 collectionIdAtY(double y) const;
    Q_INVOKABLE QVariantMap collectionSummaryAtY(double y) const;
    Q_INVOKABLE int nextHeaderRow(double currentModelY) const;
    Q_INVOKABLE int prevHeaderRow(double currentModelY) const;
    Q_INVOKABLE int nextHeaderRowAfterRow(int rowIndex) const;
    Q_INVOKABLE int prevHeaderRowBeforeRow(int rowIndex) const;
    Q_INVOKABLE double nextHeaderY(double currentY) const;
    Q_INVOKABLE double prevHeaderY(double currentY) const;
    Q_INVOKABLE QStringList pathsNearY(double currentY, double viewportHeight) const;
    QVector<ThumbnailTarget> thumbTargetsNearY(double currentY, double viewportHeight) const;
    Q_INVOKABLE QVariantList itemsForCollection(qint64 collectionId) const;
    Q_INVOKABLE QVariantList itemsInRange(qint64 fromId, qint64 toId) const;
    Q_INVOKABLE QVariantMap itemById(qint64 mediaId) const;
    Q_INVOKABLE int rowIndexForMedia(qint64 mediaId) const;
    Q_INVOKABLE double rowHeightForRow(int rowIndex) const;
    Q_INVOKABLE QVariantMap firstItemInCollection(qint64 collectionId) const;
    Q_INVOKABLE QVariantMap firstVisibleItem(double currentModelY) const;
    Q_INVOKABLE QVariantMap adjacentMediaItem(qint64 currentMediaId, int dx, int dy) const;

    bool updateMediaProperty(qint64 mediaId, const QString& key, const QVariant& value);
    bool updateMediaProperties(const QHash<qint64, QVariant>& valuesById, const QString& key);
    QHash<qint64, int> removeMediaById(qint64 mediaId);
    QHash<qint64, int> removeMediaByIds(const QSet<qint64>& mediaIds);
    QSet<qint64> removeFolderTree(qint64 collectionId, const QString& folderPath);
    QHash<qint64, int> moveMediaInPlace(const QHash<qint64, MediaRecord>& movedRecordsById);

signals:
    void gridLayoutChanged();
    void viewportChanged();

private:
    static constexpr int POOL_SIZE = 32;
    static constexpr double HEADER_HEIGHT = 76.0;
    static constexpr double ROW_VERTICAL_PADDING = 16.0;

    struct CollectionSpan {
        CollectionRecord col;
        QString dateText;
        int headerRow = 0;
        int thumbRowCount = 0;
        double headerY = 0.0;
        double totalHeight = 0.0;
        bool titleMatchesSearch = false;
    };

    struct ViewportSlot {
        bool visible = false;
        double y = 0.0;
        double rowHeight = 0.0;
        bool isHeader = false;
        qint64 collectionId = 0;
        QString collectionType;
        QString title;
        QString dateText;
        QString description;
        QString sourcePath;
        int itemCount = 0;
        int gpsCount = 0;
        bool isHidden = false;
        bool hasCustomDate = false;
        qint64 displayDateEpoch = 0;
        QVariantList items;
        int assignedLogicalRow = -1;
        quint64 assignedGeneration = 0;
    };

    double thumbRowHeight() const { return m_thumbSize + ROW_VERTICAL_PADDING; }
    double maxScrollY() const { return qMax(0.0, m_totalHeight - m_viewportHeight); }

    void recomputeSpans();
    void updateAnchorFromScroll();
    void restoreScrollFromAnchor();
    void refreshVisibleSlots();

    int collectionIndexAtY(double y) const;
    int collectionIndexForRow(int logicalRow) const;
    const QVector<MediaRecord>& mediaForCollection(int colIdx) const;
    QVariantMap makeItemMap(const CollectionRecord& col, const MediaRecord& m) const;
    bool locateMedia(qint64 mediaId, int& outColIdx, int& outMediaIdx) const;

    DatabaseManager* m_db = nullptr;
    QString m_searchFilter;
    bool m_hasFilter = false;
    bool m_starredOnly = false;
    bool m_showHidden = false;
    bool m_videosOnly = false;
    bool m_geotaggedOnly = false;
    int m_mediaSortMode = 0;
    bool m_mediaSortReversed = false;

    QVector<CollectionSpan> m_collections;
    QHash<qint64, int> m_collectionIndexMap;
    int m_totalLogicalRows = 0;
    double m_totalHeight = 0.0;

    mutable QCache<qint64, QVector<MediaRecord>> m_mediaCache;

    QVector<ViewportSlot> m_slots;
    quint64 m_contentGeneration = 1;

    int m_columns = 5;
    double m_thumbSize = 180.0;
    double m_headerHeight = HEADER_HEIGHT;
    double m_scrollY = 0.0;
    double m_viewportHeight = 800.0;

    // Anchor: keeps the exact visible photo pinned when background scans or resizes occur
    qint64 m_anchorCollectionId = 0;
    int m_anchorMediaIndex = -1;
    double m_anchorPixelOffset = 0.0;
};
