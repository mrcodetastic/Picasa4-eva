# Picasa 4 (ever) (`Picasa4-eva`)

> *Because Google killed Picasa3 in 2016 and I'm still not over it.*

An unapologetically fast, local-first, cross-platform photo & video library manager built with **C++20**, **Qt 6 (Qt Quick / QML)**, and **SQLite**, designed to handle your 6 TB hoard of blurry concert photos, screenshots of Wi-Fi passwords, and accidental pocket videos without begging for a monthly cloud subscription.

> **Clean-Room & AI-Built:** Nothing has been reverse-engineered to build this—everything is written from scratch using fresh AI prompts to bring back that classic Picasa spirit.

![Picasa 4 (ever) Screenshot](resources/screenshot.png)

---

## What Can This Thing Actually Do?

### 1. Indexes Everything (Even That Weird Video Codec From 2009)
- **All Photos & Videos:** Indexes JPEG, PNG, WebP, GIF, TIFF, BMP, **`.heic` / `.heif`** (via native Windows WIC & Shell decoding, so no more mysterious white boxes), and **every video format under the sun** (`mp4`, `mov`, `mkv`, `avi`, `webm`, `hvc1`/`hevc`, `mts`, `vob`, and anything else `QMimeDatabase` recognizes as `video/*`).
- **3-Tier Thumbnail Engine + Fast-Scroll Survival:** L1 RAM cache, L2 disk cache, and L3 multi-threaded decoding with cancelable requests and a separate background preload pool, so scrolling at Mach 3 won't turn your gallery into a wall of white squares.
- **In-App Video Playback:** Double-click a video to watch it right inside the app via `QtMultimedia` with centered **Play/Pause** and **Stop** overlays and a scrub bar (plus an "Open External" escape hatch if you're feeling nostalgic for VLC).

### 2. Browsing, Multi-Select & The Flying Selection Tray
- **Smart Virtualized Gallery:** One continuous, hardware-accelerated scroll across all your folders and albums with `Page Up` / `Page Down` smooth-scrolling physics (`OutQuart`) and a chunky, always-visible scrollbar that refuses to shrink into a 2-pixel speck no matter how many photos you own.
- **Date Range Headers & Year Dividers:** Automatically groups folders by year with crisp pill dividers (when you want them) and shows smart date ranges like `12 July - 17 August 2026` or `12 July 2025 - 17 August 2026`.
- **Ctrl / Shift Multi-Select & Ghost Animation:**
  - **Click**, **Ctrl + Click**, or **Shift + Click** to select with unmistakable blue highlights and `✓` badges.
  - Hover any thumbnail and click **`+ Add`** (or right-click -> **Add to Selection**) to launch a ghostly copy of your thumbnail flying into the top **Selection Tray**. If multiple items are selected, clicking `+ Add` on any of them sweeps the whole gang into the tray.
- **Speculative Background Pre-Decoding:** Clicking a thumbnail in the grid, or viewing an image, silently decompresses it (and its `+1 / -1 / +2 / -2` neighbors in your active sort order) in the background so flipping through photos feels instantaneous.

### 3. Non-Destructive Viewer & Touch-Up Studio
- **Left Sidebar Stays Put:** Double-click any item to view it while keeping your folder tree visible.
- **Toggleable `Basic Fixes` Sidebar:** Hidden when you just want to admire your photography; one click reveals **I'm Feeling Lucky**, **Auto Contrast**, **Auto Colour**, **Black & White**, **Fill Light**, **Brightness**, **Contrast**, **Warmth**, **Rotate CW/CCW**, and **Undo/Redo**. Everything runs on fast C++ LUTs and never touches your original files.
- **Fit, 1:1 & Zoom:** Instant **Fit**, **1:1**, zoom slider, mouse-wheel zoom, top mini-filmstrip, and a classic Picasa-blue metadata bar underneath.

### 4. Search, Quick Filters, Sorting & Inspector
- **Search Everything:** Filters **both** collection/album titles and filenames simultaneously.
- **One-Click Filter Pills:** Filter by **🎬 Videos**, **★ Starred**, or **📍 Location** (embedded GPS in photos or QuickTime/MP4 location atoms in videos, complete with a tiny red GPS pin on geotagged thumbnails).
- **View Menu Superpowers:**
  - **Sort Collections** & **Sort Thumbnails** independently by Date, Recent Changes, Size, Name, Reverse Sort, and **Group by Year**.
  - **Interface Font Size** presets (`100%`-`150%`, `Ctrl++` / `Ctrl+-`) for when your monitor has too many pixels and your eyes don't.
- **Right-Hand Inspector (`Properties`, `Location`, `People`):**
  - **Properties:** Full EXIF camera make/model, focal length (+ 35mm eq), aperture, shutter speed, ISO, dimensions, codec, duration, and file size.
  - **Location:** An embedded, interactive **OpenStreetMap** tile viewer centered right on the photo's GPS coordinates (with pan, zoom, and disk-cached tiles).

### 5. Mass Migrations Without Tears (Or Lost Metadata)
- **Zero-Rescan `Relocate...`:** Moving 6 TB from `C:\photos` to `D:\photos2`? Click **Relocate...** in the Folder Manager. Picasa 4 (ever) rewrites all paths in a single SQLite transaction in under a second, preserving every star, rotation, edit, and album link without re-scanning a single byte.
- **Fast Content Fingerprinting + Soft-Delete:** Shuffle files around manually in Explorer and Picasa 4 (ever) computes a 128 KB partial SHA-256 fingerprint (first 64 KB + last 64 KB + size) to automatically re-attach your metadata to the new location.
- **Right-Click Collection Management:** **Rename Folder...** (renames on disk + updates DB atomically) and **Go to Folder on Disk**.

### 6. Email Like It's 2007 (In a Good Way) & Android MTP Import
- **Smart HTML Email Drafts (`✉ Email Selection`):** Generates a clean `.eml` compose draft starting with an editable `"Hello."`, inline thumbnail grid in the email body, and real file attachments, automatically resizing images if the total exceeds **20 MB** so your email server doesn't reject it.
- **Import from Android (`Tools -> Import from Android...`):** Detects connected Android phones in MTP mode, checks that your **Default Import Target** (configured in Folder Manager) is writable, prompts for a new album/folder name, and copies only new photos/videos by skipping fingerprint-matched duplicates.

---

## What It Doesn't Replicate (Yet) / Roadmap
- **Non-destructive image edits** (like *I'm Feeling Lucky*, colour/contrast tweaks, etc. persisted across exports/apps)
- **Rotations** (persisting/applying lossless EXIF/file rotations)
- **`.picasa.ini` files** (reading/writing classic Picasa sidecar metadata files)

These may come in a future version, but most people do filtering in Instagram and other garbage social media apps, so the need to do this within the app itself in 2026 isn't so important.

---

## Building a Windows Release via GitHub Actions
1. Push to `main` (or trigger **Build Windows Release** in the **Actions** tab, or push a tag like `v1.0.0`).
2. Download the `Picasa4-eva-Windows-x64.zip` artifact, extract it, and run `Picasa4-eva.exe`.

## Local Build (Windows / macOS / Linux)
```bash
cmake -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
```
*(Requires Qt 6.5+ with `Quick`, `QuickControls2`, `Sql`, `Concurrent`, `Multimedia`, and `Network`. Installing `ffmpeg`/`ffprobe` is recommended for Linux video thumbnails & metadata.)*
