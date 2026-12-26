#include "FolderScanner.h"

#ifdef Q_OS_WIN
#include "WinRecursiveWatcher.h"
#endif

#include <QDirIterator>
#include <QElapsedTimer>
#include <QFileInfo>
#include <QDateTime>
#include <QMimeDatabase>
#include <QMetaObject>
#include <QThread>
#include "core/MediaMetadataReader.h"

FolderScanner::FolderScanner(DatabaseManager* db, QObject* parent)
    : QObject(parent), m_db(db) {
    m_scanPool.setMaxThreadCount(1);
    m_workerPool.setMaxThreadCount(qBound(2, QThread::idealThreadCount() / 2, 4));
    m_debounceTimer.setSingleShot(true);
    m_debounceTimer.setInterval(500);
#ifdef Q_OS_WIN
    m_winWatcher = std::make_unique<WinRecursiveWatcher>(this);
    connect(m_winWatcher.get(), &WinRecursiveWatcher::directoryChanged, this, &FolderScanner::onDirectoryChanged);
#else
    m_watcherPool.setMaxThreadCount(1);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, &FolderScanner::onDirectoryChanged);
#endif
    connect(&m_debounceTimer, &QTimer::timeout, this, &FolderScanner::processPendingWatchEvents);
}

FolderScanner::~FolderScanner() {
    m_cancelRequested.store(true, std::memory_order_release);
#ifdef Q_OS_WIN
    if (m_winWatcher) {
        m_winWatcher->stopAll();
    }
#else
    m_watcherRefreshGen.fetch_add(1, std::memory_order_acq_rel);
    m_watcherPool.clear();
#endif
    m_scanPool.clear();
    m_workerPool.clear();
#ifndef Q_OS_WIN
    m_watcherPool.waitForDone();
#endif
    m_scanPool.waitForDone();
    m_workerPool.waitForDone();
}

bool FolderScanner::isSupportedMedia(const QFileInfo& fi, int& mediaTypeOut) const {
    static const QSet<QString> imgExts = {"jpg", "jpeg", "png", "webp", "bmp", "gif", "tif", "tiff", "heic", "heif"};
    static const QSet<QString> vidExts = {
        "mp4", "mov", "avi", "mkv", "wmv", "m4v", "webm", "flv", "f4v",
        "3gp", "3g2", "mpg", "mpeg", "mpe", "mpv", "m2v", "m1v", "mp2",
        "m2p", "ts", "mts", "m2ts", "vob", "ogv", "ogm", "divx", "xvid",
        "asf", "rm", "rmvb", "dv", "mxf", "wtv", "dvr-ms", "avchd",
        "hevc", "h264", "h265", "264", "265", "bik", "roq", "nsv", "nut",
        "svi", "ps", "trp", "tp", "tod", "mod"
    };
    QString s = fi.suffix().toLower();
    if (imgExts.contains(s)) { mediaTypeOut = 0; return true; }
    if (vidExts.contains(s)) { mediaTypeOut = 1; return true; }

    static thread_local QMimeDatabase mimeDb;
    QMimeType mime = mimeDb.mimeTypeForFile(fi, QMimeDatabase::MatchExtension);
    if (mime.isValid() && mime.name().startsWith(QLatin1String("video/"))) {
        mediaTypeOut = 1;
        return true;
    }
    return false;
}

