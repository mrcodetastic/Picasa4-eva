#include "DemoViewportModel.h"

#include <QColor>
#include <QRandomGenerator>
#include <algorithm>
#include <cmath>

DemoViewportModel::DemoViewportModel(QObject* parent)
    : QAbstractListModel(parent)
    , m_mediaCache(LRU_MAX_COLLECTIONS) // Hold at most 16 collections in RAM at once
{
    // Allocate the 32 permanent row slots ONCE. They live for the entire
    // lifetime of the application and are recycled via `logicalRow % POOL_SIZE`.
    m_slots.resize(POOL_SIZE);

    initSyntheticLibrary();
    recomputeSpans();
    updateAnchorFromScroll();
    refreshVisibleSlots();
}

// ============================================================================
// PILLAR 1: Build the Lightweight Skeleton (500 collections, ~100,000 photos)
// ============================================================================
// Notice that ZERO DemoPhoto structs are created here! We only record each
// collection's ID, title, and `itemCount`. Because every header has a fixed
// height (HEADER_HEIGHT) and every thumbnail row has a fixed height
// (thumbRowHeight()), counts alone are sufficient to compute exact pixel
// positions for all 100,000 photos.
void DemoViewportModel::initSyntheticLibrary() {
    constexpr int NUM_COLLECTIONS = 500;
    m_collections.reserve(NUM_COLLECTIONS);
    m_collectionIndexMap.reserve(NUM_COLLECTIONS);
    m_totalPhotoCount = 0;

    for (int i = 0; i < NUM_COLLECTIONS; ++i) {
        CollectionSpan span;
        span.collectionId = i + 1;
        span.title = QStringLiteral("Collection #%1 (Trip / Event %2)")
                         .arg(span.collectionId)
                         .arg(2026 - (i / 25));
        // Deterministic pseudo-random count between 50 and 349 photos per collection
        // (500 collections * ~200 avg ≈ 100,000 total photos).
        span.itemCount = 50 + ((i * 73 + 19) % 300);
        m_totalPhotoCount += span.itemCount;

        m_collectionIndexMap.insert(span.collectionId, i);
        m_collections.push_back(std::move(span));
    }
}

// ============================================================================
// QAbstractListModel Interface
// ============================================================================
int DemoViewportModel::rowCount(const QModelIndex& parent) const {
    if (parent.isValid()) return 0;
    // ALWAYS 32! QML's Repeater creates 32 delegates once and never tears them down.
    return POOL_SIZE;
}

QHash<int, QByteArray> DemoViewportModel::roleNames() const {
    return {
        { SlotIndexRole,    "slotIndex" },
        { LogicalRowRole,   "logicalRow" },
        { IsHeaderRole,     "isHeader" },
        { CollectionIdRole, "collectionId" },
        { TitleRole,        "title" },
        { ItemCountRole,    "itemCount" },
        { ItemsRole,        "items" },
        { RowHeightRole,    "rowHeight" },
        { SlotVisibleRole,  "slotVisible" },
        { SlotYRole,        "slotY" },
        { WasRecycledRole,  "wasRecycled" }
    };
}

QVariant DemoViewportModel::data(const QModelIndex& index, int role) const {
    if (!index.isValid() || index.row() < 0 || index.row() >= POOL_SIZE) {
        return {};
    }
    const ViewportSlot& slot = m_slots[index.row()];
    switch (role) {
    case SlotIndexRole:    return index.row();
    case LogicalRowRole:   return slot.assignedLogicalRow;
    case IsHeaderRole:     return slot.isHeader;
    case CollectionIdRole: return slot.collectionId;
    case TitleRole:        return slot.title;
    case ItemCountRole:    return slot.itemCount;
    case ItemsRole:        return slot.items;
    case RowHeightRole:    return slot.rowHeight;
    case SlotVisibleRole:  return slot.visible;
    case SlotYRole:        return slot.y;
    case WasRecycledRole:  return slot.wasRecycled;
    default:               return {};
    }
}

// ============================================================================
// Step A: Recompute Skeleton Layout Math — O(C), takes a few microseconds
// ============================================================================
// Walks ONLY the 500 CollectionSpan structs (never touches individual photos)
// to compute each collection's starting logical row and pixel Y offset.
void DemoViewportModel::recomputeSpans() {
    int runningRow = 0;
    double runningY = 0.0;
    const double rowH = thumbRowHeight();

    for (CollectionSpan& span : m_collections) {
        span.headerRow = runningRow;
        span.headerY = runningY;
        span.thumbRowCount = (span.itemCount > 0)
            ? ((span.itemCount + m_columns - 1) / m_columns) // integer ceil(itemCount / m_columns)
            : 0;
        span.totalHeight = HEADER_HEIGHT + span.thumbRowCount * rowH;

        runningRow += 1 + span.thumbRowCount; // 1 header row + N thumbnail rows
        runningY += span.totalHeight;
    }

    m_totalLogicalRows = runningRow;
    m_totalHeight = runningY;
}

