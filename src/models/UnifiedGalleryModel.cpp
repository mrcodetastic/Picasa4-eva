#include "UnifiedGalleryModel.h"
#include "cache/ThumbnailProvider.h"

#include <QDateTime>
#include <QDir>
#include <QUrl>
#include <algorithm>
#include <cmath>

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

UnifiedGalleryModel::UnifiedGalleryModel(QObject* parent)
    : QAbstractListModel(parent), m_mediaCache(16), m_slots(POOL_SIZE) {}

int UnifiedGalleryModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) return 0;
    return POOL_SIZE;
}

QVariant UnifiedGalleryModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= m_slots.size()) return {};
    const auto& s = m_slots[index.row()];
    switch (role) {
        case IsHeaderRole: return s.isHeader;
        case CollectionIdRole: return s.collectionId;
        case CollectionTypeRole: return s.collectionType;
        case TitleRole: return s.title;
        case DateTextRole: return s.dateText;
        case DescriptionRole: return s.description;
        case SourcePathRole: return s.sourcePath;
        case ItemCountRole: return s.itemCount;
        case ItemsRole: return s.items;
        case RowHeightRole: return s.rowHeight;
        case SlotVisibleRole: return s.visible;
        case SlotYRole: return s.y;
        case HasCustomDateRole: return s.hasCustomDate;
        case DisplayDateEpochRole: return s.displayDateEpoch;
        case GpsCountRole: return s.gpsCount;
        case IsHiddenRole: return s.isHidden;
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
        {RowHeightRole, "rowHeight"},
        {SlotVisibleRole, "slotVisible"},
        {SlotYRole, "slotY"},
        {HasCustomDateRole, "hasCustomDate"},
        {DisplayDateEpochRole, "displayDateEpoch"},
        {GpsCountRole, "gpsCount"},
        {IsHiddenRole, "isHidden"}
    };
}

void UnifiedGalleryModel::setColumns(int cols) {
    setGridLayout(cols, m_thumbSize);
}

void UnifiedGalleryModel::setThumbSize(double sz) {
    setGridLayout(m_columns, sz);
}

void UnifiedGalleryModel::setHeaderHeight(double h) {
    h = qBound(60.0, h, 200.0);
    if (qFuzzyCompare(m_headerHeight, h)) return;
    m_headerHeight = h;
    recomputeSpans();
    restoreScrollFromAnchor();
    for (int i = 0; i < m_slots.size(); ++i) {
        if (m_slots[i].visible && m_slots[i].isHeader) {
            m_slots[i].rowHeight = m_headerHeight;
            emit dataChanged(index(i), index(i), {RowHeightRole});
        }
    }
    refreshVisibleSlots();
    emit gridLayoutChanged();
    emit viewportChanged();
}

void UnifiedGalleryModel::setGridLayout(int cols, double sz) {
    cols = qMax(1, cols);
    sz = qBound(80.0, sz, 480.0);
    const bool colsChanged = (m_columns != cols);
    const bool thumbChanged = !qFuzzyCompare(m_thumbSize, sz);
    if (!colsChanged && !thumbChanged) return;

    m_columns = cols;
    m_thumbSize = sz;
    recomputeSpans();
    restoreScrollFromAnchor();
    if (colsChanged) {
        ++m_contentGeneration;
    } else {
        // Row items did not change — just update row heights on active slots
        const double rHeight = thumbRowHeight();
        for (int i = 0; i < m_slots.size(); ++i) {
            if (m_slots[i].visible && !m_slots[i].isHeader) {
                m_slots[i].rowHeight = rHeight;
                emit dataChanged(index(i), index(i), {RowHeightRole});
            }
        }
    }
    refreshVisibleSlots();
    emit gridLayoutChanged();
    emit viewportChanged();
}

void UnifiedGalleryModel::setScrollY(double y) {
    const double clamped = qBound(0.0, y, maxScrollY());
    if (qFuzzyCompare(m_scrollY + 1.0, clamped + 1.0)) return;
    m_scrollY = clamped;
    updateAnchorFromScroll();
    refreshVisibleSlots();
    emit viewportChanged();
}

void UnifiedGalleryModel::scrollBy(double deltaY) {
    setScrollY(m_scrollY + deltaY);
}

void UnifiedGalleryModel::setViewportHeight(double h) {
    h = qMax(1.0, h);
    if (qFuzzyCompare(m_viewportHeight, h)) return;
    m_viewportHeight = h;
    m_scrollY = qBound(0.0, m_scrollY, maxScrollY());
    refreshVisibleSlots();
    emit viewportChanged();
}

QVariantMap UnifiedGalleryModel::viewportAnchor() const {
    QVariantMap m;
    m["collectionId"] = m_anchorCollectionId;
    m["mediaIndex"] = m_anchorMediaIndex;
    m["pixelOffset"] = m_anchorPixelOffset;
    return m;
}

bool UnifiedGalleryModel::restoreViewportAnchor(qint64 collectionId, int mediaIndex, double pixelOffset) {
    if (collectionId <= 0 || !m_collectionIndexMap.contains(collectionId)) {
        return false;
    }
    m_anchorCollectionId = collectionId;
    m_anchorMediaIndex = mediaIndex;
    m_anchorPixelOffset = qMax(0.0, pixelOffset);
    restoreScrollFromAnchor();
    refreshVisibleSlots();
    emit viewportChanged();
    return true;
}

