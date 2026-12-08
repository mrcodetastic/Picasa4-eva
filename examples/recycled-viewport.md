# Anchor-Based Recycled Virtual Viewport

This document explains the **Anchor + Recycled Viewport** architecture used by Picasa4-eva's main gallery view (`UnifiedGalleryModel` + `qml/Main.qml`), inspired by Picasa 3's fast, jitter-free thumbnail browsing.

---

## 1. Why Not a Traditional `ListView`?

In a traditional Qt Quick `ListView` backed by a full-library model:

* Every `MediaRecord` in the entire library is loaded into RAM, grouped into rows, converted to `QVariantMap`s, and URL-encoded up front.
* Whenever a background scan adds or removes photos in *any* collection (even far off-screen), `reloadLibrary()` triggers `beginResetModel()` / `endResetModel()`, tearing down and recreating QML delegates and forcing fragile scroll-restoration workarounds to stop the view from jumping back to `y = 0`.
* Resizing the window or changing column counts forces a full-library layout rebuild across tens of thousands of items.

---

## 2. How the Picasa 3 "Anchor + Recycled Viewport" Model Works

Instead of representing scroll position as *"pixel `482,910` from the top of a giant list"*, the viewport flips the model upside down:

1. **Tiny Anchor State (3 numbers):**
   Your viewport position is simply:
   ```text
   Anchor = { collectionId, mediaIndex, pixelOffset }
   ```
   (e.g. *"collection #42, photo #120, shifted up by 34 px"*).

2. **Lightweight Library Skeleton (Counts Only):**
   In RAM, the model only keeps the list of collections and their `itemCount` (a few hundred structs = ~40 KB total). Because every thumbnail row has a uniform height (`thumbSize + 16`) and every collection header has a fixed height (`76 px`), knowing `itemCount` alone is enough to compute **exact** scrollbar math, row offsets, and jumps to any collection — without loading a single media row from off-screen collections.

3. **On-Demand Collection LRU Cache:**
   Only the **1–3 collections actually touching the screen** (plus a small LRU cache of the last 16 visited collections) ever load their `MediaRecord` rows from SQLite.

4. **Fixed Pool of 32 QML Row Slots (Modular Recycling):**
   At 1080p–4K, at most ~15–24 rows can ever be visible at once. QML creates a fixed pool of **32** row delegates **once** at startup and never destroys them.
   * By mapping each visible logical row to slot `logicalRow % 32`, scrolling down by 10 pixels **only updates `y` on the existing slots** — none of the on-screen `Image.source` bindings re-run until a row leaves the top edge and gets recycled at the bottom.
   * `beginResetModel()` / `endResetModel()` is **never called**, eliminating delegate teardown, flicker, and `ListView` drift workarounds.

### Why This Solves Real-World Pain Points
* **Zero jerkiness during background scans:** If a scan adds 5,000 photos to a folder above or below you, your `Anchor` (`collection #42, photo #120`) doesn't move at all. The on-screen rows stay untouched; only the scrollbar ratio quietly adjusts.
* **Instant window resize & column changes:** Recomputing layout only touches the ~15–20 visible rows around `Anchor` — O(visible rows) instead of O(entire library).
* **Instant startup & tiny RAM footprint:** Opening a 100,000-photo library only queries the ~1–2 collections visible at your saved `lastCollectionId`.

---

## 3. Architecture Overview

```text
SQLite (DatabaseManager)
   │
   ├── getCollections() ──────────────────────► m_collections (CollectionSpan skeleton: headerY, headerRow, itemCount)
   │                                              • O(log C) binary search for any y ↔ collection/row
   │                                              • 0 media_items queries on unfiltered startup/reload
   │
   └── getMediaForCollection(colId) [on demand] ► m_mediaCache (QCache LRU, capacity = 16 collections)
                                                  • Populated only when a collection enters the viewport
                                                  • (When a search/filter is active, m_filteredMedia holds matched rows)
                                                        │
                                                        ▼
                                            refreshVisibleSlots()
                                              • Finds logical rows intersecting [scrollY - overscan, scrollY + viewportHeight + overscan]
                                              • Maps each row to slotIdx = logicalRow % POOL_SIZE (32)
                                              • Already-assigned slot → updates SlotYRole only (hot path)
                                              • Recycled slot → builds QVariantList for that 1 row (4–8 thumbs)
                                                        │
                                                        ▼
                                       QML Item { id: galleryView; clip: true }
                                         └── Repeater { model: appController.galleryModel }  // Always 32 delegates
                                               └── delegate: Item { visible: model.slotVisible; y: model.slotY; ... }
```

