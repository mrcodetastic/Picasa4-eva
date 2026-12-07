# Anchor + Recycled Viewport — Minimal Windows Prototype

A standalone, zero-dependency Qt 6 / QML prototype of Picasa4-eva's **Anchor + Recycled Viewport** architecture (see [`docs/recycled-viewport.md`](../../docs/recycled-viewport.md)).

It simulates a **500-collection, ~100,000-photo** library with **zero SQLite or image files**, and visualizes the internal mechanics live on screen.

## Files

- [`DemoViewportModel.h`](DemoViewportModel.h) / [`DemoViewportModel.cpp`](DemoViewportModel.cpp) — Stripped-down, heavily commented mirror of `UnifiedGalleryModel` showing all 4 pillars:
  1. **Lightweight Skeleton** (`m_collections` — counts only, 0 photos allocated on startup)
  2. **On-Demand LRU Cache** (`m_mediaCache` — max 16 collections in RAM)
  3. **3-Number Viewport Anchor** (`m_anchorCollectionId`, `m_anchorMediaIndex`, `m_anchorPixelOffset`)
  4. **Fixed 32-Slot Recycled Pool** (`m_slots` + modular `logicalRow % 32`, never calls `beginResetModel()`)
- [`Main.qml`](Main.qml) — Plain clipped `Item` + 32-slot `Repeater` (no `ListView`), live telemetry HUD, and color-coded `Slot #0..31` badges.
- [`main.cpp`](main.cpp) — 25-line entry point.

## Building on Windows (Qt 6.5+)

From a PowerShell or Developer Command Prompt where Qt 6 is installed (adjust `-DCMAKE_PREFIX_PATH` to your Qt 6 path):

```powershell
cd examples\recycled-viewport-demo
cmake -B build -DCMAKE_PREFIX_PATH="C:\Qt\6.8.1\msvc2022_64"
cmake --build build --config Release
```

Deploy Qt runtime DLLs (if not already on `PATH`) and run:

```powershell
C:\Qt\6.8.1\msvc2022_64\bin\windeployqt.exe --qmldir . build\Release\RecycledViewportDemo.exe
.\build\Release\RecycledViewportDemo.exe
```

## Things to Try in the App

1. **Slowly scroll with the mouse wheel:** Watch the left gutter badges. Existing rows stay **GREEN (`HOT (y-only)`)** with the exact same `Slot #` while sliding smoothly up the screen. Only the newly entering row at the bottom flashes **ORANGE (`RECYCLED`)** as the top slot wraps around via `logicalRow % 32`.
2. **Scroll halfway down, then click `+5,000 Photos Above (Col #1)`:** This simulates a background folder scan inserting 5,000 photos above your viewport. Your current photo stays completely locked in place while the scrollbar thumb quietly adjusts.
3. **Drag the `Thumb Size` slider or resize the window:** Notice how the **ANCHOR** photo at the top stays pinned in place and only the ~10 visible slots re-slice.
4. **Click `Jump Random Collection` and `Clear LRU Cache`:** Watch `LRU Cache` stay capped at `<= 16 / 16` out of 500 collections, and notice `Total DB fetches` only increments when a new collection enters the viewport.
