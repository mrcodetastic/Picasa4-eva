#include "UnifiedGalleryModel.h"
#include <QDateTime>
#include <QUrl>
#include <algorithm>

UnifiedGalleryModel::UnifiedGalleryModel(QObject* parent) : QAbstractListModel(parent) {}

int UnifiedGalleryModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) return 0;
    return m_rows.size();
}

QVariant UnifiedGalleryModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() >= m_rows.size()) return {};
    const auto& r = m_rows[index.row()];
    switch (role) {
        case IsHeaderRole: return r.isHeader;
        case CollectionIdRole: return r.collectionId;
        case CollectionTypeRole: return r.collectionType;
        case TitleRole: return r.title;
        case DateTextRole: return r.dateText;
        case DescriptionRole: return r.description;
        case SourcePathRole: return r.sourcePath;
        case ItemCountRole: return r.itemCount;
        case ItemsRole: return r.items;
        case RowHeightRole: return r.rowHeight;
        default: return {};
    }
}

QHash<int, QByteArray> UnifiedGalleryModel::roleNames() const {
    return {
        {IsHeaderRole, "isHeader"},
        {CollectionIdRole, "collectionId"},
        {CollectionTypeRole, "collectionType"},
        {TitleRole, "title"},
        {DateTextRole, "dateText"},
        {DescriptionRole, "description"},
        {SourcePathRole, "sourcePath"},
        {ItemCountRole, "itemCount"},
        {ItemsRole, "items"},
        {RowHeightRole, "rowHeight"}
    };
}

void UnifiedGalleryModel::setColumns(int cols) {
    cols = qMax(1, cols);
    if (m_columns != cols) {
        m_columns = cols;
        recalculateLayout();
        emit gridLayoutChanged();
    }
}

void UnifiedGalleryModel::setThumbSize(double sz) {
    sz = qBound(80.0, sz, 480.0);
    if (!qFuzzyCompare(m_thumbSize, sz)) {
        m_thumbSize = sz;
        updateRowHeightsOnly();
        emit gridLayoutChanged();
    }
}

void UnifiedGalleryModel::setGridLayout(int cols, double sz) {
    cols = qMax(1, cols);
    sz = qBound(80.0, sz, 480.0);
    const bool colsChanged = (m_columns != cols);
    const bool thumbChanged = !qFuzzyCompare(m_thumbSize, sz);
    if (!colsChanged && !thumbChanged) return;

    m_columns = cols;
    m_thumbSize = sz;
    if (colsChanged) {
        recalculateLayout();
    } else {
        updateRowHeightsOnly();
    }
    emit gridLayoutChanged();
}

QVector<CollectionRecord> UnifiedGalleryModel::rebuild(DatabaseManager* db, const QVector<CollectionRecord>& collections,
                                                       const QString& searchFilter, bool starredOnly, bool showHidden,
                                                       bool videosOnly, bool geotaggedOnly,
                                                       int mediaSortMode, bool mediaSortReversed) {
    m_source.clear();
    QVector<CollectionRecord> matchedCols;
    const QString trimmed = searchFilter.trimmed();
    const bool hasFilter = !trimmed.isEmpty() || starredOnly || videosOnly || geotaggedOnly;

    for (const auto& c : collections) {
        const bool titleMatches = !trimmed.isEmpty() &&
            (c.name.contains(trimmed, Qt::CaseInsensitive) ||
             c.description.contains(trimmed, Qt::CaseInsensitive));

        // If the collection/album title matches the search query, show all items in it (still applying toggle filters)
        const QString itemSearch = titleMatches ? QString() : trimmed;
        auto media = db->getMediaForCollection(c.id, c.type, itemSearch, starredOnly, showHidden,
                                               mediaSortMode, mediaSortReversed, videosOnly, geotaggedOnly);

        if (!media.isEmpty() || (!hasFilter && c.type == "album") || (titleMatches && !starredOnly && !videosOnly && !geotaggedOnly)) {
            CollectionRecord filteredCol = c;
            filteredCol.itemCount = media.size();
            m_source.push_back({filteredCol, media});
            matchedCols.push_back(filteredCol);
        }
    }
    recalculateLayout();
    return matchedCols;
}

