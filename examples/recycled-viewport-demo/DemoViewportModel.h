#pragma once

#include <QAbstractListModel>
#include <QCache>
#include <QHash>
#include <QString>
#include <QVariantList>
#include <QVector>

// ============================================================================
// DemoViewportModel
// ============================================================================
// A minimal, heavily-commented teaching prototype of Picasa4-eva's
// "Anchor + Recycled Viewport" architecture (see docs/recycled-viewport.md
// and src/models/UnifiedGalleryModel.{h,cpp}).
//
// THE FOUR PILLARS DEMONSTRATED HERE:
//   1. Lightweight Library Skeleton (m_collections):
//        Stores ONLY collection metadata + item counts (no photo objects).
//        Enough to compute exact scrollbar math and O(log C) jumps across
//        100,000+ photos using ~25 KB of RAM.
//
//   2. On-Demand Collection LRU Cache (m_mediaCache):
//        Only the 1-3 collections currently touching the viewport (plus the
//        last 16 visited) ever load/generate their photo records.
//
//   3. 3-Number Viewport Anchor (collectionId, mediaIndex, pixelOffset):
//        Scroll position is semantically anchored to a specific photo, not
//        just a raw pixel offset from y=0. Inserting 5,000 photos above you
//        or resizing the window keeps that exact photo pinned on screen.
//
//   4. Fixed 32-Slot Recycled Pool (m_slots + modular `logicalRow % 32`):
//        rowCount() is PERMANENTLY 32. beginResetModel() is NEVER called.
//        Scrolling by a few pixels only updates `SlotYRole` on existing slots
//        (the "Hot Path") — delegates are only recycled when a row leaves
//        the screen and another enters.
// ============================================================================
class DemoViewportModel : public QAbstractListModel {
    Q_OBJECT

    // Layout & viewport state bound by QML
    Q_PROPERTY(int columns READ columns NOTIFY gridLayoutChanged)
    Q_PROPERTY(double thumbSize READ thumbSize NOTIFY gridLayoutChanged)
    Q_PROPERTY(double scrollY READ scrollY WRITE setScrollY NOTIFY viewportChanged)
    Q_PROPERTY(double viewportHeight READ viewportHeight WRITE setViewportHeight NOTIFY viewportChanged)
    Q_PROPERTY(double contentHeight READ totalContentHeight NOTIFY viewportChanged)

    // Live telemetry properties shown in the demo HUD so you can watch the
    // algorithm work in real time as you scroll, resize, or mutate data.
    Q_PROPERTY(QString anchorSummary READ anchorSummary NOTIFY viewportChanged)
    Q_PROPERTY(int collectionCount READ collectionCount NOTIFY viewportChanged)
    Q_PROPERTY(int totalPhotoCount READ totalPhotoCount NOTIFY viewportChanged)
    Q_PROPERTY(int cachedCollectionCount READ cachedCollectionCount NOTIFY viewportChanged)
    Q_PROPERTY(int totalDbFetches READ totalDbFetches NOTIFY viewportChanged)
    Q_PROPERTY(int lastFrameHotUpdates READ lastFrameHotUpdates NOTIFY viewportChanged)
    Q_PROPERTY(int lastFrameRecycled READ lastFrameRecycled NOTIFY viewportChanged)

public:
    // Each row in this QAbstractListModel is NOT a logical gallery row —
    // it is one of the 32 reusable physical UI slots!
    enum Roles {
        SlotIndexRole = Qt::UserRole + 1, // 0..31 (fixed identity of this delegate)
        LogicalRowRole,                   // Which logical row (0..N) is currently mapped here
        IsHeaderRole,                     // True = Collection Header, False = Thumbnail Row
        CollectionIdRole,
        TitleRole,
        ItemCountRole,
        ItemsRole,                        // QVariantList of photo maps for this 1 row (only 4-8 items)
        RowHeightRole,
        SlotVisibleRole,                  // Hidden when fewer than 32 rows are on screen
        SlotYRole,                        // Screen-space Y = logicalRowY - scrollY
        WasRecycledRole                   // Telemetry flag: true if slot was recycled on the last frame
    };

    explicit DemoViewportModel(QObject* parent = nullptr);

    // --- QAbstractListModel overrides ---
    // Notice rowCount() ALWAYS returns POOL_SIZE (32). We NEVER call
    // beginResetModel() / endResetModel(), so QML creates 32 delegates once
    // at startup and never destroys or recreates them.
    int rowCount(const QModelIndex& parent = QModelIndex()) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    // --- Layout & Scrolling API (called from QML) ---
    int columns() const { return m_columns; }
    double thumbSize() const { return m_thumbSize; }
    double scrollY() const { return m_scrollY; }
    double viewportHeight() const { return m_viewportHeight; }
    double totalContentHeight() const { return m_totalHeight; }

    Q_INVOKABLE void setGridLayout(int cols, double thumbSize);
    Q_INVOKABLE void setScrollY(double y);
    Q_INVOKABLE void scrollBy(double deltaY);
    Q_INVOKABLE void setViewportHeight(double h);

    // --- Interactive Stress-Test Actions (called from the demo toolbar) ---
    // Simulates a background folder scan adding `count` new photos into
    // Collection #1 (ABOVE your current viewport) and rebuilding layout.
    // Watch the Anchor keep your current photo locked in place!
    Q_INVOKABLE void insertPhotosAbove(int count);

    // Jumps instantaneously to a random collection using O(log C) skeleton math.
    Q_INVOKABLE void jumpToRandomCollection();