---

## 4. Implementation Details in Picasa4-eva

### Core Files
* [`src/models/UnifiedGalleryModel.h`](../src/models/UnifiedGalleryModel.h)
* [`src/models/UnifiedGalleryModel.cpp`](../src/models/UnifiedGalleryModel.cpp)
* [`qml/Main.qml`](../qml/Main.qml) (`Item { id: galleryView }` + `Repeater { id: viewportRowPool }`)

### Key Data Structures (`UnifiedGalleryModel`)

| Member | Purpose |
|---|---|
| `POOL_SIZE = 32` | Fixed number of row slots exposed by `rowCount()`. Covers up to 4K (`2160 / 96 ≈ 23` rows) plus 1 row of overscan above and below. |
| `m_collections` (`QVector<CollectionSpan>`) | Lightweight skeleton of every visible collection: `CollectionRecord`, formatted `dateText`, `headerRow`, `thumbRowCount`, `headerY`, and `totalHeight`. |
| `m_collectionIndexMap` (`QHash<qint64, int>`) | O(1) lookup from `collectionId` to index in `m_collections`. |
| `m_mediaCache` (`QCache<qint64, QVector<MediaRecord>>`) | Mutable LRU cache holding up to **16** recently accessed collections' `MediaRecord`s (used when no search/filter is active). |
| `m_filteredMedia` (`QHash<qint64, QVector<MediaRecord>>`) | Holds filtered `MediaRecord` lists when a search query or toggle filter (starred, videos, geotagged) is active. |
| `m_slots` (`QVector<ViewportSlot>`, size 32) | The 32 recycled row slots. Each tracks `assignedLogicalRow` and `assignedGeneration` so unchanged rows only update `y`. |
| `m_contentGeneration` (`quint64`) | Monotonically incremented whenever the mapping from `logicalRow` to items changes (e.g., `rebuild()`, column count change, delete, move). |
| `m_anchorCollectionId`, `m_anchorMediaIndex`, `m_anchorPixelOffset` | Current viewport anchor used to preserve exact visual position across reloads and resizes. |

### Startup & Background Reloads (`rebuild()`)
* **Unfiltered fast path (`!hasFilter`):** Iterates only `collections` (from `DatabaseManager::getCollections()`), skips empty non-album folders, populates `m_collections`, and runs `recomputeSpans()`. **Zero** `media_items` queries are executed during `rebuild()`.
* **Filtered path (`hasFilter`):** Queries `getMediaForCollection()` for each collection to determine which collections match and caches the filtered results in `m_filteredMedia`.
* **Anchor preservation:**
  * If filters or sort order changed (`queryChanged == true`), `m_scrollY` resets to `0`.
  * Otherwise (e.g., a background scan triggered `reloadLibrary()`), `restoreScrollFromAnchor()` recalculates `m_scrollY` so `(m_anchorCollectionId, m_anchorMediaIndex, m_anchorPixelOffset)` stays at the exact same pixel on screen.

### Modular Slot Recycling (`refreshVisibleSlots()`)
1. Computes the visible Y window `[m_scrollY - thumbRowHeight(), m_scrollY + m_viewportHeight + thumbRowHeight()]`.
2. Binary-searches `m_collections` via `rowAtY()` to get `[firstRow, lastRow]` (capped to `POOL_SIZE`).
3. For each `logicalRow` in `[firstRow, lastRow]`:
   * Computes `slotIdx = logicalRow % POOL_SIZE` and `slotY = rowY - m_scrollY`.
   * **Hot path:** If `slot.visible && slot.assignedLogicalRow == logicalRow && slot.assignedGeneration == m_contentGeneration`, only `slot.y` is updated and `dataChanged(idx, idx, {SlotYRole})` is emitted. Neither `items` nor any `Image.source` changes.
   * **Recycled path:** Populates the slot's header fields or builds the `QVariantList` for that single thumbnail row from `mediaForCollection(colIdx)`, updates `assignedLogicalRow` / `assignedGeneration`, and emits `dataChanged(idx, idx)`.