QVector<CollectionRecord> UnifiedGalleryModel::rebuild(DatabaseManager* db, const QVector<CollectionRecord>& collections,
                                                       const QString& searchFilter, bool starredOnly, bool showHidden,
                                                       bool videosOnly, bool geotaggedOnly,
                                                       int mediaSortMode, bool mediaSortReversed,
                                                       const QHash<qint64, FilteredCollectionCount>* precomputedCounts) {
    const QString trimmed = searchFilter.trimmed();
    const bool hasFilter = !trimmed.isEmpty() || starredOnly || videosOnly || geotaggedOnly;

    const bool queryChanged = (m_searchFilter != trimmed)
        || (m_starredOnly != starredOnly)
        || (m_showHidden != showHidden)
        || (m_videosOnly != videosOnly)
        || (m_geotaggedOnly != geotaggedOnly)
        || (m_mediaSortMode != mediaSortMode)
        || (m_mediaSortReversed != mediaSortReversed);

    m_db = db;
    m_searchFilter = trimmed;
    m_hasFilter = hasFilter;
    m_starredOnly = starredOnly;
    m_showHidden = showHidden;
    m_videosOnly = videosOnly;
    m_geotaggedOnly = geotaggedOnly;
    m_mediaSortMode = mediaSortMode;
    m_mediaSortReversed = mediaSortReversed;

    m_collections.clear();
    m_mediaCache.clear();

    QVector<CollectionRecord> matchedCols;
    m_collections.reserve(collections.size());
    matchedCols.reserve(collections.size());

    if (!hasFilter) {
        // Fast path: ZERO media_items queries! Only load lightweight collection headers + counts.
        for (const auto& c : collections) {
            if (c.itemCount > 0 || c.type == "album") {
                CollectionSpan span;
                span.col = c;
                span.dateText = c.hasCustomDate
                    ? QDateTime::fromSecsSinceEpoch(c.customDate).date().toString("dd MMMM yyyy")
                    : formatDateRange(c.minDate, c.maxDate, c.displayDate);
                m_collections.push_back(std::move(span));
                matchedCols.push_back(c);
            }
        }
    } else {
        // Single-pass grouped count query (precomputed off the GUI thread when provided); per-collection items lazy-load via m_mediaCache.
        QHash<qint64, FilteredCollectionCount> fetchedCounts;
        const QHash<qint64, FilteredCollectionCount>* countsPtr = precomputedCounts;
        if (!countsPtr) {
            if (db) {
                fetchedCounts = db->getFilteredCollectionCounts(trimmed, starredOnly, showHidden, videosOnly, geotaggedOnly);
            }
            countsPtr = &fetchedCounts;
        }
        const auto& counts = *countsPtr;

        for (const auto& c : collections) {
            const bool titleMatches = !trimmed.isEmpty() &&
                (c.name.contains(trimmed, Qt::CaseInsensitive) ||
                 c.description.contains(trimmed, Qt::CaseInsensitive));
            const auto cnt = counts.value(c.id);
            const int matchedCount = titleMatches ? cnt.flagMatchedCount : cnt.searchMatchedCount;
            if (matchedCount > 0 || (titleMatches && !starredOnly && !videosOnly && !geotaggedOnly)) {
                CollectionRecord filteredCol = c;
                filteredCol.itemCount = matchedCount;
                filteredCol.gpsCount = titleMatches ? cnt.flagGpsCount : cnt.searchGpsCount;
                CollectionSpan span;
                span.col = filteredCol;
                span.titleMatchesSearch = titleMatches;
                span.dateText = c.hasCustomDate
                    ? QDateTime::fromSecsSinceEpoch(c.customDate).date().toString("dd MMMM yyyy")
                    : formatDateRange(c.minDate, c.maxDate, c.displayDate);
                m_collections.push_back(std::move(span));
                matchedCols.push_back(filteredCol);
            }
        }
    }

    recomputeSpans();
    ++m_contentGeneration;

    if (queryChanged) {
        m_scrollY = 0.0;
        updateAnchorFromScroll();
    } else if (m_anchorCollectionId > 0) {
        restoreScrollFromAnchor();
    } else {
        m_scrollY = qBound(0.0, m_scrollY, maxScrollY());
        updateAnchorFromScroll();
    }

    refreshVisibleSlots();
    emit viewportChanged();
    return matchedCols;
}

void UnifiedGalleryModel::recomputeSpans() {
    m_collectionIndexMap.clear();
    m_collectionIndexMap.reserve(m_collections.size());

    const double rHeight = thumbRowHeight();
    int curRow = 0;
    double curY = 0.0;

    for (int i = 0; i < m_collections.size(); ++i) {
        auto& s = m_collections[i];
        s.headerRow = curRow;
        s.headerY = curY;
        s.thumbRowCount = (s.col.itemCount + m_columns - 1) / m_columns;
        s.totalHeight = m_headerHeight + s.thumbRowCount * rHeight;
        m_collectionIndexMap.insert(s.col.id, i);
        curRow += 1 + s.thumbRowCount;
        curY += s.totalHeight;
    }

    m_totalLogicalRows = curRow;
    m_totalHeight = curY;
}

void UnifiedGalleryModel::updateAnchorFromScroll() {
    if (m_collections.isEmpty()) {
        m_anchorCollectionId = 0;
        m_anchorMediaIndex = -1;
        m_anchorPixelOffset = 0.0;
        return;
    }

    const int colIdx = collectionIndexAtY(m_scrollY);
    if (colIdx < 0) return;

    const auto& s = m_collections[colIdx];
    m_anchorCollectionId = s.col.id;
    const double relY = m_scrollY - s.headerY;
    if (relY < m_headerHeight || s.thumbRowCount == 0) {
        m_anchorMediaIndex = -1;
        m_anchorPixelOffset = qMax(0.0, relY);
    } else {
        const double rHeight = thumbRowHeight();
        const int localRow = qBound(0, static_cast<int>((relY - m_headerHeight) / rHeight), s.thumbRowCount - 1);
        m_anchorMediaIndex = localRow * m_columns;
        m_anchorPixelOffset = (relY - m_headerHeight) - localRow * rHeight;
    }
}