namespace {
QString formatDateRange(qint64 minEpoch, qint64 maxEpoch, qint64 fallbackEpoch) {
    if (minEpoch <= 0 && maxEpoch <= 0) {
        if (fallbackEpoch <= 0) return {};
        return QDateTime::fromSecsSinceEpoch(fallbackEpoch).toString("dd MMMM yyyy");
    }
    if (minEpoch <= 0) minEpoch = maxEpoch;
    if (maxEpoch <= 0) maxEpoch = minEpoch;
    if (minEpoch > maxEpoch) qSwap(minEpoch, maxEpoch);

    QDate d1 = QDateTime::fromSecsSinceEpoch(minEpoch).date();
    QDate d2 = QDateTime::fromSecsSinceEpoch(maxEpoch).date();
    if (d1 == d2) {
        return d1.toString("dd MMMM yyyy");
    }
    if (d1.year() == d2.year()) {
        if (d1.month() == d2.month()) {
            return QString("%1 - %2").arg(d1.toString("dd"), d2.toString("dd MMMM yyyy"));
        }
        return QString("%1 - %2").arg(d1.toString("dd MMMM"), d2.toString("dd MMMM yyyy"));
    }
    return QString("%1 - %2").arg(d1.toString("dd MMMM yyyy"), d2.toString("dd MMMM yyyy"));
}
} // namespace

void UnifiedGalleryModel::recalculateLayout() {
    beginResetModel();
    m_rows.clear();
    m_headerYOffsets.clear();
    m_headerRows.clear();
    m_collectionHeights.clear();
    m_collectionYMap.clear();
    m_collectionRowMap.clear();
    m_totalHeight = 0.0;

    double currentY = 0.0;
    const double thumbRowHeight = m_thumbSize + 16.0;

    for (const auto& entry : m_source) {
        const double collectionStartY = currentY;
        qint64 minD = 0;
        qint64 maxD = 0;
        for (const auto& m : entry.media) {
            qint64 d = m.dateTaken > 0 ? m.dateTaken : m.fileMtime;
            if (d > 0) {
                if (minD == 0 || d < minD) minD = d;
                if (maxD == 0 || d > maxD) maxD = d;
            }
        }
        if (minD == 0) minD = entry.col.minDate;
        if (maxD == 0) maxD = entry.col.maxDate;

        GalleryRow header;
        header.isHeader = true;
        header.collectionId = entry.col.id;
        header.collectionType = entry.col.type;
        header.title = entry.col.name;
        header.dateText = formatDateRange(minD, maxD, entry.col.displayDate);
        header.description = entry.col.description;
        header.sourcePath = entry.col.sourcePath;
        header.itemCount = entry.media.size();
        header.yOffset = currentY;
        header.rowHeight = HEADER_HEIGHT;

        m_headerYOffsets.push_back(currentY);
        m_headerRows.push_back(m_rows.size());
        m_collectionYMap.insert(entry.col.id, currentY);
        m_collectionRowMap.insert(entry.col.id, m_rows.size());
        m_rows.push_back(header);
        currentY += HEADER_HEIGHT;

        for (int i = 0; i < entry.media.size(); i += m_columns) {
            GalleryRow row;
            row.isHeader = false;
            row.collectionId = entry.col.id;
            row.yOffset = currentY;
            row.rowHeight = thumbRowHeight;

            for (int j = i; j < qMin(i + m_columns, entry.media.size()); ++j) {
                const auto& m = entry.media[j];
                QString encodedPath = QString::fromUtf8(QUrl::toPercentEncoding(m.fullPath));
                QVariantMap map;
                map["id"] = m.id;
                map["collectionId"] = entry.col.id;
                map["collectionType"] = entry.col.type;
                map["collectionName"] = entry.col.name;
                map["filename"] = m.filename;
                map["fullPath"] = m.fullPath;
                map["thumbUrl"] = "image://thumb/" + encodedPath;
                map["mediaUrlBase"] = "image://media/" + encodedPath;
                map["fileSize"] = m.fileSize;
                map["width"] = m.width;
                map["height"] = m.height;
                map["rotation"] = m.rotation;
                map["isStarred"] = m.isStarred;
                map["isHidden"] = m.isHidden;
                map["hasGps"] = m.hasGps;
                map["mediaType"] = m.mediaType;
                map["editStackJson"] = m.editStackJson;
                row.items.push_back(map);
            }
            m_rows.push_back(row);
            currentY += thumbRowHeight;
        }

        m_collectionHeights.push_back(currentY - collectionStartY);
    }

    m_totalHeight = currentY;
    endResetModel();
}

