#pragma once

#include <QAbstractListModel>
#include <QVariantList>
#include "db/DatabaseManager.h"

struct GalleryRow {
    bool isHeader = false;
    qint64 collectionId = 0;
    QString collectionType;
    QString title;
    QString dateText;
    QString description;
    QString sourcePath;
    int itemCount = 0;
    double yOffset = 0.0;
    double rowHeight = 0.0;
    QVariantList items; // For thumbnail rows
};

class UnifiedGalleryModel : public QAbstractListModel {
    Q_OBJECT
    Q_PROPERTY(int columns READ columns WRITE setColumns NOTIFY gridLayoutChanged)
    Q_PROPERTY(double thumbSize READ thumbSize WRITE setThumbSize NOTIFY gridLayoutChanged)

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
        RowHeightRole
    };

    explicit UnifiedGalleryModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    int columns() const { return m_columns; }
    void setColumns(int cols);

    double thumbSize() const { return m_thumbSize; }
    void setThumbSize(double sz);
    Q_INVOKABLE void setGridLayout(int cols, double sz);

    QVector<CollectionRecord> rebuild(DatabaseManager* db, const QVector<CollectionRecord>& collections,
                                      const QString& searchFilter, bool starredOnly, bool showHidden,
                                      bool videosOnly = false, bool geotaggedOnly = false,
                                      int mediaSortMode = 0, bool mediaSortReversed = false);

    Q_INVOKABLE double yOffsetForCollection(qint64 collectionId) const;
    Q_INVOKABLE int rowIndexForCollection(qint64 collectionId) const;
    Q_INVOKABLE double yOffsetForRow(int rowIndex) const;
    Q_INVOKABLE double totalContentHeight() const;
    Q_INVOKABLE int rowAtY(double y) const;
    Q_INVOKABLE double collectionHeightAtY(double y) const;
    Q_INVOKABLE qint64 collectionIdAtY(double y) const;
    Q_INVOKABLE int nextHeaderRow(double currentModelY) const;
    Q_INVOKABLE int prevHeaderRow(double currentModelY) const;
    Q_INVOKABLE int nextHeaderRowAfterRow(int rowIndex) const;
    Q_INVOKABLE int prevHeaderRowBeforeRow(int rowIndex) const;
    Q_INVOKABLE double nextHeaderY(double currentY) const;
    Q_INVOKABLE double prevHeaderY(double currentY) const;
    Q_INVOKABLE QStringList pathsNearY(double currentY, double viewportHeight) const;
    Q_INVOKABLE QVariantList itemsForCollection(qint64 collectionId) const;
    Q_INVOKABLE QVariantList itemsInRange(qint64 fromId, qint64 toId) const;
    Q_INVOKABLE QVariantMap itemById(qint64 mediaId) const;
    Q_INVOKABLE int rowIndexForMedia(qint64 mediaId) const;
    Q_INVOKABLE double rowHeightForRow(int rowIndex) const;
    Q_INVOKABLE QVariantMap firstItemInCollection(qint64 collectionId) const;
    Q_INVOKABLE QVariantMap firstVisibleItem(double currentModelY) const;
    Q_INVOKABLE QVariantMap adjacentMediaItem(qint64 currentMediaId, int dx, int dy) const;

    bool updateMediaProperty(qint64 mediaId, const QString& key, const QVariant& value);
    QHash<qint64, int> removeMediaById(qint64 mediaId);
    QHash<qint64, int> moveMediaInPlace(const QHash<qint64, MediaRecord>& movedRecordsById);

signals:
    void gridLayoutChanged();

private:
    void recalculateLayout();
    void updateRowHeightsOnly();
    void rebuildOffsetsOnly();

    struct CachedCollection {
        CollectionRecord col;
        QVector<MediaRecord> media;
    };

    QVector<CachedCollection> m_source;
    QVector<GalleryRow> m_rows;
    QVector<double> m_headerYOffsets;
    QVector<int> m_headerRows;
    QVector<double> m_collectionHeights;
    QHash<qint64, double> m_collectionYMap;
    QHash<qint64, int> m_collectionRowMap;
    int m_columns = 5;
    double m_thumbSize = 180.0;
    double m_totalHeight = 0.0;
    static constexpr double HEADER_HEIGHT = 76.0;
};