// ============================================================================
// O(log C) Binary Search Helpers over m_collections
// ============================================================================
// Because m_collections is sorted by headerY and headerRow, std::upper_bound
// locates the collection containing any pixel Y or logicalRow in ~9 comparisons
// (log2(500) ≈ 9), without ever loading media from SQLite.
int DemoViewportModel::collectionIndexAtY(double y) const {
    if (m_collections.isEmpty()) return -1;
    if (y <= 0.0) return 0;

    auto it = std::upper_bound(
        m_collections.cbegin(), m_collections.cend(), y,
        [](double targetY, const CollectionSpan& span) {
            return targetY < span.headerY;
        });
    if (it == m_collections.cbegin()) return 0;
    return static_cast<int>(std::distance(m_collections.cbegin(), std::prev(it)));
}

int DemoViewportModel::collectionIndexForRow(int logicalRow) const {
    if (m_collections.isEmpty() || logicalRow < 0) return -1;

    auto it = std::upper_bound(
        m_collections.cbegin(), m_collections.cend(), logicalRow,
        [](int targetRow, const CollectionSpan& span) {
            return targetRow < span.headerRow;
        });
    if (it == m_collections.cbegin()) return 0;
    return static_cast<int>(std::distance(m_collections.cbegin(), std::prev(it)));
}

int DemoViewportModel::rowAtY(double y) const {
    if (m_collections.isEmpty()) return 0;
    const double clampedY = qBound(0.0, y, qMax(0.0, m_totalHeight - 1.0));
    const int colIdx = collectionIndexAtY(clampedY);
    if (colIdx < 0) return 0;

    const CollectionSpan& span = m_collections[colIdx];
    const double localY = clampedY - span.headerY;
    if (localY < HEADER_HEIGHT || span.thumbRowCount == 0) {
        return span.headerRow; // Still inside the collection header
    }

    const int thumbRow = static_cast<int>((localY - HEADER_HEIGHT) / thumbRowHeight());
    return span.headerRow + 1 + qBound(0, thumbRow, span.thumbRowCount - 1);
}

double DemoViewportModel::yOffsetForRow(int logicalRow) const {
    if (m_collections.isEmpty() || logicalRow <= 0) return 0.0;
    const int colIdx = collectionIndexForRow(logicalRow);
    if (colIdx < 0) return 0.0;

    const CollectionSpan& span = m_collections[colIdx];
    const int offsetInCol = logicalRow - span.headerRow;
    if (offsetInCol <= 0) {
        return span.headerY;
    }
    return span.headerY + HEADER_HEIGHT + (offsetInCol - 1) * thumbRowHeight();
}

// ============================================================================
// PILLAR 2: On-Demand LRU Cache (Simulates SQLite getMediaForCollection())
// ============================================================================
// In Picasa4-eva, this calls m_db->getMediaForCollection(colId) ONLY when a
// collection enters the viewport and isn't already in the 16-entry LRU cache.
// Here we synthesize the collection's DemoPhoto list on demand and increment
// m_totalDbFetches so you can see in the HUD how rarely fetches happen!
const QVector<DemoViewportModel::DemoPhoto>& DemoViewportModel::mediaForCollection(int colIdx) const {
    static const QVector<DemoPhoto> empty;
    if (colIdx < 0 || colIdx >= m_collections.size()) return empty;

    const CollectionSpan& span = m_collections[colIdx];
    if (const auto* cached = m_mediaCache.object(span.collectionId)) {
        // Cache HIT — zero DB/synthesis work!
        return *cached;
    }

    // Cache MISS — "fetch from DB" for JUST this 1 collection and insert into LRU
    ++m_totalDbFetches;
    auto* list = new QVector<DemoPhoto>();
    list->reserve(span.itemCount);

    // Give each collection its own hue family so visual transitions are obvious
    const int baseHue = (span.collectionId * 47) % 360;
    for (int i = 0; i < span.itemCount; ++i) {
        DemoPhoto p;
        p.id = span.collectionId * 100000 + i;
        p.collectionId = span.collectionId;
        p.indexInCollection = i;
        p.label = QStringLiteral("C%1 • #%2").arg(span.collectionId).arg(i + 1);
        const int hue = (baseHue + (i % 7) * 6) % 360;
        const int light = 215 - (i % 4) * 14;
        p.colorHex = QColor::fromHsl(hue, 110, light).name();
        list->push_back(std::move(p));
    }

    m_mediaCache.insert(span.collectionId, list); // QCache takes ownership & evicts oldest if > 16
    return *m_mediaCache.object(span.collectionId);
}