void UnifiedGalleryModel::restoreScrollFromAnchor() {
    if (m_collections.isEmpty() || m_anchorCollectionId <= 0) {
        m_scrollY = qBound(0.0, m_scrollY, maxScrollY());
        return;
    }

    const int colIdx = m_collectionIndexMap.value(m_anchorCollectionId, -1);
    if (colIdx < 0) {
        m_scrollY = qBound(0.0, m_scrollY, maxScrollY());
        updateAnchorFromScroll();
        return;
    }

    const auto& s = m_collections[colIdx];
    double targetY = s.headerY;
    if (m_anchorMediaIndex < 0 || s.thumbRowCount == 0) {
        targetY += qBound(0.0, m_anchorPixelOffset, m_headerHeight);
    } else {
        const double rHeight = thumbRowHeight();
        const int clampedMedia = qBound(0, m_anchorMediaIndex, qMax(0, s.col.itemCount - 1));
        const int localRow = clampedMedia / m_columns;
        targetY += m_headerHeight + localRow * rHeight + qBound(0.0, m_anchorPixelOffset, rHeight);
    }
    m_scrollY = qBound(0.0, targetY, maxScrollY());
}

void UnifiedGalleryModel::refreshVisibleSlots() {
    if (m_totalLogicalRows <= 0 || m_collections.isEmpty()) {
        for (int i = 0; i < POOL_SIZE; ++i) {
            if (m_slots[i].visible) {
                m_slots[i].visible = false;
                m_slots[i].assignedLogicalRow = -1;
                emit dataChanged(index(i), index(i), {SlotVisibleRole});
            }
        }
        return;
    }

    const double overscan = thumbRowHeight();
    const double minY = qMax(0.0, m_scrollY - overscan);
    const double maxY = qMin(m_totalHeight, m_scrollY + m_viewportHeight + overscan);

    int firstRow = rowAtY(minY);
    int lastRow = rowAtY(qMax(minY, maxY - 1.0));
    if (firstRow < 0) firstRow = 0;
    if (lastRow < firstRow) lastRow = firstRow;
    if (lastRow - firstRow + 1 > POOL_SIZE) {
        lastRow = firstRow + POOL_SIZE - 1;
    }

    bool slotUsed[POOL_SIZE] = {};
    const double rHeight = thumbRowHeight();

    for (int logicalRow = firstRow; logicalRow <= lastRow; ++logicalRow) {
        const int colIdx = collectionIndexForRow(logicalRow);
        if (colIdx < 0) continue;

        const auto& span = m_collections[colIdx];
        const int localIdx = logicalRow - span.headerRow;
        const bool isHeader = (localIdx == 0);
        const double rowY = isHeader ? span.headerY : (span.headerY + m_headerHeight + (localIdx - 1) * rHeight);
        const double slotY = rowY - m_scrollY;

        const int slotIdx = logicalRow % POOL_SIZE;
        slotUsed[slotIdx] = true;
        auto& slot = m_slots[slotIdx];

        if (slot.visible && slot.assignedLogicalRow == logicalRow && slot.assignedGeneration == m_contentGeneration) {
            if (!qFuzzyCompare(slot.y + 1.0, slotY + 1.0)) {
                slot.y = slotY;
                emit dataChanged(index(slotIdx), index(slotIdx), {SlotYRole});
            }
            continue;
        }

        slot.visible = true;
        slot.y = slotY;
        slot.isHeader = isHeader;
        slot.collectionId = span.col.id;
        slot.collectionType = span.col.type;
        slot.assignedLogicalRow = logicalRow;
        slot.assignedGeneration = m_contentGeneration;

        if (isHeader) {
            slot.rowHeight = m_headerHeight;
            slot.title = span.col.name;
            slot.dateText = span.dateText;
            slot.description = span.col.description;
            slot.sourcePath = span.col.sourcePath;
            slot.itemCount = span.col.itemCount;
            slot.gpsCount = span.col.gpsCount;
            slot.isHidden = span.col.isHidden;
            slot.hasCustomDate = span.col.hasCustomDate;
            slot.displayDateEpoch = span.col.displayDate;
            slot.items.clear();
        } else {
            slot.rowHeight = rHeight;
            slot.title.clear();
            slot.dateText.clear();
            slot.description.clear();
            slot.sourcePath.clear();
            slot.itemCount = span.col.itemCount;
            slot.gpsCount = span.col.gpsCount;
            slot.isHidden = span.col.isHidden;
            slot.hasCustomDate = false;
            slot.displayDateEpoch = 0;

            const auto& media = mediaForCollection(colIdx);
            const int startM = (localIdx - 1) * m_columns;
            const int endM = qMin(startM + m_columns, static_cast<int>(media.size()));
            QVariantList rowItems;
            rowItems.reserve(qMax(0, endM - startM));
            for (int j = startM; j < endM; ++j) {
                rowItems.push_back(makeItemMap(span.col, media[j]));
            }
            slot.items = std::move(rowItems);
        }

        emit dataChanged(index(slotIdx), index(slotIdx));
    }

    for (int i = 0; i < POOL_SIZE; ++i) {
        if (!slotUsed[i] && m_slots[i].visible) {
            m_slots[i].visible = false;
            m_slots[i].assignedLogicalRow = -1;
            emit dataChanged(index(i), index(i), {SlotVisibleRole});
        }
    }
}

