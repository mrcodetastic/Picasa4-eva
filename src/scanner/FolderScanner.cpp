#include "FolderScanner.h"

#include <QDirIterator>
#include <QFileInfo>
#include <QImageReader>
#include <QtConcurrent>
#include <QDateTime>
#include <QMimeDatabase>
#include <QCryptographicHash>
#include <QFile>
#include "core/MediaMetadataReader.h"

FolderScanner::FolderScanner(DatabaseManager* db, QObject* parent)
    : QObject(parent), m_db(db) {
    m_scanPool.setMaxThreadCount(1);
    m_debounceTimer.setSingleShot(true);
    m_debounceTimer.setInterval(500);
    connect(&m_watcher, &QFileSystemWatcher::directoryChanged, this, &FolderScanner::onDirectoryChanged);
    connect(&m_debounceTimer, &QTimer::timeout, this, &FolderScanner::processPendingWatchEvents);
}

FolderScanner::~FolderScanner() {
    m_cancelRequested.store(true, std::memory_order_release);
    m_scanPool.clear();
    m_scanPool.waitForDone();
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

    QMimeDatabase mimeDb;
    QMimeType mime = mimeDb.mimeTypeForFile(fi, QMimeDatabase::MatchExtension);
    if (mime.isValid() && mime.name().startsWith(QLatin1String("video/"))) {
        mediaTypeOut = 1;
        return true;
    }
    return false;
}

void FolderScanner::refreshWatchers() {
    if (!m_watcher.directories().isEmpty()) {
        m_watcher.removePaths(m_watcher.directories());
    }
    auto folders = m_db->getWatchedFolders();
    for (const auto& f : folders) {
        if (f.scanMode == 2 && QDir(f.path).exists()) {
            m_watcher.addPath(f.path);
            QDirIterator it(f.path, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
            while (it.hasNext()) {
                m_watcher.addPath(it.next());
            }
        }
    }
}

void FolderScanner::scanAllWatchedFolders() {
    auto folders = m_db->getWatchedFolders();
    for (const auto& f : folders) {
        if (f.scanMode > 0 && QDir(f.path).exists()) {
            scanFolderAsync(f.path, f.scanMode == 2);
        }
    }
    refreshWatchers();
}

void FolderScanner::scanFolderAsync(const QString& rootPath, bool watchAlways) {
    if (m_cancelRequested.load(std::memory_order_acquire)) return;
    if (watchAlways) {
        refreshWatchers();
    }
    const QString cleanRoot = QDir::cleanPath(rootPath);
    {
        QMutexLocker lock(&m_queueMutex);
        if (m_queuedRoots.contains(cleanRoot)) return;
        m_queuedRoots.insert(cleanRoot);
    }
    emit scanStarted(cleanRoot);
    m_scanPool.start([this, cleanRoot]() {
        if (!m_cancelRequested.load(std::memory_order_acquire)) {
            scanDirectoryTree(cleanRoot);
        }
        QMutexLocker lock(&m_queueMutex);
        m_queuedRoots.remove(cleanRoot);
    });
}

namespace {
QString computeFileFingerprint(const QString& fullPath, qint64 fileSize) {
    QFile f(fullPath);
    if (!f.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(QByteArray::number(fileSize));
    constexpr qint64 chunkSize = 65536; // 64 KB
    hash.addData(f.read(chunkSize));
    if (fileSize > chunkSize) {
        f.seek(qMax<qint64>(chunkSize, fileSize - chunkSize));
        hash.addData(f.read(chunkSize));
    }
    return QString::fromLatin1(hash.result().toHex());
}
} // namespace

void FolderScanner::scanDirectoryTree(const QString& rootPath) {
    int processed = 0;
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

    for (const QString& dirPath : dirsToScan) {
        if (m_cancelRequested.load(std::memory_order_acquire)) return;
        QDir dir(dirPath);
        QFileInfoList entries = dir.entryInfoList(QDir::Files | QDir::Readable, QDir::Name);
        QVector<QFileInfo> mediaFiles;
        qint64 newestMtime = 0;

        for (const QFileInfo& fi : entries) {
            int mediaType = 0;
            if (isSupportedMedia(fi, mediaType)) {
                mediaFiles.push_back(fi);
                qint64 mt = fi.lastModified().toSecsSinceEpoch();
                if (mt > newestMtime) newestMtime = mt;
            }
        }

        if (mediaFiles.isEmpty()) continue;

        qint64 colId = m_db->upsertFolderCollection(dirPath, dir.dirName(), newestMtime);
        if (colId < 0) continue;

        QSet<QString> existingNames;
        double sumCaptureDate = 0.0;
        int captureDateCount = 0;
        for (const QFileInfo& fi : mediaFiles) {
            if (m_cancelRequested.load(std::memory_order_acquire)) return;
            int mediaType = 0;
            isSupportedMedia(fi, mediaType);
            existingNames.insert(fi.fileName());

            MediaRecord rec;
            rec.folderCollectionId = colId;
            rec.filename = fi.fileName();
            rec.fullPath = QDir::cleanPath(fi.absoluteFilePath());
            rec.fileSize = fi.size();
            rec.fileMtime = fi.lastModified().toSecsSinceEpoch();
            rec.mediaType = mediaType;

            const QDateTime birthDt = fi.birthTime();
            const qint64 fallbackDate = birthDt.isValid() ? birthDt.toSecsSinceEpoch() : rec.fileMtime;
            const auto scanMeta = MediaMetadataReader::readScanMetadata(rec.fullPath, mediaType, fallbackDate);
            rec.dateTaken = scanMeta.dateTaken;
            rec.hasGps = scanMeta.hasGps;
            if (rec.dateTaken > 0) {
                sumCaptureDate += static_cast<double>(rec.dateTaken);
                ++captureDateCount;
            }

            if (mediaType == 0) {
                QImageReader reader(rec.fullPath);
                QSize sz = reader.size();
                if (sz.isValid()) {
                    rec.width = sz.width();
                    rec.height = sz.height();
                }
            }
            rec.fileFingerprint = computeFileFingerprint(rec.fullPath, rec.fileSize);
            m_db->upsertMediaItem(rec);
            ++processed;
        }
        if (captureDateCount > 0) {
            const qint64 avgCaptureDate = static_cast<qint64>(qRound64(sumCaptureDate / captureDateCount));
            m_db->upsertFolderCollection(dirPath, dir.dirName(), avgCaptureDate);
        }
        m_db->removeMissingMediaInFolder(colId, existingNames);
    }

    if (m_cancelRequested.load(std::memory_order_acquire)) return;
    m_db->markMissingFoldersUnderRoot(cleanRoot, existingDirSet);
    emit scanFinished(processed);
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
