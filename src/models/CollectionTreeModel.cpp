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
            return (r.collection.hasCustomDate || r.collection.displayDate > 0)
                ? QDateTime::fromSecsSinceEpoch(r.collection.displayDate).toString("dd MMM yyyy")
                : QString();
        case ItemCountRole: return r.collection.itemCount;
        case SourcePathRole: return r.collection.sourcePath;
        case DescriptionRole: return r.collection.description;
        case HasCustomDateRole: return r.collection.hasCustomDate;
        case DisplayDateEpochRole: return r.collection.displayDate;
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
        {SourcePathRole, "sourcePath"},
        {DescriptionRole, "description"},
        {HasCustomDateRole, "hasCustomDate"},
        {DisplayDateEpochRole, "displayDateEpoch"}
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
            if (c.type == "album") sec.sectionTitle = tr("Albums");
            else if (c.type == "person") sec.sectionTitle = tr("People");
            else if (c.type == "project") sec.sectionTitle = tr("Projects");
            else sec.sectionTitle = tr("Folders");
            m_rows.push_back(sec);
            lastType = c.type;
            lastYear = -1;
        }

        if (groupByYear && c.type == "folder" && (c.hasCustomDate || c.displayDate > 0)) {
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

qint64 CollectionTreeModel::firstCollectionId() const {
    for (const auto& r : m_rows) {
        if (!r.isSectionHeader && r.collection.id > 0) {
            return r.collection.id;
        }
    }
    return 0;
}

qint64 CollectionTreeModel::adjacentCollectionId(qint64 currentCollectionId, int delta) const {
    if (m_rows.isEmpty()) return 0;
    int idx = m_collectionRowMap.value(currentCollectionId, -1);
    if (idx < 0) {
        return firstCollectionId();
    }
    if (delta == 0) {
        return currentCollectionId;
    }
    int step = delta > 0 ? 1 : -1;
    for (int i = idx + step; i >= 0 && i < m_rows.size(); i += step) {
        if (!m_rows[i].isSectionHeader && m_rows[i].collection.id > 0) {
            return m_rows[i].collection.id;
        }
    }
    return currentCollectionId;
}

void CollectionTreeModel::updateCollectionItemCount(qint64 collectionId, int newCount) {
    int idx = m_collectionRowMap.value(collectionId, -1);
    if (idx < 0 || idx >= m_rows.size()) return;
    if (newCount <= 0 && m_rows[idx].collection.type != "album") {
        beginRemoveRows(QModelIndex(), idx, idx);
        m_rows.removeAt(idx);
        endRemoveRows();
        m_collectionRowMap.clear();
        for (int i = 0; i < m_rows.size(); ++i) {
            if (!m_rows[i].isSectionHeader) {
                m_collectionRowMap.insert(m_rows[i].collection.id, i);
            }
        }
        return;
    }
    m_rows[idx].collection.itemCount = newCount;
    QModelIndex mIdx = index(idx);
    emit dataChanged(mIdx, mIdx, {ItemCountRole});
}