int UnifiedGalleryModel::collectionIndexAtY(double y) const {
    if (m_collections.isEmpty()) return -1;
    if (y <= 0.0) return 0;
    auto it = std::upper_bound(m_collections.cbegin(), m_collections.cend(), y,
                               [](double val, const CollectionSpan& s) { return val < s.headerY; });
    if (it == m_collections.cbegin()) return 0;
    return static_cast<int>(std::distance(m_collections.cbegin(), std::prev(it)));
}

int UnifiedGalleryModel::collectionIndexForRow(int logicalRow) const {
    if (m_collections.isEmpty() || logicalRow < 0 || logicalRow >= m_totalLogicalRows) return -1;
    auto it = std::upper_bound(m_collections.cbegin(), m_collections.cend(), logicalRow,
                               [](int val, const CollectionSpan& s) { return val < s.headerRow; });
    if (it == m_collections.cbegin()) return 0;
    return static_cast<int>(std::distance(m_collections.cbegin(), std::prev(it)));
}

const QVector<MediaRecord>& UnifiedGalleryModel::mediaForCollection(int colIdx) const {
    static const QVector<MediaRecord> empty;
    if (colIdx < 0 || colIdx >= m_collections.size()) return empty;

    const auto& span = m_collections[colIdx];
    const auto& col = span.col;

    if (auto* cached = m_mediaCache.object(col.id)) {
        return *cached;
    }
    if (!m_db) return empty;

    const QString itemSearch = (m_hasFilter && !m_searchFilter.isEmpty() && !span.titleMatchesSearch)
        ? m_searchFilter : QString();
    auto* loaded = new QVector<MediaRecord>(
        m_db->getMediaForCollection(col.id, col.type, itemSearch,
                                    m_starredOnly, m_showHidden,
                                    m_mediaSortMode, m_mediaSortReversed,
                                    m_videosOnly, m_geotaggedOnly));
    m_mediaCache.insert(col.id, loaded, 1);
    return *loaded;
}

QVariantMap UnifiedGalleryModel::makeItemMap(const CollectionRecord& col, const MediaRecord& m) const {
    const QString encodedPath = QString::fromUtf8(QUrl::toPercentEncoding(m.fullPath));
    QVariantMap map;
    map["id"] = m.id;
    map["collectionId"] = col.id;
    map["collectionType"] = col.type;
    map["collectionName"] = col.name;
    map["collectionDescription"] = col.description;
    map["filename"] = m.filename;
    map["fullPath"] = m.fullPath;
    map["thumbUrl"] = ThumbnailProvider::buildThumbUrl(m.fullPath, m.fileFingerprint);
    map["mediaUrlBase"] = "image://media/" + encodedPath;
    map["fileSize"] = m.fileSize;
    map["width"] = m.width;
    map["height"] = m.height;
    map["rotation"] = m.rotation;
    map["isStarred"] = m.isStarred;
    map["isHidden"] = m.isHidden;
    map["hasGps"] = m.hasGps;
    map["gpsLat"] = m.gpsLat;
    map["gpsLon"] = m.gpsLon;
    map["mediaType"] = m.mediaType;
    const qint64 captureTs = m.dateTaken > 0 ? m.dateTaken : m.fileMtime;
    map["dateTaken"] = captureTs;
    map["captureDateText"] = captureTs > 0
        ? QDateTime::fromSecsSinceEpoch(captureTs).toString("dd/MM/yyyy HH:mm:ss")
        : QString();
    map["editStackJson"] = m.editStackJson;
    return map;
}

bool UnifiedGalleryModel::locateMedia(qint64 mediaId, int& outColIdx, int& outMediaIdx) const {
    if (mediaId <= 0 || m_collections.isEmpty()) return false;

    // 1. Fast path: check currently cached / visible collections first
    for (int i = 0; i < m_slots.size(); ++i) {
        const auto& s = m_slots[i];
        if (!s.visible || s.isHeader) continue;
        const int colIdx = m_collectionIndexMap.value(s.collectionId, -1);
        if (colIdx < 0) continue;
        const auto& media = mediaForCollection(colIdx);
        for (int j = 0; j < media.size(); ++j) {
            if (media[j].id == mediaId) {
                outColIdx = colIdx;
                outMediaIdx = j;
                return true;
            }
        }
    }

    // 2. Direct DB lookup to find the folder collection containing mediaId
    if (m_db) {
        const MediaRecord rec = m_db->getMediaById(mediaId);
        if (rec.id > 0) {
            const int colIdx = m_collectionIndexMap.value(rec.folderCollectionId, -1);
            if (colIdx >= 0) {
                const auto& media = mediaForCollection(colIdx);
                for (int j = 0; j < media.size(); ++j) {
                    if (media[j].id == mediaId) {
                        outColIdx = colIdx;
                        outMediaIdx = j;
                        return true;
                    }
                }
            }
        }
    }

    // 3. Fallback for virtual albums
    for (int c = 0; c < m_collections.size(); ++c) {
        if (m_collections[c].col.type == "folder") continue;
        const auto& media = mediaForCollection(c);
        for (int j = 0; j < media.size(); ++j) {
            if (media[j].id == mediaId) {
                outColIdx = c;
                outMediaIdx = j;
                return true;
            }
        }
    }
    return false;
}

double UnifiedGalleryModel::yOffsetForCollection(qint64 collectionId) const {
    const int idx = m_collectionIndexMap.value(collectionId, -1);
    return (idx >= 0) ? m_collections[idx].headerY : 0.0;
}

int UnifiedGalleryModel::rowIndexForCollection(qint64 collectionId) const {
    const int idx = m_collectionIndexMap.value(collectionId, -1);
    return (idx >= 0) ? m_collections[idx].headerRow : -1;
}