void UnifiedGalleryModel::updateRowHeightsOnly() {
    if (m_rows.isEmpty()) return;

    m_headerYOffsets.clear();
    m_collectionHeights.clear();
    m_collectionYMap.clear();

    const double thumbRowHeight = m_thumbSize + 16.0;
    double currentY = 0.0;
    double colStartY = 0.0;
    bool inCol = false;

    for (auto& r : m_rows) {
        r.yOffset = currentY;
        if (r.isHeader) {
            if (inCol) {
                m_collectionHeights.push_back(currentY - colStartY);
            }
            colStartY = currentY;
            inCol = true;
            m_headerYOffsets.push_back(currentY);
            m_collectionYMap.insert(r.collectionId, currentY);
        } else {
            r.rowHeight = thumbRowHeight;
        }
        currentY += r.rowHeight;
    }
    if (inCol) {
        m_collectionHeights.push_back(currentY - colStartY);
    }
    m_totalHeight = currentY;
    emit dataChanged(index(0), index(m_rows.size() - 1), {RowHeightRole});
}

void UnifiedGalleryModel::rebuildOffsetsOnly() {
    m_headerYOffsets.clear();
    m_headerRows.clear();
    m_collectionHeights.clear();
    m_collectionYMap.clear();
    m_collectionRowMap.clear();

    double currentY = 0.0;
    double colStartY = 0.0;
    bool inCol = false;

    for (int i = 0; i < m_rows.size(); ++i) {
        auto& r = m_rows[i];
        r.yOffset = currentY;
        if (r.isHeader) {
            if (inCol) {
                m_collectionHeights.push_back(currentY - colStartY);
            }
            colStartY = currentY;
            inCol = true;
            m_headerYOffsets.push_back(currentY);
            m_headerRows.push_back(i);
            m_collectionYMap.insert(r.collectionId, currentY);
            m_collectionRowMap.insert(r.collectionId, i);
        }
        currentY += r.rowHeight;
    }
    if (inCol) {
        m_collectionHeights.push_back(currentY - colStartY);
    }
    m_totalHeight = currentY;
}

bool UnifiedGalleryModel::updateMediaProperty(qint64 mediaId, const QString& key, const QVariant& value) {
    if (mediaId <= 0) return false;
    bool updated = false;

    // 1) Keep m_source in sync so future grid resizes preserve the updated value
    for (auto& entry : m_source) {
        for (auto& m : entry.media) {
            if (m.id == mediaId) {
                if (key == "rotation") m.rotation = value.toInt();
                else if (key == "isStarred") m.isStarred = value.toBool();
                else if (key == "isHidden") m.isHidden = value.toBool();
                else if (key == "editStackJson") m.editStackJson = value.toString();
            }
        }
    }

    // 2) Update only the specific row(s) containing mediaId via dataChanged (no model reset)
    for (int i = 0; i < m_rows.size(); ++i) {
        auto& r = m_rows[i];
        if (r.isHeader) continue;
        bool rowModified = false;
        for (int c = 0; c < r.items.size(); ++c) {
            QVariantMap map = r.items[c].toMap();
            if (map.value("id").toLongLong() == mediaId) {
                map[key] = value;
                r.items[c] = map;
                rowModified = true;
                updated = true;
            }
        }
        if (rowModified) {
            QModelIndex idx = index(i);
            emit dataChanged(idx, idx, {ItemsRole});
        }
    }
    return updated;
}

