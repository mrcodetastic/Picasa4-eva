#include "CollectionTreeModel.h"
#include <QDateTime>
#include <QDir>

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
        case GpsCountRole: return r.collection.gpsCount;
        case IsHiddenRole: return r.collection.isHidden;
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
        {DisplayDateEpochRole, "displayDateEpoch"},
        {GpsCountRole, "gpsCount"},
        {IsHiddenRole, "isHidden"}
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

QVariantMap CollectionTreeModel::collectionInfo(qint64 collectionId) const {
    QVariantMap m;
    const int idx = m_collectionRowMap.value(collectionId, -1);
    if (idx < 0 || idx >= m_rows.size() || m_rows[idx].isSectionHeader) {
        return m;
    }
    const auto& c = m_rows[idx].collection;
    m["id"] = c.id;
    m["type"] = c.type;
    m["name"] = c.name;
    m["sourcePath"] = c.sourcePath;
    m["itemCount"] = c.itemCount;
    m["gpsCount"] = c.gpsCount;
    m["isHidden"] = c.isHidden;
    return m;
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

void CollectionTreeModel::removeFolderTree(qint64 collectionId, const QString& folderPath) {
    const QString cleanPath = QDir::cleanPath(folderPath.trimmed());
    const QString prefix = cleanPath.isEmpty()
        ? QString()
        : (cleanPath.endsWith('/') ? cleanPath : (cleanPath + '/'));

    QVector<TreeRow> kept;
    kept.reserve(m_rows.size());
    bool anyRemoved = false;

    for (const auto& r : m_rows) {
        if (!r.isSectionHeader && r.collection.type == "folder") {
            const QString colPath = QDir::cleanPath(r.collection.sourcePath);
            const bool matchId = (collectionId > 0 && r.collection.id == collectionId);
            const bool matchPath = !cleanPath.isEmpty() && !colPath.isEmpty() &&
                (colPath.compare(cleanPath, Qt::CaseInsensitive) == 0 ||
                 colPath.startsWith(prefix, Qt::CaseInsensitive));
            if (matchId || matchPath) {
                anyRemoved = true;
                continue;
            }
        }
        kept.push_back(r);
    }

    if (!anyRemoved) return;

    // Prune orphaned year headers (a year header with no following non-header item before next header/end)
    QVector<TreeRow> pruned;
    pruned.reserve(kept.size());
    for (int i = 0; i < kept.size(); ++i) {
        if (kept[i].isSectionHeader && kept[i].isYearHeader) {
            if (i + 1 >= kept.size() || kept[i + 1].isSectionHeader) {
                continue;
            }
        }
        pruned.push_back(kept[i]);
    }

    // Prune orphaned top-level section headers (no non-header item before next section header/end)
    QVector<TreeRow> finalRows;
    finalRows.reserve(pruned.size());
    for (int i = 0; i < pruned.size(); ++i) {
        if (pruned[i].isSectionHeader && !pruned[i].isYearHeader) {
            if (i + 1 >= pruned.size() || (pruned[i + 1].isSectionHeader && !pruned[i + 1].isYearHeader)) {
                continue;
            }
        }
        finalRows.push_back(pruned[i]);
    }

    beginResetModel();
    m_rows = std::move(finalRows);
    m_collectionRowMap.clear();
    for (int i = 0; i < m_rows.size(); ++i) {
        if (!m_rows[i].isSectionHeader) {
            m_collectionRowMap.insert(m_rows[i].collection.id, i);
        }
    }
    endResetModel();
}