double UnifiedGalleryModel::yOffsetForRow(int rowIndex) const {
    const int colIdx = collectionIndexForRow(rowIndex);
    if (colIdx < 0) return 0.0;
    const auto& s = m_collections[colIdx];
    const int localIdx = rowIndex - s.headerRow;
    if (localIdx <= 0) return s.headerY;
    return s.headerY + m_headerHeight + (localIdx - 1) * thumbRowHeight();
}

double UnifiedGalleryModel::rowHeightForRow(int rowIndex) const {
    const int colIdx = collectionIndexForRow(rowIndex);
    if (colIdx < 0) return 0.0;
    return (rowIndex == m_collections[colIdx].headerRow) ? m_headerHeight : thumbRowHeight();
}

double UnifiedGalleryModel::totalContentHeight() const {
    return m_totalHeight;
}

int UnifiedGalleryModel::rowAtY(double y) const {
    const int colIdx = collectionIndexAtY(y);
    if (colIdx < 0) return -1;
    const auto& s = m_collections[colIdx];
    const double relY = y - s.headerY;
    if (relY < m_headerHeight || s.thumbRowCount == 0) {
        return s.headerRow;
    }
    const int localRow = qBound(0, static_cast<int>((relY - m_headerHeight) / thumbRowHeight()), s.thumbRowCount - 1);
    return s.headerRow + 1 + localRow;
}

double UnifiedGalleryModel::collectionHeightAtY(double y) const {
    const int colIdx = collectionIndexAtY(y + 1.0);
    return (colIdx >= 0) ? m_collections[colIdx].totalHeight : m_totalHeight;
}

qint64 UnifiedGalleryModel::collectionIdAtY(double y) const {
    const int colIdx = collectionIndexAtY(y + 1.0);
    return (colIdx >= 0) ? m_collections[colIdx].col.id : 0;
}

QVariantMap UnifiedGalleryModel::collectionSummaryAtY(double y) const {
    QVariantMap res;
    const int colIdx = collectionIndexAtY(y + 1.0);
    if (colIdx < 0 || colIdx >= m_collections.size()) return res;
    const auto& s = m_collections[colIdx];
    res["collectionId"] = s.col.id;
    res["title"] = s.col.name;
    res["dateText"] = s.dateText;
    res["itemCount"] = s.col.itemCount;
    return res;
}

int UnifiedGalleryModel::nextHeaderRow(double currentModelY) const {
    if (m_collections.isEmpty()) return -1;
    auto it = std::upper_bound(m_collections.cbegin(), m_collections.cend(), currentModelY + 4.0,
                               [](double val, const CollectionSpan& s) { return val < s.headerY; });
    if (it == m_collections.cend()) return m_collections.last().headerRow;
    return it->headerRow;
}

int UnifiedGalleryModel::prevHeaderRow(double currentModelY) const {
    if (m_collections.isEmpty()) return -1;
    for (int i = m_collections.size() - 1; i >= 0; --i) {
        if (m_collections[i].headerY < currentModelY - 4.0) {
            return m_collections[i].headerRow;
        }
    }
    return m_collections.first().headerRow;
}

int UnifiedGalleryModel::nextHeaderRowAfterRow(int rowIndex) const {
    if (m_collections.isEmpty()) return -1;
    auto it = std::upper_bound(m_collections.cbegin(), m_collections.cend(), rowIndex,
                               [](int val, const CollectionSpan& s) { return val < s.headerRow; });
    if (it == m_collections.cend()) return m_collections.last().headerRow;
    return it->headerRow;
}

int UnifiedGalleryModel::prevHeaderRowBeforeRow(int rowIndex) const {
    if (m_collections.isEmpty()) return -1;
    auto it = std::lower_bound(m_collections.cbegin(), m_collections.cend(), rowIndex,
                               [](const CollectionSpan& s, int val) { return s.headerRow < val; });
    if (it == m_collections.cbegin()) return m_collections.first().headerRow;
    return std::prev(it)->headerRow;
}

double UnifiedGalleryModel::nextHeaderY(double currentY) const {
    const int row = nextHeaderRow(currentY);
    return (row >= 0) ? yOffsetForRow(row) : 0.0;
}

double UnifiedGalleryModel::prevHeaderY(double currentY) const {
    const int row = prevHeaderRow(currentY);
    return (row >= 0) ? yOffsetForRow(row) : 0.0;
}

QStringList UnifiedGalleryModel::pathsNearY(double currentY, double viewportHeight) const {
    QStringList paths;
    if (m_collections.isEmpty()) return paths;

    const double minY = qMax(0.0, currentY - viewportHeight);
    const double maxY = qMin(m_totalHeight, currentY + viewportHeight * 3.0);
    const int startCol = qMax(0, collectionIndexAtY(minY));
    const int endCol = qMax(startCol, collectionIndexAtY(maxY));
    const double rHeight = thumbRowHeight();

    for (int c = startCol; c <= endCol && c < m_collections.size(); ++c) {
        const auto& span = m_collections[c];
        if (span.thumbRowCount <= 0) continue;
        const auto& media = mediaForCollection(c);
        const int firstLocal = qMax(0, static_cast<int>((minY - (span.headerY + m_headerHeight)) / rHeight));
        const int lastLocal = qMin(span.thumbRowCount - 1, static_cast<int>((maxY - (span.headerY + m_headerHeight)) / rHeight));
        const int startM = firstLocal * m_columns;
        const int endM = qMin((lastLocal + 1) * m_columns, static_cast<int>(media.size()));
        for (int j = startM; j < endM; ++j) {
            paths.push_back(media[j].fullPath);
        }
    }
    return paths;
}

