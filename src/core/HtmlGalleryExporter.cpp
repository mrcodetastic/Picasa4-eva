#include "HtmlGalleryExporter.h"

#include <QtConcurrent>
#include <QBuffer>
#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QImageReader>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QTransform>

#include "cache/MediaImageProvider.h"
#ifdef Q_OS_WIN
#include "cache/WinImageDecoder.h"
#endif

namespace {

QString escapeHtml(const QString& s) {
    QString out;
    out.reserve(s.size() + 16);
    for (QChar ch : s) {
        switch (ch.unicode()) {
            case '&':  out += "&amp;"; break;
            case '<':  out += "&lt;"; break;
            case '>':  out += "&gt;"; break;
            case '"':  out += "&quot;"; break;
            case '\'': out += "&#39;"; break;
            default:   out += ch; break;
        }
    }
    return out;
}

QImage loadPhotoImage(const MediaRecord& rec, MediaImageProvider* mediaProvider) {
    if (mediaProvider) {
        const MediaEditParams params = MediaEditParams::fromJson(rec.editStackJson, rec.rotation);
        QImage rendered = mediaProvider->renderImage(rec.fullPath, params);
        if (!rendered.isNull()) {
            return rendered;
        }
    }

    QImageReader reader(rec.fullPath);
    reader.setAutoTransform(true);
    QImage img = reader.read();

#ifdef Q_OS_WIN
    if (img.isNull()) {
        img = WinImageDecoder::loadWicImage(rec.fullPath);
    }
#endif

    if (img.isNull()) return {};

    const int normRot = ((rec.rotation % 360) + 360) % 360;
    if (normRot != 0) {
        QTransform tf;
        tf.rotate(normRot);
        img = img.transformed(tf, Qt::SmoothTransformation);
    }
    return img;
}

QString encodeJpegBase64(const QImage& img, int quality) {
    QByteArray bytes;
    QBuffer buf(&bytes);
    buf.open(QIODevice::WriteOnly);
    QImage rgb = img;
    if (rgb.hasAlphaChannel()) {
        // Composite onto white so transparent PNGs don't turn black in JPEG
        QImage flat(rgb.size(), QImage::Format_RGB32);
        flat.fill(Qt::white);
        for (int y = 0; y < rgb.height(); ++y) {
            const QRgb* src = reinterpret_cast<const QRgb*>(rgb.constScanLine(y));
            QRgb* dst = reinterpret_cast<QRgb*>(flat.scanLine(y));
            for (int x = 0; x < rgb.width(); ++x) {
                const int a = qAlpha(src[x]);
                const int inv = 255 - a;
                dst[x] = qRgb((qRed(src[x]) * a + 255 * inv) / 255,
                              (qGreen(src[x]) * a + 255 * inv) / 255,
                              (qBlue(src[x]) * a + 255 * inv) / 255);
            }
        }
        rgb = flat;
    }
    if (!rgb.save(&buf, "JPEG", quality)) {
        return {};
    }
    return QString::fromLatin1("data:image/jpeg;base64,") + QString::fromLatin1(bytes.toBase64());
}

QString buildDateRangeText(qint64 minTs, qint64 maxTs) {
    if (minTs <= 0 && maxTs <= 0) return {};
    if (minTs <= 0) minTs = maxTs;
    if (maxTs <= 0) maxTs = minTs;
    const QDate d1 = QDateTime::fromSecsSinceEpoch(minTs).date();
    const QDate d2 = QDateTime::fromSecsSinceEpoch(maxTs).date();
    if (d1 == d2) return d1.toString("d MMMM yyyy");
    if (d1.year() == d2.year() && d1.month() == d2.month())
        return QString("%1 – %2").arg(d1.toString("d"), d2.toString("d MMMM yyyy"));
    if (d1.year() == d2.year())
        return QString("%1 – %2").arg(d1.toString("d MMM"), d2.toString("d MMM yyyy"));
    return QString("%1 – %2").arg(d1.toString("d MMM yyyy"), d2.toString("d MMM yyyy"));
}

QString buildHtmlDocument(const QString& galleryTitle,
                          const QString& dateRange,
                          const QString& photosJsonSafe) {
    const QString safeTitle = escapeHtml(galleryTitle.isEmpty() ? QStringLiteral("Photo Gallery") : galleryTitle);
    const QString safeDate = escapeHtml(dateRange);

    QString html = QString::fromUtf8(R"HTML(<!DOCTYPE html>
<html lang="en" data-theme="dark">
<head>
<meta charset="UTF-8">
<meta name="viewport" content="width=device-width, initial-scale=1.0, maximum-scale=5.0, viewport-fit=cover">
<title>{{TITLE}} — Photo Gallery</title>
<style>
  :root {
    --bg: #0b0f17;
    --bg-elev: rgba(17, 24, 39, 0.82);
    --card: #111827;
    --border: rgba(255, 255, 255, 0.10);
    --text: #f8fafc;
    --muted: #94a3b8;
    --accent: #3b82f6;
    --accent-soft: rgba(59, 130, 246, 0.18);
    --btn-bg: rgba(255, 255, 255, 0.07);
    --btn-hover: rgba(255, 255, 255, 0.14);
    --shadow: 0 10px 30px rgba(0, 0, 0, 0.45);
    --tile-min: 230px;
  }
  [data-theme="light"] {
    --bg: #f1f5f9;
    --bg-elev: rgba(255, 255, 255, 0.86);
    --card: #ffffff;
    --border: rgba(15, 23, 42, 0.10);
    --text: #0f172a;
    --muted: #64748b;
    --accent: #2563eb;
    --accent-soft: rgba(37, 99, 235, 0.12);
    --btn-bg: rgba(15, 23, 42, 0.06);
    --btn-hover: rgba(15, 23, 42, 0.12);
    --shadow: 0 8px 24px rgba(15, 23, 42, 0.10);
  }
  * { box-sizing: border-box; -webkit-tap-highlight-color: transparent; }
  html, body {
    margin: 0; padding: 0;
    background: var(--bg);
    color: var(--text);
    font-family: -apple-system, BlinkMacSystemFont, "Segoe UI", Roboto, Inter, Helvetica, Arial, sans-serif;
    min-height: 100vh;
    transition: background 0.25s ease, color 0.25s ease;
  }

  /* Sticky Frosted Header */
  header.topbar {
    position: sticky;
    top: 0;
    z-index: 40;
    backdrop-filter: blur(18px);
    -webkit-backdrop-filter: blur(18px);
    background: var(--bg-elev);
    border-bottom: 1px solid var(--border);
    padding: 14px clamp(14px, 3vw, 32px);
  }
  .topbar-inner {
    max-width: 1680px;
    margin: 0 auto;
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    justify-content: space-between;
    gap: 12px 18px;
  }
  .brand {
    min-width: 0;
    flex: 1 1 240px;
  }
  .brand h1 {
    margin: 0;
    font-size: clamp(1.15rem, 2.2vw, 1.65rem);
    font-weight: 700;
    letter-spacing: -0.02em;
    line-height: 1.2;
    white-space: nowrap;
    overflow: hidden;
    text-overflow: ellipsis;
  }
  .brand .meta {
    margin-top: 3px;
    font-size: 0.84rem;
    color: var(--muted);
    display: flex;
    flex-wrap: wrap;
    gap: 8px;
    align-items: center;
  }
  .controls {
    display: flex;
    flex-wrap: wrap;
    align-items: center;
    gap: 8px;
  }
  .search-wrap {
    position: relative;
    display: flex;
    align-items: center;
  }
  .search-wrap input {
    width: clamp(145px, 20vw, 230px);
    padding: 8px 12px 8px 32px;
    border-radius: 999px;
    border: 1px solid var(--border);
    background: var(--btn-bg);
    color: var(--text);
    font-size: 0.86rem;
    outline: none;
    transition: border-color 0.2s, background 0.2s;
  }
  .search-wrap input:focus {
    border-color: var(--accent);
    background: var(--card);
  }
  .search-wrap .ico {
    position: absolute;
    left: 11px;
    font-size: 0.85rem;
    opacity: 0.65;
    pointer-events: none;
  }
  .btn {
    appearance: none;
    border: 1px solid var(--border);
    background: var(--btn-bg);
    color: var(--text);
    border-radius: 999px;
    padding: 8px 13px;
    font-size: 0.84rem;
    font-weight: 600;
    cursor: pointer;
    display: inline-flex;
    align-items: center;
    gap: 6px;
    transition: background 0.18s, transform 0.12s, border-color 0.18s;
    user-select: none;
  }
  .btn:hover { background: var(--btn-hover); }
  .btn:active { transform: scale(0.97); }
  .btn.primary {
    background: var(--accent);
    border-color: transparent;
    color: #ffffff;
  }
  .btn.primary:hover { filter: brightness(1.08); }
  .btn.icon-only { padding: 8px 10px; }

  /* Responsive Gallery Grid */
  main {
    max-width: 1680px;
    margin: 0 auto;
    padding: clamp(12px, 2.2vw, 26px) clamp(12px, 2.6vw, 32px) 48px;
  }
  .grid {
    display: grid;
    grid-template-columns: repeat(auto-fill, minmax(var(--tile-min), 1fr));
    gap: clamp(8px, 1.3vw, 16px);
  }
  .grid.density-compact { --tile-min: 165px; }
  .grid.density-cozy    { --tile-min: 240px; }
  .grid.density-large   { --tile-min: 340px; }
  @media (max-width: 640px) {
    .grid { grid-template-columns: repeat(2, minmax(0, 1fr)) !important; gap: 8px; }
    .grid.density-large { grid-template-columns: 1fr !important; }
    .search-wrap input { width: 150px; }
  }

  .card {
    position: relative;
    aspect-ratio: 4 / 3;
    border-radius: 12px;
    overflow: hidden;
    background: var(--card);
    border: 1px solid var(--border);
    cursor: pointer;
    box-shadow: var(--shadow);
    transition: transform 0.25s cubic-bezier(0.22, 1, 0.36, 1), border-color 0.2s;
  }
  .card:hover {
    transform: translateY(-3px);
    border-color: var(--accent);
  }
  .card img {
    width: 100%;
    height: 100%;
    object-fit: cover;
    display: block;
    transition: transform 0.45s cubic-bezier(0.22, 1, 0.36, 1);
  }
  .card:hover img { transform: scale(1.05); }
  .card .overlay {
    position: absolute;
    inset: auto 0 0 0;
    padding: 26px 12px 10px;
    background: linear-gradient(to top, rgba(0,0,0,0.78), rgba(0,0,0,0.0));
    color: #fff;
    opacity: 0;
    transition: opacity 0.22s ease;
    pointer-events: none;
  }
  .card:hover .overlay,
  .card:focus-visible .overlay { opacity: 1; }
  @media (hover: none) {
    .card .overlay { opacity: 0.9; padding: 18px 8px 6px; }
  }
  .card .name {
    font-size: 0.82rem;
    font-weight: 600;
    white-space: nowrap;
    overflow: hidden;
    text-overflow: ellipsis;
  }
  .card .sub {
    font-size: 0.72rem;
    color: rgba(255,255,255,0.78);
    margin-top: 2px;
  }
  .empty-state {
    text-align: center;
    padding: 64px 16px;
    color: var(--muted);
    font-size: 1rem;
    display: none;
  }

  /* Fullscreen Interactive Lightbox */
  .lightbox {
    position: fixed;
    inset: 0;
    z-index: 100;
    background: rgba(5, 8, 15, 0.96);
    color: #f8fafc;
    display: none;
    flex-direction: column;
    user-select: none;
    touch-action: none;
  }
  .lightbox.open { display: flex; animation: fadeIn 0.18s ease; }
  @keyframes fadeIn { from { opacity: 0; } to { opacity: 1; } }

  .lb-progress {
    height: 3px;
    width: 100%;
    background: rgba(255,255,255,0.08);
    overflow: hidden;
  }
  .lb-progress-bar {
    height: 100%;
    width: 0%;
    background: #3b82f6;
  }

  .lb-top {
    display: flex;
    align-items: center;
    justify-content: space-between;
    gap: 10px;
    padding: 10px 14px;
    background: linear-gradient(to bottom, rgba(0,0,0,0.65), rgba(0,0,0,0));
    z-index: 5;
  }
  .lb-counter {
    font-size: 0.88rem;
    font-weight: 600;
    color: #e2e8f0;
    white-space: nowrap;
  }
  .lb-title {
    flex: 1;
    min-width: 0;
    font-size: 0.88rem;
    color: #cbd5e1;
    white-space: nowrap;
    overflow: hidden;
    text-overflow: ellipsis;
  }
  .lb-actions {
    display: flex;
    align-items: center;
    gap: 6px;
  }
  .lb-btn {
    appearance: none;
    border: 1px solid rgba(255,255,255,0.16);
    background: rgba(255,255,255,0.09);
    color: #ffffff;
    border-radius: 10px;
    padding: 7px 11px;
    font-size: 0.85rem;
    font-weight: 600;
    cursor: pointer;
    transition: background 0.15s;
  }
  .lb-btn:hover { background: rgba(255,255,255,0.20); }
  .lb-btn.active { background: #2563eb; border-color: #60a5fa; }

  .lb-stage {
    position: relative;
    flex: 1;
    min-height: 0;
    display: flex;
    align-items: center;
    justify-content: center;
    overflow: hidden;
    cursor: grab;
  }
  .lb-stage.dragging { cursor: grabbing; }
  .lb-stage img {
    max-width: 96%;
    max-height: 96%;
    object-fit: contain;
    border-radius: 4px;
    box-shadow: 0 20px 60px rgba(0,0,0,0.65);
    transform-origin: center center;
    transition: opacity 0.18s ease;
    will-change: transform;
    pointer-events: none;
  }
  .lb-nav {
    position: absolute;
    top: 50%;
    transform: translateY(-50%);
    width: 48px;
    height: 68px;
    border-radius: 14px;
    border: 1px solid rgba(255,255,255,0.14);
    background: rgba(15, 23, 42, 0.55);
    color: #fff;
    font-size: 1.8rem;
    cursor: pointer;
    display: flex;
    align-items: center;
    justify-content: center;
    z-index: 4;
    transition: background 0.18s, transform 0.15s;
  }
  .lb-nav:hover { background: rgba(37, 99, 235, 0.72); }
  .lb-nav.prev { left: 14px; }
  .lb-nav.next { right: 14px; }
  @media (max-width: 640px) {
    .lb-nav { width: 38px; height: 52px; font-size: 1.4rem; }
    .lb-nav.prev { left: 6px; }
    .lb-nav.next { right: 6px; }
    .lb-title { display: none; }
  }

  .lb-caption {
    text-align: center;
    padding: 4px 16px 8px;
    font-size: 0.82rem;
    color: #94a3b8;
  }

  .lb-strip {
    display: flex;
    gap: 8px;
    overflow-x: auto;
    padding: 8px 14px 14px;
    background: rgba(0, 0, 0, 0.55);
    border-top: 1px solid rgba(255,255,255,0.08);
    scrollbar-width: thin;
  }
  .lb-thumb {
    flex: 0 0 auto;
    width: 64px;
    height: 48px;
    border-radius: 7px;
    overflow: hidden;
    border: 2px solid transparent;
    opacity: 0.52;
    cursor: pointer;
    transition: opacity 0.16s, border-color 0.16s, transform 0.16s;
  }
  .lb-thumb:hover { opacity: 0.88; }
  .lb-thumb.active {
    opacity: 1;
    border-color: #3b82f6;
    transform: translateY(-2px);
  }
  .lb-thumb img {
    width: 100%;
    height: 100%;
    object-fit: cover;
    display: block;
  }
  footer {
    text-align: center;
    padding: 10px 16px 28px;
    color: var(--muted);
    font-size: 0.78rem;
  }
</style>
</head>
<body>
  <header class="topbar">
    <div class="topbar-inner">
      <div class="brand">
        <h1>{{TITLE}}</h1>
        <div class="meta">
          <span id="photoCount"></span>
          <span id="dateRange">{{DATE_RANGE}}</span>
        </div>
      </div>
      <div class="controls">
        <div class="search-wrap">
          <span class="ico">🔍</span>
          <input id="searchInput" type="search" placeholder="Filter photos..." autocomplete="off">
        </div>
        <button id="densityBtn" class="btn" title="Cycle grid size">⊞ Cozy</button>
        <button id="themeBtn" class="btn icon-only" title="Toggle light/dark theme">☀️</button>
        <button id="slideshowBtn" class="btn primary">▶ Slideshow</button>
      </div>
    </div>
  </header>

  <main>
    <div id="galleryGrid" class="grid density-cozy"></div>
    <div id="emptyState" class="empty-state">No photos match your filter.</div>
  </main>

  <footer>Exported with Picasa 4 (ever) • Self-contained interactive gallery</footer>

  <div id="lightbox" class="lightbox" role="dialog" aria-modal="true" aria-label="Photo Viewer">
    <div class="lb-progress"><div id="lbProgressBar" class="lb-progress-bar"></div></div>
    <div class="lb-top">
      <div id="lbCounter" class="lb-counter">1 / 1</div>
      <div id="lbTitle" class="lb-title"></div>
      <div class="lb-actions">
        <button id="lbPlayBtn" class="lb-btn" title="Play / Pause slideshow (Space)">▶</button>
        <button id="lbZoomOutBtn" class="lb-btn" title="Zoom out (-)">−</button>
        <button id="lbZoomResetBtn" class="lb-btn" title="Reset zoom (0)">100%</button>
        <button id="lbZoomInBtn" class="lb-btn" title="Zoom in (+)">+</button>
        <button id="lbDownloadBtn" class="lb-btn" title="Download photo">⬇</button>
        <button id="lbFullBtn" class="lb-btn" title="Fullscreen (F)">⛶</button>
        <button id="lbCloseBtn" class="lb-btn" title="Close (Esc)">✕</button>
      </div>
    </div>
    <div id="lbStage" class="lb-stage">
      <button id="lbPrevBtn" class="lb-nav prev" aria-label="Previous photo">‹</button>
      <img id="lbImage" alt="">
      <button id="lbNextBtn" class="lb-nav next" aria-label="Next photo">›</button>
    </div>
    <div id="lbCaption" class="lb-caption"></div>
    <div id="lbStrip" class="lb-strip"></div>
  </div>

<script>
const PHOTOS = {{PHOTOS_JSON}};

(function() {
  const grid = document.getElementById('galleryGrid');
  const emptyState = document.getElementById('emptyState');
  const photoCountEl = document.getElementById('photoCount');
  const dateRangeEl = document.getElementById('dateRange');
  const searchInput = document.getElementById('searchInput');
  const densityBtn = document.getElementById('densityBtn');
  const themeBtn = document.getElementById('themeBtn');
  const slideshowBtn = document.getElementById('slideshowBtn');

  const lightbox = document.getElementById('lightbox');
  const lbStage = document.getElementById('lbStage');
  const lbImage = document.getElementById('lbImage');
  const lbCounter = document.getElementById('lbCounter');
  const lbTitle = document.getElementById('lbTitle');
  const lbCaption = document.getElementById('lbCaption');
  const lbStrip = document.getElementById('lbStrip');
  const lbPlayBtn = document.getElementById('lbPlayBtn');
  const lbZoomResetBtn = document.getElementById('lbZoomResetBtn');
  const lbProgressBar = document.getElementById('lbProgressBar');

  let filtered = PHOTOS.slice();
  let currentIndex = 0;
  let zoom = 1, panX = 0, panY = 0;
  let playing = false, slideTimer = null, slideRaf = null, slideStart = 0;
  const SLIDE_MS = 4000;

  if (!dateRangeEl.textContent.trim()) dateRangeEl.style.display = 'none';

  const densities = [
    { cls: 'density-cozy', label: '⊞ Cozy' },
    { cls: 'density-large', label: '⊞ Large' },
    { cls: 'density-compact', label: '⊞ Compact' }
  ];
  let densityIdx = 0;
  densityBtn.addEventListener('click', () => {
    grid.classList.remove(densities[densityIdx].cls);
    densityIdx = (densityIdx + 1) % densities.length;
    grid.classList.add(densities[densityIdx].cls);
    densityBtn.textContent = densities[densityIdx].label;
  });

  themeBtn.addEventListener('click', () => {
    const root = document.documentElement;
    const isLight = root.getAttribute('data-theme') === 'light';
    root.setAttribute('data-theme', isLight ? 'dark' : 'light');
    themeBtn.textContent = isLight ? '☀️' : '🌙';
  });

  function renderGrid() {
    grid.innerHTML = '';
    photoCountEl.textContent = filtered.length === PHOTOS.length
      ? `${PHOTOS.length} photo${PHOTOS.length === 1 ? '' : 's'}`
      : `${filtered.length} of ${PHOTOS.length} photos`;
    emptyState.style.display = filtered.length ? 'none' : 'block';

    const frag = document.createDocumentFragment();
    filtered.forEach((p, idx) => {
      const card = document.createElement('div');
      card.className = 'card';
      card.tabIndex = 0;
      const img = document.createElement('img');
      img.src = p.thumb || p.src;
      img.alt = p.name;
      img.loading = 'lazy';
      img.decoding = 'async';
      const ov = document.createElement('div');
      ov.className = 'overlay';
      ov.innerHTML = `<div class="name"></div><div class="sub"></div>`;
      ov.querySelector('.name').textContent = p.name;
      ov.querySelector('.sub').textContent = p.date || `${p.w} × ${p.h}`;
      card.appendChild(img);
      card.appendChild(ov);
      card.addEventListener('click', () => openLightbox(idx));
      card.addEventListener('keydown', (e) => {
        if (e.key === 'Enter' || e.key === ' ') { e.preventDefault(); openLightbox(idx); }
      });
      frag.appendChild(card);
    });
    grid.appendChild(frag);
  }

  function renderStrip() {
    lbStrip.innerHTML = '';
    const frag = document.createDocumentFragment();
    filtered.forEach((p, idx) => {
      const el = document.createElement('div');
      el.className = 'lb-thumb' + (idx === currentIndex ? ' active' : '');
      const img = document.createElement('img');
      img.src = p.thumb || p.src;
      img.alt = p.name;
      img.loading = 'lazy';
      el.appendChild(img);
      el.addEventListener('click', () => showPhoto(idx));
      frag.appendChild(el);
    });
    lbStrip.appendChild(frag);
  }

  function applyTransform() {
    lbImage.style.transform = `translate3d(${panX}px, ${panY}px, 0) scale(${zoom})`;
    lbZoomResetBtn.textContent = `${Math.round(zoom * 100)}%`;
  }

  function resetZoom() {
    zoom = 1; panX = 0; panY = 0;
    applyTransform();
  }

  function setZoom(nextZoom, clientX, clientY) {
    const clamped = Math.max(1, Math.min(5, nextZoom));
    if (clamped === 1) { resetZoom(); return; }
    if (clientX !== undefined && clientY !== undefined) {
      const rect = lbStage.getBoundingClientRect();
      const cx = clientX - (rect.left + rect.width / 2);
      const cy = clientY - (rect.top + rect.height / 2);
      const ratio = clamped / zoom;
      panX = cx - (cx - panX) * ratio;
      panY = cy - (cy - panY) * ratio;
    }
    zoom = clamped;
    applyTransform();
  }

  function showPhoto(idx) {
    if (!filtered.length) return;
    currentIndex = (idx + filtered.length) % filtered.length;
    const p = filtered[currentIndex];
    resetZoom();
    lbImage.style.opacity = '0.25';
    lbImage.src = p.src;
    lbImage.alt = p.name;
    lbImage.onload = () => { lbImage.style.opacity = '1'; };
    lbCounter.textContent = `${currentIndex + 1} / ${filtered.length}`;
    lbTitle.textContent = p.name;
    const parts = [];
    if (p.date) parts.push(p.date);
    if (p.w && p.h) parts.push(`${p.w} × ${p.h}`);
    lbCaption.textContent = parts.join('   •   ');

    const thumbs = lbStrip.children;
    for (let i = 0; i < thumbs.length; i++) {
      thumbs[i].classList.toggle('active', i === currentIndex);
    }
    if (thumbs[currentIndex]) {
      thumbs[currentIndex].scrollIntoView({ behavior: 'smooth', inline: 'center', block: 'nearest' });
    }
    if (playing) restartSlideProgress();
  }

  function openLightbox(idx, autoPlay) {
    if (!filtered.length) return;
    renderStrip();
    lightbox.classList.add('open');
    document.body.style.overflow = 'hidden';
    showPhoto(idx);
    if (autoPlay) startSlideshow();
  }

  function closeLightbox() {
    stopSlideshow();
    lightbox.classList.remove('open');
    document.body.style.overflow = '';
    if (document.fullscreenElement) document.exitFullscreen().catch(() => {});
  }

  function restartSlideProgress() {
    cancelAnimationFrame(slideRaf);
    clearTimeout(slideTimer);
    slideStart = performance.now();
    const tick = (now) => {
      if (!playing) return;
      const pct = Math.min(100, ((now - slideStart) / SLIDE_MS) * 100);
      lbProgressBar.style.width = pct + '%';
      if (pct < 100) slideRaf = requestAnimationFrame(tick);
    };
    slideRaf = requestAnimationFrame(tick);
    slideTimer = setTimeout(() => { if (playing) showPhoto(currentIndex + 1); }, SLIDE_MS);
  }

  function startSlideshow() {
    playing = true;
    lbPlayBtn.textContent = '⏸';
    lbPlayBtn.classList.add('active');
    restartSlideProgress();
  }

  function stopSlideshow() {
    playing = false;
    lbPlayBtn.textContent = '▶';
    lbPlayBtn.classList.remove('active');
    clearTimeout(slideTimer);
    cancelAnimationFrame(slideRaf);
    lbProgressBar.style.width = '0%';
  }

  searchInput.addEventListener('input', () => {
    const q = searchInput.value.trim().toLowerCase();
    filtered = q
      ? PHOTOS.filter(p => (p.name + ' ' + (p.date || '')).toLowerCase().includes(q))
      : PHOTOS.slice();
    renderGrid();
  });

  slideshowBtn.addEventListener('click', () => openLightbox(0, true));
  document.getElementById('lbCloseBtn').addEventListener('click', closeLightbox);
  document.getElementById('lbPrevBtn').addEventListener('click', () => showPhoto(currentIndex - 1));
  document.getElementById('lbNextBtn').addEventListener('click', () => showPhoto(currentIndex + 1));
  lbPlayBtn.addEventListener('click', () => playing ? stopSlideshow() : startSlideshow());
  document.getElementById('lbZoomInBtn').addEventListener('click', () => setZoom(zoom * 1.35));
  document.getElementById('lbZoomOutBtn').addEventListener('click', () => setZoom(zoom / 1.35));
  lbZoomResetBtn.addEventListener('click', resetZoom);

  document.getElementById('lbDownloadBtn').addEventListener('click', () => {
    const p = filtered[currentIndex];
    if (!p) return;
    const a = document.createElement('a');
    a.href = p.src;
    a.download = p.name || 'photo.jpg';
    document.body.appendChild(a);
    a.click();
    a.remove();
  });

  document.getElementById('lbFullBtn').addEventListener('click', () => {
    if (!document.fullscreenElement) {
      lightbox.requestFullscreen().catch(() => {});
    } else {
      document.exitFullscreen().catch(() => {});
    }
  });

  // Mouse wheel zoom centered on cursor
  lbStage.addEventListener('wheel', (e) => {
    e.preventDefault();
    const factor = e.deltaY < 0 ? 1.18 : (1 / 1.18);
    setZoom(zoom * factor, e.clientX, e.clientY);
  }, { passive: false });

  // Mouse drag pan / Touch swipe & pinch-to-zoom
  let dragging = false, startX = 0, startY = 0, startPanX = 0, startPanY = 0;
  let lastTapTime = 0, pinchStartDist = 0, pinchStartZoom = 1;

  lbStage.addEventListener('pointerdown', (e) => {
    if (e.target.closest('button')) return;
    lbStage.setPointerCapture(e.pointerId);
    dragging = true;
    startX = e.clientX; startY = e.clientY;
    startPanX = panX; startPanY = panY;
    lbStage.classList.add('dragging');
  });

  lbStage.addEventListener('pointermove', (e) => {
    if (!dragging) return;
    const dx = e.clientX - startX;
    const dy = e.clientY - startY;
    if (zoom > 1.01) {
      panX = startPanX + dx;
      panY = startPanY + dy;
      applyTransform();
    }
  });

  lbStage.addEventListener('pointerup', (e) => {
    if (!dragging) return;
    dragging = false;
    lbStage.classList.remove('dragging');
    const dx = e.clientX - startX;
    const dy = e.clientY - startY;
    if (zoom <= 1.01 && Math.abs(dx) > 55 && Math.abs(dx) > Math.abs(dy) * 1.4) {
      showPhoto(dx < 0 ? currentIndex + 1 : currentIndex - 1);
      return;
    }
    if (Math.abs(dx) < 8 && Math.abs(dy) < 8) {
      const now = Date.now();
      if (now - lastTapTime < 280) {
        if (zoom > 1.05) resetZoom();
        else setZoom(2.2, e.clientX, e.clientY);
        lastTapTime = 0;
      } else {
        lastTapTime = now;
      }
    }
  });

  lbStage.addEventListener('touchstart', (e) => {
    if (e.touches.length === 2) {
      dragging = false;
      const dx = e.touches[0].clientX - e.touches[1].clientX;
      const dy = e.touches[0].clientY - e.touches[1].clientY;
      pinchStartDist = Math.hypot(dx, dy);
      pinchStartZoom = zoom;
    }
  }, { passive: true });

  lbStage.addEventListener('touchmove', (e) => {
    if (e.touches.length === 2 && pinchStartDist > 0) {
      e.preventDefault();
      const dx = e.touches[0].clientX - e.touches[1].clientX;
      const dy = e.touches[0].clientY - e.touches[1].clientY;
      const dist = Math.hypot(dx, dy);
      const midX = (e.touches[0].clientX + e.touches[1].clientX) / 2;
      const midY = (e.touches[0].clientY + e.touches[1].clientY) / 2;
      setZoom(pinchStartZoom * (dist / pinchStartDist), midX, midY);
    }
  }, { passive: false });

  window.addEventListener('keydown', (e) => {
    if (!lightbox.classList.contains('open')) return;
    if (e.key === 'Escape') closeLightbox();
    else if (e.key === 'ArrowRight') showPhoto(currentIndex + 1);
    else if (e.key === 'ArrowLeft') showPhoto(currentIndex - 1);
    else if (e.key === ' ') { e.preventDefault(); playing ? stopSlideshow() : startSlideshow(); }
    else if (e.key === '+' || e.key === '=') setZoom(zoom * 1.25);
    else if (e.key === '-') setZoom(zoom / 1.25);
    else if (e.key === '0') resetZoom();
    else if (e.key === 'f' || e.key === 'F') document.getElementById('lbFullBtn').click();
  });

  renderGrid();
})();
</script>
</body>
</html>
)HTML");

    html.replace("{{TITLE}}", safeTitle);
    html.replace("{{DATE_RANGE}}", safeDate);
    html.replace("{{PHOTOS_JSON}}", photosJsonSafe);
    return html;
}

} // namespace

HtmlGalleryExporter::HtmlGalleryExporter(QObject* parent) : QObject(parent) {}

void HtmlGalleryExporter::cancel() {
    m_cancelRequested.store(true);
}

HtmlGalleryExporter::~HtmlGalleryExporter() {
    cancel();
    waitForFinished();
}

void HtmlGalleryExporter::waitForFinished() {
    m_pool.waitForDone();
}

void HtmlGalleryExporter::exportCollectionAsync(const QString& galleryTitle,
                                                const QVector<MediaRecord>& media,
                                                const QString& outputFilePath,
                                                int maxDimension,
                                                int jpegQuality,
                                                MediaImageProvider* mediaProvider) {
    m_cancelRequested.store(false);
    const int clampedQuality = qBound(50, jpegQuality, 98);

    (void)QtConcurrent::run(&m_pool, [this, galleryTitle, media, outputFilePath, maxDimension, clampedQuality, mediaProvider]() {
        QVector<MediaRecord> photos;
        photos.reserve(media.size());
        int skippedVideos = 0;
        for (const auto& m : media) {
            if (m.mediaType == 0) {
                photos.push_back(m);
            } else {
                ++skippedVideos;
            }
        }

        if (photos.isEmpty()) {
            emit exportFinished(false, outputFilePath,
                                skippedVideos > 0
                                    ? QStringLiteral("This collection only contains videos; HTML export embeds photos.")
                                    : QStringLiteral("No photos found in the selected collection."));
            return;
        }

        const int total = photos.size();
        QJsonArray photoArray;
        qint64 minTs = 0;
        qint64 maxTs = 0;
        int failedCount = 0;

        for (int i = 0; i < total; ++i) {
            if (m_cancelRequested.load()) {
                emit exportFinished(false, outputFilePath, QStringLiteral("Export cancelled."));
                return;
            }

            const auto& rec = photos[i];
            emit exportProgress(i, total, QString("Encoding %1 of %2: %3").arg(i + 1).arg(total).arg(rec.filename));

            QImage fullImg = loadPhotoImage(rec, mediaProvider);
            if (fullImg.isNull()) {
                ++failedCount;
                continue;
            }

            if (maxDimension > 0 && (fullImg.width() > maxDimension || fullImg.height() > maxDimension)) {
                fullImg = fullImg.scaled(maxDimension, maxDimension, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            }

            QImage thumbImg = fullImg;
            if (thumbImg.width() > 480 || thumbImg.height() > 480) {
                thumbImg = thumbImg.scaled(480, 480, Qt::KeepAspectRatio, Qt::SmoothTransformation);
            }

            const QString fullDataUri = encodeJpegBase64(fullImg, clampedQuality);
            const QString thumbDataUri = encodeJpegBase64(thumbImg, 76);
            if (fullDataUri.isEmpty()) {
                ++failedCount;
                continue;
            }

            const qint64 ts = rec.dateTaken > 0 ? rec.dateTaken : rec.fileMtime;
            if (ts > 0) {
                if (minTs == 0 || ts < minTs) minTs = ts;
                if (maxTs == 0 || ts > maxTs) maxTs = ts;
            }

            QJsonObject obj;
            obj["name"] = rec.filename;
            obj["date"] = ts > 0 ? QDateTime::fromSecsSinceEpoch(ts).toString("d MMM yyyy") : QString();
            obj["w"] = fullImg.width();
            obj["h"] = fullImg.height();
            obj["src"] = fullDataUri;
            obj["thumb"] = thumbDataUri.isEmpty() ? fullDataUri : thumbDataUri;
            photoArray.append(obj);
        }

        if (photoArray.isEmpty()) {
            emit exportFinished(false, outputFilePath, QStringLiteral("Could not decode any photos for export."));
            return;
        }

        emit exportProgress(total, total, QStringLiteral("Writing HTML file..."));

        QString jsonStr = QString::fromUtf8(QJsonDocument(photoArray).toJson(QJsonDocument::Compact));
        // Prevent any accidental </script> sequence inside JSON string literals
        jsonStr.replace("</", "<\\/");

        const QString dateRange = buildDateRangeText(minTs, maxTs);
        const QString html = buildHtmlDocument(galleryTitle, dateRange, jsonStr);

        QSaveFile outFile(outputFilePath);
        if (!outFile.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            emit exportFinished(false, outputFilePath,
                                QString("Failed to open output file for writing: %1").arg(outFile.errorString()));
            return;
        }
        outFile.write(html.toUtf8());
        if (!outFile.commit()) {
            emit exportFinished(false, outputFilePath,
                                QString("Failed to save HTML file: %1").arg(outFile.errorString()));
            return;
        }

        const double mb = QFileInfo(outputFilePath).size() / (1024.0 * 1024.0);
        QString msg = QString("Exported %1 photo(s) to %2 (%3 MB).")
                          .arg(photoArray.size())
                          .arg(QFileInfo(outputFilePath).fileName())
                          .arg(mb, 0, 'f', 1);
        if (skippedVideos > 0) {
            msg += QString(" Skipped %1 video(s).").arg(skippedVideos);
        }
        if (failedCount > 0) {
            msg += QString(" %1 unreadable file(s) skipped.").arg(failedCount);
        }
        emit exportFinished(true, outputFilePath, msg);
    });
}