QHash<qint64, int> UnifiedGalleryModel::removeMediaById(qint64 mediaId) {
    QHash<qint64, int> affectedCounts;
    if (mediaId <= 0) return affectedCounts;

    // Helper to build item map matching recalculateLayout()
    auto makeItemMap = [](const CollectionRecord& col, const MediaRecord& m) {
        QString encodedPath = QString::fromUtf8(QUrl::toPercentEncoding(m.fullPath));
        QVariantMap map;
        map["id"] = m.id;
        map["collectionId"] = col.id;
        map["collectionType"] = col.type;
        map["collectionName"] = col.name;
        map["filename"] = m.filename;
        map["fullPath"] = m.fullPath;
        map["thumbUrl"] = "image://thumb/" + encodedPath;
        map["mediaUrlBase"] = "image://media/" + encodedPath;
        map["fileSize"] = m.fileSize;
        map["width"] = m.width;
        map["height"] = m.height;
        map["rotation"] = m.rotation;
        map["isStarred"] = m.isStarred;
        map["isHidden"] = m.isHidden;
        map["hasGps"] = m.hasGps;
        map["mediaType"] = m.mediaType;
        map["editStackJson"] = m.editStackJson;
        return map;
    };

    for (int sIdx = m_source.size() - 1; sIdx >= 0; --sIdx) {
        auto& entry = m_source[sIdx];
        int firstRemovedPos = -1;
        for (int mIdx = entry.media.size() - 1; mIdx >= 0; --mIdx) {
            if (entry.media[mIdx].id == mediaId) {
                entry.media.removeAt(mIdx);
                firstRemovedPos = mIdx;
            }
        }
        if (firstRemovedPos < 0) continue;

        entry.col.itemCount = entry.media.size();
        affectedCounts.insert(entry.col.id, entry.col.itemCount);

        const int headerIdx = m_collectionRowMap.value(entry.col.id, -1);
        if (headerIdx < 0 || headerIdx >= m_rows.size()) continue;

        int lastRowIdx = headerIdx;
        while (lastRowIdx + 1 < m_rows.size() && !m_rows[lastRowIdx + 1].isHeader) {
            ++lastRowIdx;
        }
        const int oldThumbRowCount = lastRowIdx - headerIdx;

        // If a folder becomes empty, remove its header and thumbnail rows cleanly
        if (entry.media.isEmpty() && entry.col.type != "album") {
            beginRemoveRows(QModelIndex(), headerIdx, lastRowIdx);
            m_rows.remove(headerIdx, lastRowIdx - headerIdx + 1);
            endRemoveRows();
            m_source.removeAt(sIdx);
            rebuildOffsetsOnly();
            continue;
        }

        // Update header item count in-place
        m_rows[headerIdx].itemCount = entry.media.size();
        emit dataChanged(index(headerIdx), index(headerIdx), {ItemCountRole});

        const int newThumbRowCount = (entry.media.size() + m_columns - 1) / m_columns;
        const int firstAffectedThumbRow = firstRemovedPos / m_columns;

        // Update only thumbnail rows from the deleted item's row onward
        for (int tr = firstAffectedThumbRow; tr < newThumbRowCount; ++tr) {
            const int rowIdx = headerIdx + 1 + tr;
            QVariantList rowItems;
            const int startM = tr * m_columns;
            const int endM = qMin(startM + m_columns, entry.media.size());
            rowItems.reserve(endM - startM);
            for (int j = startM; j < endM; ++j) {
                rowItems.push_back(makeItemMap(entry.col, entry.media[j]));
            }
            m_rows[rowIdx].items = rowItems;
        }

        if (firstAffectedThumbRow < newThumbRowCount) {
            emit dataChanged(index(headerIdx + 1 + firstAffectedThumbRow),
                             index(headerIdx + newThumbRowCount),
                             {ItemsRole});
        }

        // If the collection shrank by one or more trailing rows, remove only those trailing rows
        if (newThumbRowCount < oldThumbRowCount) {
            const int remStart = headerIdx + 1 + newThumbRowCount;
            const int remEnd = lastRowIdx;
            beginRemoveRows(QModelIndex(), remStart, remEnd);
            m_rows.remove(remStart, remEnd - remStart + 1);
            endRemoveRows();
        }

        rebuildOffsetsOnly();
    }

    return affectedCounts;
}