4. Any slot not used in this frame is hidden (`SlotVisibleRole = false`).

### Window Resizing & Zoom (`setGridLayout()`)
* Recomputes `m_collections` row counts and Y offsets (`recomputeSpans()` — microseconds).
* Calls `restoreScrollFromAnchor()` so the same photo remains anchored at the top of the viewport.
* If **only `thumbSize` changed** (`!colsChanged`), `m_contentGeneration` is *not* bumped — existing rows keep their `items` untouched and only update `RowHeightRole` and `SlotYRole`.
* If **`columns` changed**, `++m_contentGeneration` forces only the ~15–20 visible slots to re-slice their rows for the new column count.

### QML Viewport (`qml/Main.qml`)
* `galleryView` is a plain `Item { clip: true }` (no `ListView` / `Flickable`).
* Scrolling is driven directly into `appController.galleryModel`:
  * Mouse wheel / touchpad (`WheelHandler` + `wheelScrollAnim`) → `scrollBy(step)`
  * Smooth collection jumps (`smoothScrollAnim`) → `setScrollY(desiredModelY)`
  * Middle-mouse autoscroll (`autoscrollAnim`) → `scrollBy(step)`
  * Custom scrollbar drag (`galleryScrollBar`) → `setScrollY(progress * maxModelY)`
* `onViewportChanged` updates `galleryView.scrollProgress`, `currentCollectionThumbRatio`, the active left-pane collection, and restarts `preloadTimer` (which calls `pathsNearY()` to warm `ThumbnailProvider`).

### Lookups & In-Place Mutations
* **O(log C) spatial queries:** `rowAtY()`, `yOffsetForRow()`, `rowHeightForRow()`, `collectionIdAtY()`, `collectionHeightAtY()`, and `nextHeaderRow()` / `prevHeaderRow()` all binary-search `m_collections` directly without touching SQLite.
* **Media lookups (`locateMedia()`):** Checks currently visible slots first, then falls back to `m_db->getMediaById(mediaId)` to jump straight to `folderCollectionId` (avoiding full-library scans), and finally checks virtual albums if needed.
* **Range selection (`itemsInRange()`):** Locates both endpoints and only loads the collections spanning `[colA, colB]`.
* **In-place property updates (`updateMediaProperty()`):** Updates the record in `m_mediaCache` / `m_filteredMedia` and patches any visible slot in `m_slots` with `dataChanged(idx, idx, {ItemsRole})`.
* **In-place delete/move (`removeMediaById()`, `moveMediaInPlace()`):** Updates `m_collections` item counts and cached vectors, bumps `m_contentGeneration`, restores scroll from anchor, and refreshes the visible slots.

---

## 5. Maintenance Notes & Invariants

* **Never call `beginResetModel()` / `endResetModel()`** on `UnifiedGalleryModel`: `rowCount()` is permanently `POOL_SIZE` (32). Bump `m_contentGeneration` and call `refreshVisibleSlots()` instead.
* **`POOL_SIZE` sizing:** Must always exceed `ceil(maxViewportHeight / minRowHeight) + 2` (for 1 row of overscan top + bottom). At `minRowHeight = 96 px` (`80 + 16`), `POOL_SIZE = 32` supports viewports up to ~`2880 px` tall.
* **Invalidating cached rows:** Whenever a collection's membership or sort order changes, remove its key from `m_mediaCache` (or clear `m_mediaCache`) and increment `m_contentGeneration` so visible slots re-read fresh rows.
* **Scroll-anchor stability:** Any operation that changes `m_collections` heights (`rebuild`, `setGridLayout`, `removeMediaById`, `moveMediaInPlace`) should call `recomputeSpans()` → `restoreScrollFromAnchor()` → `refreshVisibleSlots()` → `emit viewportChanged()` in that order.