void FolderScanner::refreshWatchers() {
    if (m_cancelRequested.load(std::memory_order_acquire)) return;

    QStringList watchRoots;
    if (m_db) {
        const auto folders = m_db->getWatchedFolders();
        for (const auto& f : folders) {
            if (f.scanMode == 2 && !f.path.isEmpty()) {
                watchRoots.push_back(QDir::cleanPath(f.path));
            }
        }
    }

#ifdef Q_OS_WIN
    // Native recursive watcher uses a single ReadDirectoryChangesW handle per root
    // (no subdirectory enumeration required).
    if (m_winWatcher) {
        m_winWatcher->setWatchedRoots(watchRoots);
    }
    return;
#else
    const uint64_t gen = m_watcherRefreshGen.fetch_add(1, std::memory_order_acq_rel) + 1;
    m_watcherPool.clear();

    if (watchRoots.isEmpty()) {
        const QStringList existing = m_watcher.directories();
        if (!existing.isEmpty()) {
            m_watcher.removePaths(existing);
        }
        return;
    }

    // Enumerate subdirectories off the GUI thread so deep folder trees or slow drives never stall the UI.
    m_watcherPool.start([this, watchRoots, gen]() {
        QSet<QString> desiredClean;
        for (const QString& root : watchRoots) {
            if (m_cancelRequested.load(std::memory_order_acquire) ||
                m_watcherRefreshGen.load(std::memory_order_acquire) != gen) {
                return;
            }
            if (!QDir(root).exists()) continue;
            desiredClean.insert(root);
            QDirIterator it(root, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                if (m_cancelRequested.load(std::memory_order_acquire) ||
                    m_watcherRefreshGen.load(std::memory_order_acquire) != gen) {
                    return;
                }
                desiredClean.insert(QDir::cleanPath(it.next()));
            }
        }

        if (m_cancelRequested.load(std::memory_order_acquire) ||
            m_watcherRefreshGen.load(std::memory_order_acquire) != gen) {
            return;
        }

        QMetaObject::invokeMethod(this, [this, desiredClean = std::move(desiredClean), gen]() {
            if (m_cancelRequested.load(std::memory_order_acquire) ||
                m_watcherRefreshGen.load(std::memory_order_acquire) != gen) {
                return;
            }

            const QStringList currentRaw = m_watcher.directories();
            QSet<QString> currentClean;
            currentClean.reserve(currentRaw.size());
            QStringList toRemove;
            for (const QString& raw : currentRaw) {
                const QString clean = QDir::cleanPath(raw);
                currentClean.insert(clean);
                if (!desiredClean.contains(clean)) {
                    toRemove.push_back(raw);
                }
            }

            QStringList toAdd;
            for (const QString& dir : desiredClean) {
                if (!currentClean.contains(dir)) {
                    toAdd.push_back(dir);
                }
            }

            if (!toRemove.isEmpty()) {
                m_watcher.removePaths(toRemove);
            }
            if (!toAdd.isEmpty()) {
                m_watcher.addPaths(toAdd);
            }
        }, Qt::QueuedConnection);
    });
#endif
}

void FolderScanner::watchDirectory(const QString& dirPath) {
#ifdef Q_OS_WIN
    // Subdirectories under watched roots are already covered by the recursive root watcher.
    Q_UNUSED(dirPath);
    return;
#else
    const QString clean = QDir::cleanPath(dirPath);
    if (clean.isEmpty() || !QDir(clean).exists()) return;
    const auto folders = m_db->getWatchedFolders();
    for (const auto& f : folders) {
        if (f.scanMode != 2) continue;
        const QString root = QDir::cleanPath(f.path);
        const QString prefix = root.endsWith('/') ? root : (root + '/');
        if (clean.compare(root, Qt::CaseInsensitive) == 0 ||
            clean.startsWith(prefix, Qt::CaseInsensitive)) {
            if (!m_watcher.directories().contains(clean)) {
                m_watcher.addPath(clean);
            }
            break;
        }
    }
#endif
}