QHash<qint64, int> UnifiedGalleryModel::moveMediaInPlace(const QHash<qint64, MediaRecord>& movedRecordsById) {
    QHash<qint64, int> affectedCounts;
    if (movedRecordsById.isEmpty()) return affectedCounts;

    auto makeItemMap = [](const CollectionRecord& col, const MediaRecord& m) {
        QString encodedPath = QString::fromUtf8(QUrl::toPercentEncoding(m.fullPath));
        QVariantMap map;
        map["id"] = m.id;
        map["collectionId"] = col.id;
        map["collectionType"] = col.type;
        map["collectionName"] = col.name;
        map["filename"] = m.filename;
        map["fullPath"] = m.fullPath;
        map["thumbUrl"] = "image://thumb/" + encodedPath;
        map["mediaUrlBase"] = "image://media/" + encodedPath;
        map["fileSize"] = m.fileSize;
        map["width"] = m.width;
        map["height"] = m.height;
        map["rotation"] = m.rotation;
        map["isStarred"] = m.isStarred;
        map["isHidden"] = m.isHidden;
        map["hasGps"] = m.hasGps;
        map["mediaType"] = m.mediaType;
        map["editStackJson"] = m.editStackJson;
        return map;
    };

    const double thumbStride = m_thumbSize + 10.0;

    // 1. Remove moved items from their source folders and update paths in virtual albums
    for (int sIdx = m_source.size() - 1; sIdx >= 0; --sIdx) {
        auto& entry = m_source[sIdx];
        const int headerIdx = m_collectionRowMap.value(entry.col.id, -1);

        if (entry.col.type != "folder") {
            bool anyUpdated = false;
            int minRow = INT_MAX;
            int maxRow = -1;
            for (int mIdx = 0; mIdx < entry.media.size(); ++mIdx) {
                auto it = movedRecordsById.constFind(entry.media[mIdx].id);
                if (it != movedRecordsById.constEnd()) {
                    entry.media[mIdx].fullPath = it->fullPath;
                    entry.media[mIdx].filename = it->filename;
                    entry.media[mIdx].folderCollectionId = it->folderCollectionId;
                    if (headerIdx >= 0) {
                        const int rowIdx = headerIdx + 1 + (mIdx / m_columns);
                        const int colIdx = mIdx % m_columns;
                        if (rowIdx < m_rows.size() && colIdx < m_rows[rowIdx].items.size()) {
                            m_rows[rowIdx].items[colIdx] = makeItemMap(entry.col, entry.media[mIdx]);
                            minRow = qMin(minRow, rowIdx);
                            maxRow = qMax(maxRow, rowIdx);
                            anyUpdated = true;
                        }
                    }
                }
            }
            if (anyUpdated && minRow <= maxRow) {
                emit dataChanged(index(minRow), index(maxRow), {ItemsRole});
            }
            continue;
        }

        int firstRemovedPos = -1;
        for (int mIdx = entry.media.size() - 1; mIdx >= 0; --mIdx) {
            auto it = movedRecordsById.constFind(entry.media[mIdx].id);
            if (it != movedRecordsById.constEnd() && it->folderCollectionId != entry.col.id) {
                entry.media.removeAt(mIdx);
                firstRemovedPos = mIdx;
            }
        }
        if (firstRemovedPos < 0) continue;

        entry.col.itemCount = entry.media.size();
        affectedCounts.insert(entry.col.id, entry.col.itemCount);

        if (headerIdx < 0 || headerIdx >= m_rows.size()) continue;

        int lastRowIdx = headerIdx;
        while (lastRowIdx + 1 < m_rows.size() && !m_rows[lastRowIdx + 1].isHeader) {
            ++lastRowIdx;
        }
        const int oldThumbRowCount = lastRowIdx - headerIdx;

        if (entry.media.isEmpty()) {
            beginRemoveRows(QModelIndex(), headerIdx, lastRowIdx);
            m_rows.remove(headerIdx, lastRowIdx - headerIdx + 1);
            endRemoveRows();
            m_source.removeAt(sIdx);
            rebuildOffsetsOnly();
            continue;
        }

        m_rows[headerIdx].itemCount = entry.media.size();
        emit dataChanged(index(headerIdx), index(headerIdx), {ItemCountRole});

        const int newThumbRowCount = (entry.media.size() + m_columns - 1) / m_columns;
        const int firstAffectedThumbRow = firstRemovedPos / m_columns;

        for (int tr = firstAffectedThumbRow; tr < newThumbRowCount; ++tr) {
            const int rowIdx = headerIdx + 1 + tr;
            QVariantList rowItems;
            const int startM = tr * m_columns;
            const int endM = qMin(startM + m_columns, entry.media.size());
            rowItems.reserve(endM - startM);
            for (int j = startM; j < endM; ++j) {
                rowItems.push_back(makeItemMap(entry.col, entry.media[j]));
            }
            m_rows[rowIdx].items = rowItems;
        }

        if (firstAffectedThumbRow < newThumbRowCount) {
            emit dataChanged(index(headerIdx + 1 + firstAffectedThumbRow),
                             index(headerIdx + newThumbRowCount),
                             {ItemsRole});
        }

        if (newThumbRowCount < oldThumbRowCount) {
            const int remStart = headerIdx + 1 + newThumbRowCount;
            const int remEnd = lastRowIdx;
            beginRemoveRows(QModelIndex(), remStart, remEnd);
            m_rows.remove(remStart, remEnd - remStart + 1);
            endRemoveRows();
        }

        rebuildOffsetsOnly();
    }

    // 2. Append moved items into destination folders that are already in the model
    QHash<qint64, QVector<MediaRecord>> additionsByDest;
    for (auto it = movedRecordsById.cbegin(); it != movedRecordsById.cend(); ++it) {
        additionsByDest[it->folderCollectionId].push_back(it.value());
    }

    for (int sIdx = 0; sIdx < m_source.size(); ++sIdx) {
        auto& entry = m_source[sIdx];
        if (entry.col.type != "folder") continue;
        auto addIt = additionsByDest.constFind(entry.col.id);
        if (addIt == additionsByDest.constEnd() || addIt->isEmpty()) continue;

        QSet<qint64> existingIds;
        existingIds.reserve(entry.media.size());
        for (const auto& m : entry.media) {
            existingIds.insert(m.id);
        }

        const int oldMediaCount = entry.media.size();
        for (const auto& rec : addIt.value()) {
            if (!existingIds.contains(rec.id)) {
                entry.media.push_back(rec);
                existingIds.insert(rec.id);
            }
        }
        if (entry.media.size() == oldMediaCount) continue;

        entry.col.itemCount = entry.media.size();
        affectedCounts.insert(entry.col.id, entry.col.itemCount);

        const int headerIdx = m_collectionRowMap.value(entry.col.id, -1);
        if (headerIdx < 0 || headerIdx >= m_rows.size()) continue;

        int lastRowIdx = headerIdx;
        while (lastRowIdx + 1 < m_rows.size() && !m_rows[lastRowIdx + 1].isHeader) {
            ++lastRowIdx;
        }
        const int oldThumbRowCount = lastRowIdx - headerIdx;
        const int newThumbRowCount = (entry.media.size() + m_columns - 1) / m_columns;

        m_rows[headerIdx].itemCount = entry.media.size();
        emit dataChanged(index(headerIdx), index(headerIdx), {ItemCountRole});

        const int firstAffectedThumbRow = oldMediaCount / m_columns;
        const int existingUpdateEnd = qMin(oldThumbRowCount, newThumbRowCount);
        for (int tr = firstAffectedThumbRow; tr < existingUpdateEnd; ++tr) {
            const int rowIdx = headerIdx + 1 + tr;
            QVariantList rowItems;
            const int startM = tr * m_columns;
            const int endM = qMin(startM + m_columns, entry.media.size());
            rowItems.reserve(endM - startM);
            for (int j = startM; j < endM; ++j) {
                rowItems.push_back(makeItemMap(entry.col, entry.media[j]));
            }
            m_rows[rowIdx].items = rowItems;
        }
        if (firstAffectedThumbRow < existingUpdateEnd) {
            emit dataChanged(index(headerIdx + 1 + firstAffectedThumbRow),
                             index(headerIdx + existingUpdateEnd),
                             {ItemsRole});
        }

        if (newThumbRowCount > oldThumbRowCount) {
            const int insStart = headerIdx + 1 + oldThumbRowCount;
            const int insEnd = headerIdx + newThumbRowCount;
            beginInsertRows(QModelIndex(), insStart, insEnd);
            for (int tr = oldThumbRowCount; tr < newThumbRowCount; ++tr) {
                GalleryRow trow;
                trow.isHeader = false;
                trow.collectionId = entry.col.id;
                trow.collectionType = entry.col.type;
                trow.rowHeight = thumbStride;
                const int startM = tr * m_columns;
                const int endM = qMin(startM + m_columns, entry.media.size());
                trow.items.reserve(endM - startM);
                for (int j = startM; j < endM; ++j) {
                    trow.items.push_back(makeItemMap(entry.col, entry.media[j]));
                }
                m_rows.insert(headerIdx + 1 + tr, trow);
            }
            endInsertRows();
        }

        rebuildOffsetsOnly();
    }

    return affectedCounts;
}