QVector<ThumbnailTarget> UnifiedGalleryModel::thumbTargetsNearY(double currentY, double viewportHeight) const {
    QVector<ThumbnailTarget> targets;
    if (m_collections.isEmpty()) return targets;

    const double minY = qMax(0.0, currentY - viewportHeight);
    const double maxY = qMin(m_totalHeight, currentY + viewportHeight * 3.0);
    const int startCol = qMax(0, collectionIndexAtY(minY));
    const int endCol = qMax(startCol, collectionIndexAtY(maxY));
    const double rHeight = thumbRowHeight();

    for (int c = startCol; c <= endCol && c < m_collections.size(); ++c) {
        const auto& span = m_collections[c];
        if (span.thumbRowCount <= 0) continue;
        const auto& media = mediaForCollection(c);
        const int firstLocal = qMax(0, static_cast<int>((minY - (span.headerY + m_headerHeight)) / rHeight));
        const int lastLocal = qMin(span.thumbRowCount - 1, static_cast<int>((maxY - (span.headerY + m_headerHeight)) / rHeight));
        const int startM = firstLocal * m_columns;
        const int endM = qMin((lastLocal + 1) * m_columns, static_cast<int>(media.size()));
        for (int j = startM; j < endM; ++j) {
            targets.push_back({media[j].fullPath, media[j].fileFingerprint});
        }
    }
    return targets;
}

QVariantList UnifiedGalleryModel::itemsForCollection(qint64 collectionId) const {
    QVariantList result;
    const int colIdx = m_collectionIndexMap.value(collectionId, -1);
    if (colIdx < 0) return result;
    const auto& col = m_collections[colIdx].col;
    const auto& media = mediaForCollection(colIdx);
    result.reserve(media.size());
    for (const auto& m : media) {
        result.push_back(makeItemMap(col, m));
    }
    return result;
}

QVariantList UnifiedGalleryModel::itemsInRange(qint64 fromId, qint64 toId) const {
    QVariantList result;
    int colA = -1, idxA = -1, colB = -1, idxB = -1;
    if (!locateMedia(fromId, colA, idxA) || !locateMedia(toId, colB, idxB)) {
        return result;
    }
    if (colA > colB || (colA == colB && idxA > idxB)) {
        qSwap(colA, colB);
        qSwap(idxA, idxB);
    }

    for (int c = colA; c <= colB; ++c) {
        const auto& col = m_collections[c].col;
        const auto& media = mediaForCollection(c);
        const int start = (c == colA) ? idxA : 0;
        const int end = (c == colB) ? qMin(idxB, static_cast<int>(media.size()) - 1) : (static_cast<int>(media.size()) - 1);
        for (int j = start; j <= end; ++j) {
            result.push_back(makeItemMap(col, media[j]));
        }
    }
    return result;
}

QVariantMap UnifiedGalleryModel::itemById(qint64 mediaId) const {
    int colIdx = -1, mediaIdx = -1;
    if (!locateMedia(mediaId, colIdx, mediaIdx)) return {};
    const auto& media = mediaForCollection(colIdx);
    if (mediaIdx < 0 || mediaIdx >= media.size()) return {};
    return makeItemMap(m_collections[colIdx].col, media[mediaIdx]);
}

int UnifiedGalleryModel::rowIndexForMedia(qint64 mediaId) const {
    int colIdx = -1, mediaIdx = -1;
    if (!locateMedia(mediaId, colIdx, mediaIdx)) return -1;
    return m_collections[colIdx].headerRow + 1 + (mediaIdx / m_columns);
}

QVariantMap UnifiedGalleryModel::firstItemInCollection(qint64 collectionId) const {
    const int colIdx = m_collectionIndexMap.value(collectionId, -1);
    if (colIdx < 0) return {};
    const auto& media = mediaForCollection(colIdx);
    if (media.isEmpty()) return {};
    return makeItemMap(m_collections[colIdx].col, media.first());
}

QVariantMap UnifiedGalleryModel::firstVisibleItem(double currentModelY) const {
    if (m_collections.isEmpty()) return {};
    const int row = rowAtY(currentModelY + 4.0);
    const int colIdx = collectionIndexForRow(row);
    if (colIdx < 0) return {};

    const auto& span = m_collections[colIdx];
    const int localIdx = row - span.headerRow;
    if (localIdx > 0 && span.thumbRowCount > 0) {
        const auto& media = mediaForCollection(colIdx);
        const int mediaIdx = (localIdx - 1) * m_columns;
        if (mediaIdx >= 0 && mediaIdx < media.size()) {
            return makeItemMap(span.col, media[mediaIdx]);
        }
    }
    // Header row at top — pick first item in this or subsequent collection
    for (int c = colIdx; c < m_collections.size(); ++c) {
        const auto& media = mediaForCollection(c);
        if (!media.isEmpty()) {
            return makeItemMap(m_collections[c].col, media.first());
        }
    }
    return {};
}