void FolderScanner::unwatchTree(const QString& rootPath) {
#ifdef Q_OS_WIN
    if (m_winWatcher) {
        m_winWatcher->unwatchTree(rootPath);
    }
    return;
#else
    // Cancel any in-flight background watcher refresh so it cannot re-watch a directory about to be renamed/trashed.
    m_watcherRefreshGen.fetch_add(1, std::memory_order_acq_rel);
    m_watcherPool.clear();

    const QString clean = QDir::cleanPath(rootPath);
    if (clean.isEmpty()) return;
    const QString prefix = clean.endsWith('/') ? clean : (clean + '/');
    QStringList toRemove;
    const QStringList watched = m_watcher.directories();
    for (const QString& d : watched) {
        const QString cd = QDir::cleanPath(d);
        if (cd.compare(clean, Qt::CaseInsensitive) == 0 ||
            cd.startsWith(prefix, Qt::CaseInsensitive)) {
            toRemove.push_back(d);
        }
    }
    if (!toRemove.isEmpty()) {
        m_watcher.removePaths(toRemove);
    }
#endif
}

void FolderScanner::scanAllWatchedFolders(bool deepScan) {
    auto folders = m_db->getWatchedFolders();
    for (const auto& f : folders) {
        if (f.scanMode > 0 && QDir(f.path).exists()) {
            scanFolderAsync(f.path, false, deepScan);
        }
    }
    refreshWatchers();
}

void FolderScanner::scanFolderAsync(const QString& rootPath, bool watchAlways, bool deepScan) {
    if (m_cancelRequested.load(std::memory_order_acquire)) return;
    if (watchAlways) {
        refreshWatchers();
    }
    const QString cleanRoot = QDir::cleanPath(rootPath);
    const QString queueKey = deepScan ? (cleanRoot + QStringLiteral("#deep")) : cleanRoot;
    {
        QMutexLocker lock(&m_queueMutex);
        if (m_queuedRoots.contains(queueKey)) return;
        m_queuedRoots.insert(queueKey);
    }
    emit scanStarted(cleanRoot);
    m_scanPool.start([this, cleanRoot, queueKey, deepScan]() {
        if (!m_cancelRequested.load(std::memory_order_acquire)) {
            scanDirectoryTree(cleanRoot, deepScan);
        }
        QMutexLocker lock(&m_queueMutex);
        m_queuedRoots.remove(queueKey);
    });
}