double UnifiedGalleryModel::yOffsetForCollection(qint64 collectionId) const {
    return m_collectionYMap.value(collectionId, 0.0);
}

int UnifiedGalleryModel::rowIndexForCollection(qint64 collectionId) const {
    return m_collectionRowMap.value(collectionId, -1);
}

double UnifiedGalleryModel::yOffsetForRow(int rowIndex) const {
    if (rowIndex < 0 || rowIndex >= m_rows.size()) return 0.0;
    return m_rows[rowIndex].yOffset;
}

double UnifiedGalleryModel::totalContentHeight() const {
    return m_totalHeight;
}

int UnifiedGalleryModel::rowAtY(double y) const {
    if (m_rows.isEmpty()) return -1;
    if (y <= 0.0) return 0;
    auto it = std::upper_bound(m_rows.cbegin(), m_rows.cend(), y,
                               [](double val, const GalleryRow& r) { return val < r.yOffset; });
    if (it == m_rows.cbegin()) return 0;
    return static_cast<int>(std::distance(m_rows.cbegin(), std::prev(it)));
}

double UnifiedGalleryModel::collectionHeightAtY(double y) const {
    if (m_headerYOffsets.isEmpty()) return m_totalHeight;
    if (y <= 0.0) return m_collectionHeights.first();
    auto it = std::upper_bound(m_headerYOffsets.cbegin(), m_headerYOffsets.cend(), y + 1.0);
    if (it == m_headerYOffsets.cbegin()) return m_collectionHeights.first();
    int idx = static_cast<int>(std::distance(m_headerYOffsets.cbegin(), std::prev(it)));
    return m_collectionHeights[idx];
}