// ============================================================================
// PILLAR 3: Anchor Capture & Restoration
// ============================================================================
// Converts the current pixel `m_scrollY` into 3 layout-independent numbers:
//   { m_anchorCollectionId, m_anchorMediaIndex, m_anchorPixelOffset }
//
// Example:
//   "We are looking at Collection #42, Photo #120, shifted up by 34 px."
void DemoViewportModel::updateAnchorFromScroll() {
    if (m_collections.isEmpty()) {
        m_anchorCollectionId = 0;
        m_anchorMediaIndex = -1;
        m_anchorPixelOffset = 0.0;
        return;
    }

    const int colIdx = collectionIndexAtY(m_scrollY);
    if (colIdx < 0) return;

    const CollectionSpan& span = m_collections[colIdx];
    m_anchorCollectionId = span.collectionId;

    const double localY = m_scrollY - span.headerY;
    if (localY < HEADER_HEIGHT || span.thumbRowCount == 0) {
        // Top of viewport is inside the collection's header
        m_anchorMediaIndex = -1;
        m_anchorPixelOffset = qMax(0.0, localY);
    } else {
        // Top of viewport is inside a thumbnail row: anchor on the FIRST photo of that row
        const double rowH = thumbRowHeight();
        const double intoThumbs = localY - HEADER_HEIGHT;
        const int thumbRow = qBound(0, static_cast<int>(intoThumbs / rowH), span.thumbRowCount - 1);
        m_anchorMediaIndex = qMin(thumbRow * m_columns, qMax(0, span.itemCount - 1));
        m_anchorPixelOffset = intoThumbs - thumbRow * rowH;
    }
}

// Reconstructs the new `m_scrollY` from the 3-number Anchor AFTER the skeleton
// heights changed (because of a window resize, thumb zoom, or background scan
// inserting/deleting photos above us!).
void DemoViewportModel::restoreScrollFromAnchor() {
    if (m_anchorCollectionId <= 0 || m_collections.isEmpty()) {
        m_scrollY = qBound(0.0, m_scrollY, maxScrollY());
        return;
    }

    auto it = m_collectionIndexMap.constFind(m_anchorCollectionId);
    if (it == m_collectionIndexMap.cend()) {
        m_scrollY = qBound(0.0, m_scrollY, maxScrollY());
        return;
    }

    const CollectionSpan& span = m_collections[it.value()];
    double targetY = span.headerY;

    if (m_anchorMediaIndex < 0 || span.itemCount == 0) {
        // Restoring onto the collection header
        targetY += qBound(0.0, m_anchorPixelOffset, HEADER_HEIGHT);
    } else {
        // Restoring onto whichever row now contains `m_anchorMediaIndex`
        // (even if m_columns changed during a window resize!)
        const int clampedIdx = qBound(0, m_anchorMediaIndex, span.itemCount - 1);
        const int thumbRow = clampedIdx / m_columns;
        const double rowH = thumbRowHeight();
        targetY += HEADER_HEIGHT + thumbRow * rowH + qBound(0.0, m_anchorPixelOffset, rowH);
    }

    m_scrollY = qBound(0.0, targetY, maxScrollY());
}

