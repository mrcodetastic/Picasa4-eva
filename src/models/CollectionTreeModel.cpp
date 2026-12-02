#include "CollectionTreeModel.h"
#include <QDateTime>

CollectionTreeModel::CollectionTreeModel(QObject* parent) : QAbstractListModel(parent) {}

int CollectionTreeModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) return 0;
    return m_rows.size();
}

QVariant CollectionTreeModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() >= m_rows.size()) return {};
    const auto& r = m_rows[index.row()];
    switch (role) {
        case IsSectionRole: return r.isSectionHeader;
        case IsYearHeaderRole: return r.isYearHeader;
        case SectionTitleRole: return r.sectionTitle;
        case CollectionIdRole: return r.collection.id;
        case CollectionTypeRole: return r.collection.type;
        case NameRole: return r.collection.name;
        case DisplayDateRole:
            return r.collection.displayDate > 0
                ? QDateTime::fromSecsSinceEpoch(r.collection.displayDate).toString("dd MMM yyyy")
                : QString();
        case ItemCountRole: return r.collection.itemCount;
        case SourcePathRole: return r.collection.sourcePath;
        default: return {};
    }
}

QHash<int, QByteArray> CollectionTreeModel::roleNames() const {
    return {
        {IsSectionRole, "isSection"},
        {IsYearHeaderRole, "isYearHeader"},
        {SectionTitleRole, "sectionTitle"},
        {CollectionIdRole, "collectionId"},
        {CollectionTypeRole, "collectionType"},
        {NameRole, "name"},
        {DisplayDateRole, "displayDate"},
        {ItemCountRole, "itemCount"},
        {SourcePathRole, "sourcePath"}
    };
}

void CollectionTreeModel::setCollections(const QVector<CollectionRecord>& collections, bool groupByYear) {
    beginResetModel();
    m_rows.clear();
    m_collectionRowMap.clear();

    QString lastType;
    int lastYear = -1;

    for (const auto& c : collections) {
        if (c.type != lastType) {
            TreeRow sec;
            sec.isSectionHeader = true;
            sec.isYearHeader = false;
            if (c.type == "album") sec.sectionTitle = "Albums";
            else if (c.type == "person") sec.sectionTitle = "People";
            else if (c.type == "project") sec.sectionTitle = "Projects";
            else sec.sectionTitle = "Folders";
            m_rows.push_back(sec);
            lastType = c.type;
            lastYear = -1;
        }

        if (groupByYear && c.type == "folder" && c.displayDate > 0) {
            int yr = QDateTime::fromSecsSinceEpoch(c.displayDate).date().year();
            if (yr != lastYear) {
                TreeRow yrRow;
                yrRow.isSectionHeader = true;
                yrRow.isYearHeader = true;
                yrRow.sectionTitle = QString::number(yr);
                m_rows.push_back(yrRow);
                lastYear = yr;
            }
        }

        TreeRow item;
        item.isSectionHeader = false;
        item.collection = c;
        m_collectionRowMap.insert(c.id, m_rows.size());
        m_rows.push_back(item);
    }

    endResetModel();
}

int CollectionTreeModel::rowIndexForCollection(qint64 collectionId) const {
    return m_collectionRowMap.value(collectionId, -1);
}