qint64 UnifiedGalleryModel::collectionIdAtY(double y) const {
    if (m_headerYOffsets.isEmpty()) return 0;
    if (y <= 0.0) return m_rows[m_headerRows.first()].collectionId;
    auto it = std::upper_bound(m_headerYOffsets.cbegin(), m_headerYOffsets.cend(), y + 1.0);
    if (it == m_headerYOffsets.cbegin()) return m_rows[m_headerRows.first()].collectionId;
    int idx = static_cast<int>(std::distance(m_headerYOffsets.cbegin(), std::prev(it)));
    return m_rows[m_headerRows[idx]].collectionId;
}

int UnifiedGalleryModel::nextHeaderRow(double currentModelY) const {
    if (m_headerYOffsets.isEmpty()) return -1;
    auto it = std::upper_bound(m_headerYOffsets.cbegin(), m_headerYOffsets.cend(), currentModelY + 4.0);
    if (it == m_headerYOffsets.cend()) return m_headerRows.last();
    int idx = static_cast<int>(std::distance(m_headerYOffsets.cbegin(), it));
    return m_headerRows[idx];
}

int UnifiedGalleryModel::prevHeaderRow(double currentModelY) const {
    if (m_headerYOffsets.isEmpty()) return -1;
    for (int i = m_headerYOffsets.size() - 1; i >= 0; --i) {
        if (m_headerYOffsets[i] < currentModelY - 4.0) return m_headerRows[i];
    }
    return m_headerRows.first();
}

int UnifiedGalleryModel::nextHeaderRowAfterRow(int rowIndex) const {
    if (m_headerRows.isEmpty()) return -1;
    auto it = std::upper_bound(m_headerRows.cbegin(), m_headerRows.cend(), rowIndex);
    if (it == m_headerRows.cend()) return m_headerRows.last();
    return *it;
}

int UnifiedGalleryModel::prevHeaderRowBeforeRow(int rowIndex) const {
    if (m_headerRows.isEmpty()) return -1;
    auto it = std::lower_bound(m_headerRows.cbegin(), m_headerRows.cend(), rowIndex);
    if (it == m_headerRows.cbegin()) return m_headerRows.first();
    return *std::prev(it);
}

double UnifiedGalleryModel::nextHeaderY(double currentY) const {
    for (double y : m_headerYOffsets) {
        if (y > currentY + 4.0) return y;
    }
    return m_headerYOffsets.isEmpty() ? 0.0 : m_headerYOffsets.last();
}

double UnifiedGalleryModel::prevHeaderY(double currentY) const {
    for (int i = m_headerYOffsets.size() - 1; i >= 0; --i) {
        if (m_headerYOffsets[i] < currentY - 4.0) return m_headerYOffsets[i];
    }
    return 0.0;
}

QStringList UnifiedGalleryModel::pathsNearY(double currentY, double viewportHeight) const {
    QStringList paths;
    double minY = currentY - viewportHeight;
    double maxY = currentY + viewportHeight * 3.0;
    for (const auto& r : m_rows) {
        if (!r.isHeader && r.yOffset >= minY && r.yOffset <= maxY) {
            for (const auto& v : r.items) {
                paths << v.toMap()["fullPath"].toString();
            }
        }
    }
    return paths;
}

QVariantList UnifiedGalleryModel::itemsForCollection(qint64 collectionId) const {
    QVariantList result;
    for (const auto& r : m_rows) {
        if (!r.isHeader && r.collectionId == collectionId) {
            for (const auto& item : r.items) {
                result.push_back(item);
            }
        }
    }
    return result;
}

QVariantList UnifiedGalleryModel::itemsInRange(qint64 fromId, qint64 toId) const {
    QVariantList flat;
    int idxA = -1;
    int idxB = -1;
    for (const auto& r : m_rows) {
        if (!r.isHeader) {
            for (const auto& item : r.items) {
                qint64 id = item.toMap().value("id").toLongLong();
                if (id == fromId && idxA < 0) idxA = flat.size();
                if (id == toId && idxB < 0) idxB = flat.size();
                flat.push_back(item);
            }
        }
    }
    QVariantList result;
    if (idxA < 0 || idxB < 0) return result;
    int start = qMin(idxA, idxB);
    int end = qMax(idxA, idxB);
    for (int i = start; i <= end; ++i) {
        result.push_back(flat[i]);
    }
    return result;
}