// ============================================================================
// PILLAR 4: Modular 32-Slot Recycling (The Heart of the Viewport!)
// ============================================================================
// Maps every logical row intersecting the visible viewport (+ 1 row of overscan
// above and below) to a permanent physical slot via `slotIdx = logicalRow % 32`.
//
// WHY MODULO (`logicalRow % 32`) IS MAGIC:
//   Suppose rows 100..110 are currently on screen:
//     Row 100 -> Slot 4   (100 % 32 == 4)
//     Row 101 -> Slot 5   (101 % 32 == 5)
//     ...
//     Row 110 -> Slot 14  (110 % 32 == 14)
//
//   Now scroll down so rows 101..111 are on screen:
//     Rows 101..110 STILL map to Slots 5..14! -> HOT PATH: only `SlotYRole` changes!
//     Row 111 maps to Slot 15 (111 % 32 == 15) -> RECYCLED PATH: only 1 slot rebuilds!
//     Slot 4 (old Row 100) is no longer in the active set -> hidden!
//
//   Zero delegates are created, zero delegates are destroyed, and on-screen
//   thumbnails never re-bind or flicker.
void DemoViewportModel::refreshVisibleSlots() {
    m_lastFrameHotUpdates = 0;
    m_lastFrameRecycled = 0;

    if (m_totalLogicalRows <= 0 || m_collections.isEmpty()) {
        for (int s = 0; s < POOL_SIZE; ++s) {
            if (m_slots[s].visible) {
                m_slots[s].visible = false;
                m_slots[s].assignedLogicalRow = -1;
                const QModelIndex idx = index(s);
                emit dataChanged(idx, idx, { SlotVisibleRole });
            }
        }
        return;
    }

    // 1. Compute visible Y range + 1 row of overscan above & below for smooth scrolling
    const double overscan = thumbRowHeight();
    const double minY = qMax(0.0, m_scrollY - overscan);
    const double maxY = qMin(qMax(0.0, m_totalHeight - 1.0), m_scrollY + m_viewportHeight + overscan);

    // 2. Binary-search the first and last logical rows intersecting [minY, maxY]
    const int firstRow = rowAtY(minY);
    int lastRow = rowAtY(maxY);
    if (lastRow - firstRow + 1 > POOL_SIZE) {
        lastRow = firstRow + POOL_SIZE - 1; // Safety cap to never collide modulo slots
    }

    bool slotUsed[POOL_SIZE] = {};
    const double rowH = thumbRowHeight();

    // 3. Assign each visible logical row to its modulo slot
    for (int logicalRow = firstRow; logicalRow <= lastRow; ++logicalRow) {
        const int slotIdx = logicalRow % POOL_SIZE;
        slotUsed[slotIdx] = true;

        ViewportSlot& slot = m_slots[slotIdx];
        const double screenY = yOffsetForRow(logicalRow) - m_scrollY;

        // --- HOT PATH ---
        // This slot ALREADY holds `logicalRow` from the same `m_contentGeneration`.
        // We ONLY update its `y` coordinate — QML doesn't touch `items` or images!
        if (slot.visible
            && slot.assignedLogicalRow == logicalRow
            && slot.assignedGeneration == m_contentGeneration) {
            const bool yChanged = (std::abs(slot.y - screenY) > 0.01);
            const double targetH = slot.isHeader ? HEADER_HEIGHT : rowH;
            const bool hChanged = (std::abs(slot.rowHeight - targetH) > 0.01);
            const bool clearedRecycleFlag = slot.wasRecycled;

            slot.y = screenY;
            slot.rowHeight = targetH;
            slot.wasRecycled = false;
            ++m_lastFrameHotUpdates;

            QVector<int> roles;
            if (yChanged) roles.push_back(SlotYRole);
            if (hChanged) roles.push_back(RowHeightRole);
            if (clearedRecycleFlag) roles.push_back(WasRecycledRole);
            if (!roles.isEmpty()) {
                const QModelIndex idx = index(slotIdx);
                emit dataChanged(idx, idx, roles);
            }
            continue;
        }

        // --- RECYCLED PATH ---
        // Either this slot was hidden, previously held a different logical row,
        // or m_contentGeneration bumped (e.g. column count changed).
        const int colIdx = collectionIndexForRow(logicalRow);
        if (colIdx < 0) continue;

        const CollectionSpan& span = m_collections[colIdx];
        const int offsetInCol = logicalRow - span.headerRow;

        slot.visible = true;
        slot.y = screenY;
        slot.collectionId = span.collectionId;
        slot.title = span.title;
        slot.itemCount = span.itemCount;
        slot.assignedLogicalRow = logicalRow;
        slot.assignedGeneration = m_contentGeneration;
        slot.wasRecycled = true;
        ++m_lastFrameRecycled;

        if (offsetInCol == 0) {
            // Header row
            slot.isHeader = true;
            slot.rowHeight = HEADER_HEIGHT;
            slot.items.clear();
        } else {
            // Thumbnail row: fetch ONLY this collection (via LRU cache) and
            // slice out ONLY the `m_columns` photos belonging to this single row.
            slot.isHeader = false;
            slot.rowHeight = rowH;

            const QVector<DemoPhoto>& media = mediaForCollection(colIdx);
            const int startIdx = (offsetInCol - 1) * m_columns;
            const int endIdx = qMin(startIdx + m_columns, media.size());

            QVariantList rowItems;
            rowItems.reserve(qMax(0, endIdx - startIdx));
            for (int m = startIdx; m < endIdx; ++m) {
                QVariantMap item;
                item["id"] = media[m].id;
                item["label"] = media[m].label;
                item["colorHex"] = media[m].colorHex;
                rowItems.push_back(std::move(item));
            }
            slot.items = std::move(rowItems);
        }

        const QModelIndex idx = index(slotIdx);
        emit dataChanged(idx, idx); // Notify QML that this recycled slot has new content
    }

    // 4. Hide any slots in the 32-slot pool that are not needed this frame
    for (int s = 0; s < POOL_SIZE; ++s) {
        if (!slotUsed[s] && m_slots[s].visible) {
            m_slots[s].visible = false;
            m_slots[s].assignedLogicalRow = -1;
            m_slots[s].wasRecycled = false;
            const QModelIndex idx = index(s);
            emit dataChanged(idx, idx, { SlotVisibleRole, LogicalRowRole, WasRecycledRole });
        }
    }
}