void FolderScanner::scanDirectoryTree(const QString& rootPath, bool deepScan) {
    int changedCount = 0;
    int markedMissing = 0;
    int processedItems = 0;
    QElapsedTimer progressTimer;
    progressTimer.start();

    QStringList dirsToScan;
    QSet<QString> existingDirSet;
    QString cleanRoot = QDir::cleanPath(rootPath);
    dirsToScan << cleanRoot;
    existingDirSet.insert(cleanRoot);

    QDirIterator dirIt(rootPath, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (dirIt.hasNext()) {
        if (m_cancelRequested.load(std::memory_order_acquire)) return;
        QString d = QDir::cleanPath(dirIt.next());
        dirsToScan << d;
        existingDirSet.insert(d);
    }

    struct ScannedEntry {
        QFileInfo fi;
        int mediaType = 0;
    };
    struct PendingFile {
        QString filename;
        QString fullPath;
        qint64 fileSize = 0;
        qint64 fileMtime = 0;
        qint64 fallbackDate = 0;
        int mediaType = 0;
    };

    const int totalDirs = static_cast<int>(dirsToScan.size());
    for (int dirIdx = 0; dirIdx < totalDirs; ++dirIdx) {
        const QString& dirPath = dirsToScan[dirIdx];
        if (m_cancelRequested.load(std::memory_order_acquire)) return;
        if (progressTimer.elapsed() >= 3000) {
            emit scanProgress(cleanRoot, processedItems, dirIdx + 1, totalDirs);
            progressTimer.restart();
        }
        QDir dir(dirPath);
        QFileInfoList entries = dir.entryInfoList(QDir::Files | QDir::Readable, QDir::Name);
        QVector<ScannedEntry> mediaFiles;
        mediaFiles.reserve(entries.size());
        qint64 newestMtime = 0;

        for (const QFileInfo& fi : entries) {
            int mediaType = 0;
            if (isSupportedMedia(fi, mediaType)) {
                mediaFiles.push_back({fi, mediaType});
                qint64 mt = fi.lastModified().toSecsSinceEpoch();
                if (mt > newestMtime) newestMtime = mt;
            }
        }

        if (mediaFiles.isEmpty()) {
            const qint64 emptiedColId = m_db->findFolderCollection(dirPath);
            if (emptiedColId > 0) {
                const QFileInfo dirInfo(dirPath);
                if (dirInfo.isDir() && dirInfo.isReadable()) {
                    markedMissing += m_db->removeMissingMediaInFolder(emptiedColId, {});
                }
            }
            continue;
        }

        QString existingColName;
        const QString currentDirName = dir.dirName();
        qint64 colId = m_db->findFolderCollection(dirPath, &existingColName);
        const bool isNewFolder = (colId < 0);
        const bool nameChanged = (!isNewFolder && existingColName != currentDirName);
        if (isNewFolder) {
            colId = m_db->upsertFolderCollection(dirPath, currentDirName, newestMtime);
            if (colId < 0) continue;
        } else if (nameChanged) {
            // Preserve display_date while reflecting case-only external renames on Windows/macOS.
            m_db->upsertFolderCollection(dirPath, currentDirName, 0);
            ++changedCount;
        }

        const QHash<QString, ExistingMediaInfo> existingMap = deepScan
            ? QHash<QString, ExistingMediaInfo>{}
            : m_db->getExistingMediaInfoInFolder(colId);

        QSet<QString> existingNames;
        existingNames.reserve(mediaFiles.size());
        QVector<PendingFile> pendingFiles;
        double sumCaptureDate = 0.0;
        int captureDateCount = 0;

        for (const ScannedEntry& entry : mediaFiles) {
            if (m_cancelRequested.load(std::memory_order_acquire)) return;

            const QFileInfo& fi = entry.fi;
            const QString fname = fi.fileName();
            existingNames.insert(fname);

            const qint64 fsize = fi.size();
            const qint64 fmtime = fi.lastModified().toSecsSinceEpoch();

            // Fast-skip unchanged files on normal/incremental scans (0 file opens, 0 EXIF parses, 0 SHA-256 hashes)
            if (!deepScan) {
                auto it = existingMap.constFind(fname);
                if (it != existingMap.constEnd() && it->fileSize == fsize && it->fileMtime == fmtime) {
                    ++processedItems;
                    if ((processedItems & 31) == 0 && progressTimer.elapsed() >= 3000) {
                        emit scanProgress(cleanRoot, processedItems, dirIdx + 1, totalDirs);
                        progressTimer.restart();
                    }
                    if (it->dateTaken > 0) {
                        sumCaptureDate += static_cast<double>(it->dateTaken);
                        ++captureDateCount;
                    }
                    continue;
                }
            }

            const QDateTime birthDt = fi.birthTime();
            const qint64 fallbackDate = birthDt.isValid() ? birthDt.toSecsSinceEpoch() : fmtime;
            pendingFiles.push_back({
                fname,
                QDir::cleanPath(fi.absoluteFilePath()),
                fsize,
                fmtime,
                fallbackDate,
                entry.mediaType
            });
        }

        auto buildRecord = [colId](const PendingFile& pf) -> MediaRecord {
            MediaRecord rec;
            rec.folderCollectionId = colId;
            rec.filename = pf.filename;
            rec.fullPath = pf.fullPath;
            rec.fileSize = pf.fileSize;
            rec.fileMtime = pf.fileMtime;
            rec.mediaType = pf.mediaType;

            // Single-open inspection: EXIF/GPS + image dimensions + SHA-256 fingerprint in one pass
            const auto scanMeta = MediaMetadataReader::readScanMetadata(pf.fullPath, pf.mediaType, pf.fallbackDate);
            rec.dateTaken = scanMeta.dateTaken;
            rec.hasGps = scanMeta.hasGps;
            rec.gpsLat = scanMeta.gpsLat;
            rec.gpsLon = scanMeta.gpsLon;
            rec.width = scanMeta.width;
            rec.height = scanMeta.height;
            rec.fileFingerprint = scanMeta.fileFingerprint;
            rec.metadataJson = scanMeta.metadataJson;
            return rec;
        };

        int upsertedInFolder = 0;
        constexpr int kBatchChunkSize = 256;
        const int totalPending = static_cast<int>(pendingFiles.size());

        for (int chunkStart = 0; chunkStart < totalPending; chunkStart += kBatchChunkSize) {
            if (m_cancelRequested.load(std::memory_order_acquire)) return;
            const int chunkLen = qMin(kBatchChunkSize, totalPending - chunkStart);
            QVector<MediaRecord> chunkRecords(chunkLen);

            if (chunkLen == 1) {
                chunkRecords[0] = buildRecord(pendingFiles[chunkStart]);
            } else {
                std::atomic<int> nextIdx{0};
                const int workerCount = qMin(m_workerPool.maxThreadCount(), chunkLen);
                for (int w = 0; w < workerCount; ++w) {
                    m_workerPool.start([this, &pendingFiles, &chunkRecords, &nextIdx, &buildRecord, chunkStart, chunkLen]() {
                        while (!m_cancelRequested.load(std::memory_order_acquire)) {
                            const int localIdx = nextIdx.fetch_add(1, std::memory_order_relaxed);
                            if (localIdx >= chunkLen) break;
                            chunkRecords[localIdx] = buildRecord(pendingFiles[chunkStart + localIdx]);
                        }
                    });
                }
                m_workerPool.waitForDone();
            }

            if (m_cancelRequested.load(std::memory_order_acquire)) return;

            for (const MediaRecord& rec : chunkRecords) {
                if (rec.dateTaken > 0) {
                    sumCaptureDate += static_cast<double>(rec.dateTaken);
                    ++captureDateCount;
                }
            }

            upsertedInFolder += m_db->upsertMediaItemsBatch(chunkRecords);
            processedItems += chunkLen;
            if (progressTimer.elapsed() >= 3000) {
                emit scanProgress(cleanRoot, processedItems, dirIdx + 1, totalDirs);
                progressTimer.restart();
            }
        }

        const int removedInFolder = m_db->removeMissingMediaInFolder(colId, existingNames);
        changedCount += upsertedInFolder;
        markedMissing += removedInFolder;

        if ((isNewFolder || upsertedInFolder > 0 || removedInFolder > 0 || deepScan) && captureDateCount > 0) {
            const qint64 avgCaptureDate = static_cast<qint64>(qRound64(sumCaptureDate / captureDateCount));
            m_db->upsertFolderCollection(dirPath, currentDirName, avgCaptureDate);
        }
    }

    if (m_cancelRequested.load(std::memory_order_acquire)) return;
    markedMissing += m_db->markMissingFoldersUnderRoot(cleanRoot, existingDirSet);
    changedCount += markedMissing;

    if (markedMissing > 0 || deepScan || !m_reconciledOnce.exchange(true, std::memory_order_acq_rel)) {
        changedCount += m_db->reattachMissingMediaToFreshCopies();
    }
    emit scanFinished(changedCount, deepScan);
}

void FolderScanner::setWatchSuppressed(bool suppressed) {
    m_watchSuppressed.store(suppressed, std::memory_order_release);
    if (suppressed) {
        m_debounceTimer.stop();
        m_pendingDirs.clear();
    }
}

void FolderScanner::onDirectoryChanged(const QString& path) {
    if (m_watchSuppressed.load(std::memory_order_acquire)) {
        return;
    }
    m_pendingDirs.insert(path);
    m_debounceTimer.start();
}

void FolderScanner::processPendingWatchEvents() {
    if (m_watchSuppressed.load(std::memory_order_acquire)) {
        m_pendingDirs.clear();
        return;
    }
    auto dirs = m_pendingDirs;
    m_pendingDirs.clear();
    for (const QString& d : dirs) {
        scanFolderAsync(d, false);
    }
}