QVariantMap UnifiedGalleryModel::adjacentMediaItem(qint64 currentMediaId, int dx, int dy) const {
    int colIdx = -1, mediaIdx = -1;
    if (!locateMedia(currentMediaId, colIdx, mediaIdx)) {
        return firstVisibleItem(m_scrollY);
    }

    const auto& curMedia = mediaForCollection(colIdx);
    if (dx > 0) {
        if (mediaIdx + 1 < curMedia.size()) {
            return makeItemMap(m_collections[colIdx].col, curMedia[mediaIdx + 1]);
        }
        for (int c = colIdx + 1; c < m_collections.size(); ++c) {
            const auto& m = mediaForCollection(c);
            if (!m.isEmpty()) return makeItemMap(m_collections[c].col, m.first());
        }
        return makeItemMap(m_collections[colIdx].col, curMedia[mediaIdx]);
    }

    if (dx < 0) {
        if (mediaIdx - 1 >= 0) {
            return makeItemMap(m_collections[colIdx].col, curMedia[mediaIdx - 1]);
        }
        for (int c = colIdx - 1; c >= 0; --c) {
            const auto& m = mediaForCollection(c);
            if (!m.isEmpty()) return makeItemMap(m_collections[c].col, m.last());
        }
        return makeItemMap(m_collections[colIdx].col, curMedia[mediaIdx]);
    }

    if (dy != 0) {
        const int curCol = mediaIdx % m_columns;
        const int curRow = mediaIdx / m_columns;
        const int targetRow = curRow + (dy > 0 ? 1 : -1);
        const int curRowCount = (curMedia.size() + m_columns - 1) / m_columns;
        if (targetRow >= 0 && targetRow < curRowCount) {
            const int targetIdx = qMin(targetRow * m_columns + curCol, static_cast<int>(curMedia.size()) - 1);
            return makeItemMap(m_collections[colIdx].col, curMedia[targetIdx]);
        }
        const int step = dy > 0 ? 1 : -1;
        for (int c = colIdx + step; c >= 0 && c < m_collections.size(); c += step) {
            const auto& m = mediaForCollection(c);
            if (m.isEmpty()) continue;
            const int rowsInCol = (m.size() + m_columns - 1) / m_columns;
            const int rowInTarget = (step > 0) ? 0 : (rowsInCol - 1);
            const int targetIdx = qMin(rowInTarget * m_columns + curCol, static_cast<int>(m.size()) - 1);
            return makeItemMap(m_collections[c].col, m[targetIdx]);
        }
    }

    return makeItemMap(m_collections[colIdx].col, curMedia[mediaIdx]);
}

bool UnifiedGalleryModel::updateMediaProperty(qint64 mediaId, const QString& key, const QVariant& value) {
    if (mediaId <= 0) return false;
    QHash<qint64, QVariant> single;
    single.insert(mediaId, value);
    return updateMediaProperties(single, key);
}

bool UnifiedGalleryModel::updateMediaProperties(const QHash<qint64, QVariant>& valuesById, const QString& key) {
    if (valuesById.isEmpty()) return false;
    bool updated = false;

    auto applyToRecord = [&](MediaRecord& m, const QVariant& value) {
        if (key == "rotation") m.rotation = value.toInt();
        else if (key == "isStarred") m.isStarred = value.toBool();
        else if (key == "isHidden") m.isHidden = value.toBool();
        else if (key == "editStackJson") m.editStackJson = value.toString();
    };

    for (const qint64 colId : m_mediaCache.keys()) {
        if (auto* vec = m_mediaCache.object(colId)) {
            for (auto& m : *vec) {
                auto it = valuesById.constFind(m.id);
                if (it != valuesById.constEnd()) {
                    applyToRecord(m, it.value());
                    updated = true;
                }
            }
        }
    }

    for (int i = 0; i < m_slots.size(); ++i) {
        auto& s = m_slots[i];
        if (!s.visible || s.isHeader) continue;
        bool rowChanged = false;
        for (int c = 0; c < s.items.size(); ++c) {
            QVariantMap map = s.items[c].toMap();
            auto it = valuesById.constFind(map.value("id").toLongLong());
            if (it != valuesById.constEnd()) {
                map[key] = it.value();
                s.items[c] = map;
                rowChanged = true;
                updated = true;
            }
        }
        if (rowChanged) {
            emit dataChanged(index(i), index(i), {ItemsRole});
        }
    }
    return updated;
}

QHash<qint64, int> UnifiedGalleryModel::removeMediaById(qint64 mediaId) {
    if (mediaId <= 0) return {};
    return removeMediaByIds({mediaId});
}