// ============================================================================
// Public Layout & Scroll Setters
// ============================================================================
void DemoViewportModel::setGridLayout(int cols, double thumbSize) {
    const int clampedCols = qBound(2, cols, 14);
    const double clampedSize = qBound(80.0, thumbSize, 260.0);
    const bool colsChanged = (clampedCols != m_columns);
    const bool sizeChanged = (std::abs(clampedSize - m_thumbSize) > 0.5);
    if (!colsChanged && !sizeChanged) return;

    m_columns = clampedCols;
    m_thumbSize = clampedSize;

    // Notice the invariant order from docs/recycled-viewport.md:
    //   recomputeSpans() -> restoreScrollFromAnchor() -> refreshVisibleSlots()
    recomputeSpans();
    restoreScrollFromAnchor();

    // Optimization: If ONLY thumbSize changed (same columns), existing slots
    // still contain the exact same photos — we do NOT bump m_contentGeneration!
    // Only when `columns` changes do rows need to be re-sliced.
    if (colsChanged) {
        ++m_contentGeneration;
    }

    refreshVisibleSlots();
    emit gridLayoutChanged();
    emit viewportChanged();
}

void DemoViewportModel::setScrollY(double y) {
    const double clamped = qBound(0.0, y, maxScrollY());
    if (std::abs(clamped - m_scrollY) < 0.01) return;

    m_scrollY = clamped;
    updateAnchorFromScroll();
    refreshVisibleSlots();
    emit viewportChanged();
}

void DemoViewportModel::scrollBy(double deltaY) {
    setScrollY(m_scrollY + deltaY);
}

void DemoViewportModel::setViewportHeight(double h) {
    const double clamped = qMax(100.0, h);
    if (std::abs(clamped - m_viewportHeight) < 0.5) return;

    m_viewportHeight = clamped;
    m_scrollY = qBound(0.0, m_scrollY, maxScrollY());
    refreshVisibleSlots();
    emit viewportChanged();
}

// ============================================================================
// Interactive Stress-Test Actions
// ============================================================================
void DemoViewportModel::insertPhotosAbove(int count) {
    if (m_collections.isEmpty() || count <= 0) return;

    // Mutate Collection #1 (at the very top of the library, ABOVE the user's
    // current viewport if they have scrolled down).
    CollectionSpan& first = m_collections[0];
    first.itemCount += count;
    m_totalPhotoCount += count;

    // Invalidate Collection #1's cached photos so it regenerates if visited
    m_mediaCache.remove(first.collectionId);

    // Bump generation so slot assignments re-verify against the shifted logical rows,
    // then run the exact invariant pipeline:
    //   recomputeSpans() -> restoreScrollFromAnchor() -> refreshVisibleSlots()
    // Result: m_scrollY shifts down by the exact height of the 5,000 new photos,
    // so the user's currently visible photo DOES NOT MOVE A SINGLE PIXEL!
    ++m_contentGeneration;
    recomputeSpans();
    restoreScrollFromAnchor();
    refreshVisibleSlots();
    emit viewportChanged();
}

void DemoViewportModel::jumpToRandomCollection() {
    if (m_collections.isEmpty()) return;
    const int randomIdx = QRandomGenerator::global()->bounded(m_collections.size());
    setScrollY(m_collections[randomIdx].headerY);
}

void DemoViewportModel::clearLruCache() {
    m_mediaCache.clear();
    ++m_contentGeneration;
    refreshVisibleSlots();
    emit viewportChanged();
}

QString DemoViewportModel::anchorSummary() const {
    if (m_anchorCollectionId <= 0) return QStringLiteral("None");
    const QString itemPart = (m_anchorMediaIndex < 0)
        ? QStringLiteral("Header")
        : QStringLiteral("Photo #%1").arg(m_anchorMediaIndex + 1);
    return QStringLiteral("Collection #%1  |  %2  |  Offset +%3 px")
        .arg(m_anchorCollectionId)
        .arg(itemPart)
        .arg(qRound(m_anchorPixelOffset));
}