    // Empties the 16-collection LRU cache so you can watch only the 1-3
    // currently visible collections reload on demand.
    Q_INVOKABLE void clearLruCache();

    // --- Telemetry getters ---
    QString anchorSummary() const;
    int collectionCount() const { return m_collections.size(); }
    int totalPhotoCount() const { return m_totalPhotoCount; }
    int cachedCollectionCount() const { return m_mediaCache.size(); }
    int totalDbFetches() const { return m_totalDbFetches; }
    int lastFrameHotUpdates() const { return m_lastFrameHotUpdates; }
    int lastFrameRecycled() const { return m_lastFrameRecycled; }

signals:
    void gridLayoutChanged();
    void viewportChanged();

private:
    // ========================================================================
    // Constants matching Picasa4-eva's UnifiedGalleryModel
    // ========================================================================
    // 32 slots covers up to ~4K height (2160 / 96 ≈ 23 rows) + overscan top/bottom.
    static constexpr int POOL_SIZE = 32;
    static constexpr double HEADER_HEIGHT = 64.0;
    static constexpr double ROW_VERTICAL_PADDING = 14.0;
    static constexpr int LRU_MAX_COLLECTIONS = 16;

    // Lightweight synthetic photo record (only created on demand inside m_mediaCache)
    struct DemoPhoto {
        int id = 0;
        int collectionId = 0;
        int indexInCollection = 0;
        QString label;
        QString colorHex; // Deterministic pastel color so you can visually recognize photos
    };

    // PILLAR 1: Lightweight Library Skeleton (one struct per collection).
    // Even for 1,000 collections / 500,000 photos, this vector is tiny (~40 KB).
    struct CollectionSpan {
        int collectionId = 0;
        QString title;
        int itemCount = 0;      // ONLY the count is stored in the skeleton!

        // Derived layout coordinates (recomputed in microseconds by recomputeSpans()):
        int headerRow = 0;      // Global logical row index of this collection's header
        int thumbRowCount = 0;  // ceil(itemCount / m_columns)
        double headerY = 0.0;   // Global Y pixel offset of this collection's header
        double totalHeight = 0; // HEADER_HEIGHT + thumbRowCount * thumbRowHeight()
    };

    // PILLAR 4: One of the 32 permanent, recyclable viewport row slots.
    struct ViewportSlot {
        bool visible = false;
        double y = 0.0;                 // Viewport-relative Y (logicalRowY - m_scrollY)
        double rowHeight = 0.0;
        bool isHeader = false;
        int collectionId = 0;
        QString title;
        int itemCount = 0;
        QVariantList items;             // Only populated for the 4-8 thumbs in THIS row

        // Cache-key that tells refreshVisibleSlots() whether this slot ALREADY
        // holds the exact right content (Hot Path) or needs to be recycled:
        int assignedLogicalRow = -1;
        quint64 assignedGeneration = 0;
        bool wasRecycled = false;       // Visual telemetry only
    };

    double thumbRowHeight() const { return m_thumbSize + ROW_VERTICAL_PADDING; }
    double maxScrollY() const { return qMax(0.0, m_totalHeight - m_viewportHeight); }

    // --- Core algorithm steps (in exact execution order) ---
    void initSyntheticLibrary();
    void recomputeSpans();              // Step A: skeleton counts -> exact Y & row offsets
    void updateAnchorFromScroll();      // Step B: scrollY -> {collectionId, mediaIndex, pixelOffset}
    void restoreScrollFromAnchor();     // Step C: {collectionId, mediaIndex, pixelOffset} -> scrollY
    void refreshVisibleSlots();         // Step D: map visible logical rows -> slots[row % 32]

    // --- O(log C) binary search helpers over m_collections ---
    int collectionIndexAtY(double y) const;
    int collectionIndexForRow(int logicalRow) const;
    int rowAtY(double y) const;
    double yOffsetForRow(int logicalRow) const;

    // --- PILLAR 2: On-demand LRU fetch (simulates SQLite getMediaForCollection) ---
    const QVector<DemoPhoto>& mediaForCollection(int colIdx) const;

    // Library skeleton (PILLAR 1)
    QVector<CollectionSpan> m_collections;
    QHash<int, int> m_collectionIndexMap; // collectionId -> index in m_collections
    int m_totalLogicalRows = 0;
    double m_totalHeight = 0.0;
    int m_totalPhotoCount = 0;

    // On-demand LRU cache of loaded collections (PILLAR 2)
    mutable QCache<int, QVector<DemoPhoto>> m_mediaCache;
    mutable int m_totalDbFetches = 0;

    // Fixed 32-slot pool (PILLAR 4)
    QVector<ViewportSlot> m_slots;
    // Incremented whenever logicalRow -> items mapping changes (e.g., columns changed
    // or items inserted). Forces visible slots to refresh without resetting the model!
    quint64 m_contentGeneration = 1;

    // Current layout & scroll state
    int m_columns = 6;
    double m_thumbSize = 130.0;
    double m_scrollY = 0.0;
    double m_viewportHeight = 600.0;

    // PILLAR 3: The 3-number Viewport Anchor!
    int m_anchorCollectionId = 0;
    int m_anchorMediaIndex = -1;   // -1 means anchored on the collection's header
    double m_anchorPixelOffset = 0.0;

    // Telemetry for the HUD
    int m_lastFrameHotUpdates = 0;
    int m_lastFrameRecycled = 0;
};
