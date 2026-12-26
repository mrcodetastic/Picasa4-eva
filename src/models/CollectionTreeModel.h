#pragma once

#include <QAbstractListModel>
#include <QVariantMap>
#include "db/DatabaseManager.h"

struct TreeRow {
    bool isSectionHeader = false;
    bool isYearHeader = false;
    QString sectionTitle;
    CollectionRecord collection;
};

class CollectionTreeModel : public QAbstractListModel {
    Q_OBJECT
public:
    enum Roles {
        IsSectionRole = Qt::UserRole + 1,
        IsYearHeaderRole,
        SectionTitleRole,
        CollectionIdRole,
        CollectionTypeRole,
        NameRole,
        DisplayDateRole,
        ItemCountRole,
        SourcePathRole,
        DescriptionRole,
        HasCustomDateRole,
        DisplayDateEpochRole,
        GpsCountRole,
        IsHiddenRole
    };

    explicit CollectionTreeModel(QObject* parent = nullptr);

    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    void setCollections(const QVector<CollectionRecord>& collections, bool groupByYear = true);
    Q_INVOKABLE int rowIndexForCollection(qint64 collectionId) const;
    Q_INVOKABLE qint64 firstCollectionId() const;
    Q_INVOKABLE qint64 adjacentCollectionId(qint64 currentCollectionId, int delta) const;
    Q_INVOKABLE QVariantMap collectionInfo(qint64 collectionId) const;
    void updateCollectionItemCount(qint64 collectionId, int newCount);
    void removeFolderTree(qint64 collectionId, const QString& folderPath);

private:
    QVector<TreeRow> m_rows;
    QHash<qint64, int> m_collectionRowMap;
};