QHash<qint64, int> UnifiedGalleryModel::removeMediaByIds(const QSet<qint64>& mediaIds) {
    QHash<qint64, int> affectedCounts;
    if (mediaIds.isEmpty()) return affectedCounts;

    qint64 primaryDeletedColId = 0;
    int firstDeletedIdxInPrimary = -1;
    int deletedBeforeAnchor = 0;
    bool anchorWasDeleted = false;

    // Remove from any cached collections and update counts in one batch
    for (int i = m_collections.size() - 1; i >= 0; --i) {
        const qint64 colId = m_collections[i].col.id;
        QVector<MediaRecord>* vec = m_mediaCache.object(colId);

        if (!vec) continue;
        bool removed = false;
        int firstDeletedHere = -1;
        int deletedBeforeAnchorHere = 0;
        bool anchorDeletedHere = false;

        for (int m = 0; m < vec->size(); ++m) {
            if (mediaIds.contains((*vec)[m].id)) {
                if (firstDeletedHere < 0) firstDeletedHere = m;
                if (colId == m_anchorCollectionId && m_anchorMediaIndex >= 0) {
                    if (m < m_anchorMediaIndex) {
                        ++deletedBeforeAnchorHere;
                    } else if (m == m_anchorMediaIndex) {
                        anchorDeletedHere = true;
                    }
                }
            }
        }

        if (firstDeletedHere < 0) continue;

        for (int m = vec->size() - 1; m >= 0; --m) {
            if (mediaIds.contains((*vec)[m].id)) {
                vec->removeAt(m);
                removed = true;
            }
        }
        if (!removed) continue;

        if (colId == m_anchorCollectionId || primaryDeletedColId == 0) {
            primaryDeletedColId = colId;
            firstDeletedIdxInPrimary = firstDeletedHere;
            if (colId == m_anchorCollectionId) {
                deletedBeforeAnchor = deletedBeforeAnchorHere;
                anchorWasDeleted = anchorDeletedHere;
            }
        }

        m_collections[i].col.itemCount = vec->size();
        int remainingGps = 0;
        for (const auto& rec : *vec) {
            if (rec.hasGps && (rec.gpsLat != 0.0 || rec.gpsLon != 0.0)) ++remainingGps;
        }
        m_collections[i].col.gpsCount = remainingGps;
        affectedCounts.insert(colId, m_collections[i].col.itemCount);
        if (vec->isEmpty() && m_collections[i].col.type != "album") {
            m_collections.removeAt(i);
            m_mediaCache.remove(colId);
        }
    }

    if (!affectedCounts.isEmpty()) {
        recomputeSpans();
        ++m_contentGeneration;

        // Keep viewport positioned at the thumbnail just before the deleted items
        // instead of letting shifted-up items push the user past the deletion point.
        if (primaryDeletedColId > 0 && m_collectionIndexMap.contains(primaryDeletedColId)) {
            const int targetIdx = qMax(0, firstDeletedIdxInPrimary - 1);
            if (primaryDeletedColId == m_anchorCollectionId) {
                if (anchorWasDeleted || deletedBeforeAnchor > 0) {
                    m_anchorMediaIndex = targetIdx;
                    m_anchorPixelOffset = 0.0;
                }
            } else {
                // Deletions occurred in a collection other than the current anchor;
                // jump to the thumbnail just before the deletions if not already visible.
                const auto& span = m_collections[m_collectionIndexMap.value(primaryDeletedColId)];
                const double rHeight = thumbRowHeight();
                const int targetRow = targetIdx / m_columns;
                const double targetY = span.headerY + m_headerHeight + targetRow * rHeight;
                if (targetY < m_scrollY || targetY + rHeight > m_scrollY + m_viewportHeight) {
                    m_anchorCollectionId = primaryDeletedColId;
                    m_anchorMediaIndex = targetIdx;
                    m_anchorPixelOffset = 0.0;
                }
            }
        }

        restoreScrollFromAnchor();
        refreshVisibleSlots();
        emit viewportChanged();
    }
    return affectedCounts;
}

QSet<qint64> UnifiedGalleryModel::removeFolderTree(qint64 collectionId, const QString& folderPath) {
    QSet<qint64> removedIds;
    const QString cleanPath = QDir::cleanPath(folderPath.trimmed());
    const QString prefix = cleanPath.isEmpty()
        ? QString()
        : (cleanPath.endsWith('/') ? cleanPath : (cleanPath + '/'));

    for (int i = m_collections.size() - 1; i >= 0; --i) {
        const auto& col = m_collections[i].col;
        if (col.type != "folder") continue;
        const QString colPath = QDir::cleanPath(col.sourcePath);
        const bool matchId = (collectionId > 0 && col.id == collectionId);
        const bool matchPath = !cleanPath.isEmpty() && !colPath.isEmpty() &&
            (colPath.compare(cleanPath, Qt::CaseInsensitive) == 0 ||
             colPath.startsWith(prefix, Qt::CaseInsensitive));
        if (matchId || matchPath) {
            removedIds.insert(col.id);
            m_mediaCache.remove(col.id);
            m_collections.removeAt(i);
        }
    }

    if (!removedIds.isEmpty()) {
        recomputeSpans();
        ++m_contentGeneration;
        restoreScrollFromAnchor();
        refreshVisibleSlots();
        emit viewportChanged();
    }
    return removedIds;
}

QHash<qint64, int> UnifiedGalleryModel::moveMediaInPlace(const QHash<qint64, MediaRecord>& movedRecordsById) {
    QHash<qint64, int> affectedCounts;
    if (movedRecordsById.isEmpty()) return affectedCounts;

    // Group moved records by destination collection
    QHash<qint64, int> destAddedCount;
    for (auto it = movedRecordsById.constBegin(); it != movedRecordsById.constEnd(); ++it) {
        destAddedCount[it.value().folderCollectionId] += 1;
    }

    // Remove from source folders & invalidate affected cached collections so they reload cleanly on demand
    for (int i = m_collections.size() - 1; i >= 0; --i) {
        auto& span = m_collections[i];
        const qint64 colId = span.col.id;
        if (span.col.type != "folder") {
            m_mediaCache.remove(colId);
            continue;
        }
        if (auto* vec = m_mediaCache.object(colId)) {
            int removedHere = 0;
            for (int m = vec->size() - 1; m >= 0; --m) {
                auto it = movedRecordsById.constFind((*vec)[m].id);
                if (it != movedRecordsById.constEnd() && it.value().folderCollectionId != colId) {
                    vec->removeAt(m);
                    ++removedHere;
                }
            }
            if (removedHere > 0) {
                span.col.itemCount = qMax(0, span.col.itemCount - removedHere);
                affectedCounts.insert(colId, span.col.itemCount);
                if (span.col.itemCount == 0) {
                    m_collections.removeAt(i);
                    m_mediaCache.remove(colId);
                }
            }
        }
    }

    for (auto& span : m_collections) {
        const int added = destAddedCount.value(span.col.id, 0);
        if (added > 0) {
            span.col.itemCount += added;
            affectedCounts.insert(span.col.id, span.col.itemCount);
            m_mediaCache.remove(span.col.id);
        }
    }

    recomputeSpans();
    ++m_contentGeneration;
    restoreScrollFromAnchor();
    refreshVisibleSlots();
    emit viewportChanged();
    return affectedCounts;
}