QVariantMap UnifiedGalleryModel::itemById(qint64 mediaId) const {
    if (mediaId <= 0) return {};
    for (const auto& r : m_rows) {
        if (!r.isHeader) {
            for (const auto& item : r.items) {
                QVariantMap m = item.toMap();
                if (m.value("id").toLongLong() == mediaId) {
                    return m;
                }
            }
        }
    }
    return {};
}

int UnifiedGalleryModel::rowIndexForMedia(qint64 mediaId) const {
    if (mediaId <= 0) return -1;
    for (int i = 0; i < m_rows.size(); ++i) {
        const auto& r = m_rows[i];
        if (!r.isHeader) {
            for (const auto& item : r.items) {
                if (item.toMap().value("id").toLongLong() == mediaId) {
                    return i;
                }
            }
        }
    }
    return -1;
}

double UnifiedGalleryModel::rowHeightForRow(int rowIndex) const {
    if (rowIndex < 0 || rowIndex >= m_rows.size()) return 0.0;
    return m_rows[rowIndex].rowHeight;
}

QVariantMap UnifiedGalleryModel::firstItemInCollection(qint64 collectionId) const {
    if (collectionId <= 0) return {};
    for (const auto& r : m_rows) {
        if (!r.isHeader && r.collectionId == collectionId && !r.items.isEmpty()) {
            return r.items.first().toMap();
        }
    }
    return {};
}

QVariantMap UnifiedGalleryModel::firstVisibleItem(double currentModelY) const {
    QVariantMap fallback;
    for (const auto& r : m_rows) {
        if (!r.isHeader && !r.items.isEmpty()) {
            if (fallback.isEmpty()) {
                fallback = r.items.first().toMap();
            }
            if (r.yOffset + r.rowHeight > currentModelY + 4.0) {
                return r.items.first().toMap();
            }
        }
    }
    return fallback;
}

QVariantMap UnifiedGalleryModel::adjacentMediaItem(qint64 currentMediaId, int dx, int dy) const {
    int foundRow = -1;
    int foundCol = -1;
    if (currentMediaId > 0) {
        for (int i = 0; i < m_rows.size(); ++i) {
            const auto& r = m_rows[i];
            if (!r.isHeader) {
                for (int c = 0; c < r.items.size(); ++c) {
                    if (r.items[c].toMap().value("id").toLongLong() == currentMediaId) {
                        foundRow = i;
                        foundCol = c;
                        break;
                    }
                }
            }
            if (foundRow >= 0) break;
        }
    }

    if (foundRow < 0) {
        for (const auto& r : m_rows) {
            if (!r.isHeader && !r.items.isEmpty()) {
                return r.items.first().toMap();
            }
        }
        return {};
    }

    if (dx > 0) {
        if (foundCol + 1 < m_rows[foundRow].items.size()) {
            return m_rows[foundRow].items[foundCol + 1].toMap();
        }
        for (int i = foundRow + 1; i < m_rows.size(); ++i) {
            if (!m_rows[i].isHeader && !m_rows[i].items.isEmpty()) {
                return m_rows[i].items.first().toMap();
            }
        }
        return m_rows[foundRow].items[foundCol].toMap();
    }

    if (dx < 0) {
        if (foundCol - 1 >= 0) {
            return m_rows[foundRow].items[foundCol - 1].toMap();
        }
        for (int i = foundRow - 1; i >= 0; --i) {
            if (!m_rows[i].isHeader && !m_rows[i].items.isEmpty()) {
                return m_rows[i].items.last().toMap();
            }
        }
        return m_rows[foundRow].items[foundCol].toMap();
    }

    if (dy != 0) {
        int step = dy > 0 ? 1 : -1;
        for (int i = foundRow + step; i >= 0 && i < m_rows.size(); i += step) {
            if (!m_rows[i].isHeader && !m_rows[i].items.isEmpty()) {
                int targetCol = qMin(foundCol, static_cast<int>(m_rows[i].items.size()) - 1);
                return m_rows[i].items[targetCol].toMap();
            }
        }
    }

    return m_rows[foundRow].items[foundCol].toMap();
}
