#include "AppController.h"

#include <QDesktopServices>
#include <QUrl>
#include <QUrlQuery>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QDirIterator>
#include <QProcess>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include <QDateTime>
#include <QGuiApplication>
#include <QImageReader>
#include <QMap>
#include <QPointer>
#include <QSet>
#include <QtConcurrent>
#include <QRect>
#include <QRegularExpression>
#include <QScreen>
#include <QStandardPaths>
#include <QTransform>
#include <QUuid>
#include <QWindow>
#include <algorithm>
#include <random>
#include "MediaMetadataReader.h"
#include "EmailDraftBuilder.h"
#include "WinShareHelper.h"
#include "cache/WinImageDecoder.h"

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#include <shlobj.h>
#elif defined(Q_OS_MACOS)
#include <mach/mach.h>
#endif
#ifdef Q_OS_UNIX
#include <sys/stat.h>
#include <unistd.h>
#endif

// Initializes application state, loads persisted UI settings, configures debounce timers
// (250 ms post-scan reload, 5 s idle thumbnail warmup, 600 ms post-delete watch unsuppress),
// and wires signals from `FolderScanner`, `AndroidMtpImporter`, and `HtmlGalleryExporter`.
AppController::AppController(DatabaseManager* db, FolderScanner* scanner,
                             ThumbnailProvider* thumbs, MediaImageProvider* mediaProvider,
                             QObject* parent)
    : QObject(parent), m_db(db), m_scanner(scanner), m_thumbs(thumbs), m_mediaProvider(mediaProvider),
      m_metadataCache(256) {
    m_metadataPool.setMaxThreadCount(2);
    m_diskOpPool.setMaxThreadCount(1);
    m_reloadPool.setMaxThreadCount(1);
    loadSettingsFromDisk();

    m_scanReloadTimer.setSingleShot(true);
    m_scanReloadTimer.setInterval(250);
    connect(&m_scanReloadTimer, &QTimer::timeout, this, &AppController::reloadLibrary);

    m_idleThumbTimer.setSingleShot(true);
    m_idleThumbTimer.setInterval(5000);
    connect(&m_idleThumbTimer, &QTimer::timeout, this, [this]() {
        if (m_db && m_thumbs) {
            m_thumbs->startIdleWarmup(m_db->getAllActiveMediaThumbTargets(), 320);
        }
    });

    m_watchUnsuppressTimer.setSingleShot(true);
    m_watchUnsuppressTimer.setInterval(600);
    connect(&m_watchUnsuppressTimer, &QTimer::timeout, this, [this]() {
        if (!hasPendingDiskOps() && m_scanner) {
            m_scanner->setWatchSuppressed(false);
        }
    });

    connect(m_scanner, &FolderScanner::scanStarted, this, [this](const QString& p) {
        m_idleThumbTimer.stop();
        m_statusText = tr("Scanning: ") + p;
        emit statusTextChanged();
    });
    connect(m_scanner, &FolderScanner::scanProgress, this,
            [this](const QString& rootPath, int processedItems, int currentFolder, int totalFolders) {
                if (totalFolders > 1) {
                    m_statusText = tr("Scanning: %1 — %2 items processed (folder %3/%4)")
                                       .arg(rootPath)
                                       .arg(processedItems)
                                       .arg(currentFolder)
                                       .arg(totalFolders);
                } else {
                    m_statusText = tr("Scanning: %1 — %2 items processed")
                                       .arg(rootPath)
                                       .arg(processedItems);
                }
                emit statusTextChanged();
            });
    connect(m_scanner, &FolderScanner::scanFinished, this, [this](int changedCount, bool deepScan) {
        const int totalIndexed = m_db ? m_db->getTotalIndexedMediaCount() : 0;
        m_statusText = tr("Scan complete (%1 total items indexed)").arg(totalIndexed);
        emit statusTextChanged();
        if (changedCount > 0 || deepScan) {
            m_scanReloadTimer.start();
        }
        m_idleThumbTimer.start();
    });

    connect(&m_androidImporter, &AndroidMtpImporter::importProgress, this,
            [this](int current, int total, int imported, int skipped, const QString& file) {
                m_androidImportProgress = (total > 0) ? (static_cast<double>(current) / total) : 0.0;
                if (total > 0) {
                    m_androidImportStatus = QString("Copying %1 of %2 (%3 imported, %4 duplicates skipped) — %5")
                                                .arg(current).arg(total).arg(imported).arg(skipped).arg(file);
                } else {
                    m_androidImportStatus = file;
                }
                emit androidImportChanged();
            });

    connect(&m_androidImporter, &AndroidMtpImporter::importFinished, this,
            [this](int imported, int skipped, const QString& destFolder, const QString& errorMessage, int failed) {
                m_androidImportRunning = false;
                m_androidImportProgress = errorMessage.isEmpty() ? 1.0 : 0.0;
                if (!errorMessage.isEmpty()) {
                    m_androidImportStatus = "Error: " + errorMessage;
                    m_statusText = tr("Android import failed: ") + errorMessage;
                } else {
                    m_androidImportStatus = QString("Import complete: %1 new file(s) copied, %2 duplicate(s) skipped.")
                                                .arg(imported).arg(skipped);
                    if (failed > 0) {
                        m_androidImportStatus += QString(" %1 file(s) could not be copied and remain on the device.")
                                                     .arg(failed);
                    }
                    m_statusText = m_androidImportStatus;
                    if (imported > 0 && !destFolder.isEmpty()) {
                        m_scanner->scanFolderAsync(destFolder, false);
                    }
                }
                emit androidImportChanged();
                emit statusTextChanged();
            });

    connect(&m_htmlExporter, &HtmlGalleryExporter::exportProgress, this,
            [this](int current, int total, const QString& status) {
                m_htmlExportProgress = (total > 0) ? (static_cast<double>(current) / total) : 0.0;
                m_htmlExportStatus = status;
                emit htmlExportChanged();
            });

    connect(&m_htmlExporter, &HtmlGalleryExporter::exportFinished, this,
            [this](bool success, const QString& outputPath, const QString& message) {
                m_htmlExportRunning = false;
                m_htmlExportProgress = success ? 1.0 : 0.0;
                m_htmlExportStatus = message;
                if (success) {
                    m_htmlExportLastPath = outputPath;
                }
                m_statusText = message;
                emit htmlExportChanged();
                emit statusTextChanged();
            });
}

AppController::~AppController() {
    shutdownBackgroundJobs();
}

// Requests every cancellation before waiting. Delete and disk move jobs are not cancelled: they must complete.
void AppController::shutdownBackgroundJobs() {
    m_shuttingDown.store(true, std::memory_order_release);
    m_collageCancelRequested.store(true);
    m_reloadGeneration.fetch_add(1, std::memory_order_acq_rel);
    m_androidImporter.cancelImport();
    m_htmlExporter.cancel();
    m_reloadPool.clear();
    m_metadataPool.clear();

    m_androidImporter.waitForFinished();
    m_htmlExporter.waitForFinished();
    m_reloadPool.waitForDone();
    m_diskOpPool.waitForDone();
    m_metadataPool.waitForDone();
    m_jobPool.waitForDone();
}

QVariantList AppController::watchedFolders() const {
    QVariantList list;
    for (const auto& f : m_db->getWatchedFolders()) {
        QVariantMap m;
        m["id"] = f.id;
        m["path"] = f.path;
        m["scanMode"] = f.scanMode;
        m["isDefaultImport"] = f.isDefaultImport;
        list.push_back(m);
    }
    return list;
}

QVariantList AppController::albums() const {
    return m_cachedAlbums;
}

QVariantList AppController::exportableCollections() const {
    return m_cachedExportableCollections;
}

QVariantList AppController::diskFolders() const {
    return m_cachedDiskFolders;
}

// Partitions `cols` into QML-ready cached lists for albums, visible disk folders (sorted case-insensitively
// by name), and non-empty exportable collections with formatted icon + count labels.
void AppController::rebuildCollectionCaches(const QVector<CollectionRecord>& cols) {
    QVector<CollectionRecord> albumCols;
    QVector<CollectionRecord> folderCols;
    QVariantList exportable;

    for (const auto& c : cols) {
        if (c.type == QLatin1String("album")) {
            albumCols.push_back(c);
        } else if (c.type == QLatin1String("folder") && !c.sourcePath.isEmpty() && !c.isHidden) {
            folderCols.push_back(c);
        }
        if (c.itemCount > 0) {
            QVariantMap m;
            m[QStringLiteral("id")] = c.id;
            m[QStringLiteral("type")] = c.type;
            m[QStringLiteral("name")] = c.name;
            m[QStringLiteral("itemCount")] = c.itemCount;
            m[QStringLiteral("label")] = (c.type == QLatin1String("album") ? QStringLiteral("🖼 ") : QStringLiteral("📁 "))
                                         + c.name + QStringLiteral(" (%1)").arg(c.itemCount);
            exportable.push_back(m);
        }
    }

    auto byNameAsc = [](const CollectionRecord& a, const CollectionRecord& b) {
        const int cmp = QString::compare(a.name, b.name, Qt::CaseInsensitive);
        return (cmp != 0) ? (cmp < 0) : (a.id < b.id);
    };
    std::sort(albumCols.begin(), albumCols.end(), byNameAsc);
    std::sort(folderCols.begin(), folderCols.end(), byNameAsc);

    QVariantList albumsList;
    albumsList.reserve(albumCols.size());
    for (const auto& c : albumCols) {
        QVariantMap m;
        m[QStringLiteral("id")] = c.id;
        m[QStringLiteral("name")] = c.name;
        m[QStringLiteral("itemCount")] = c.itemCount;
        albumsList.push_back(m);
    }

    QVariantList foldersList;
    foldersList.reserve(folderCols.size());
    for (const auto& c : folderCols) {
        QVariantMap m;
        m[QStringLiteral("id")] = c.id;
        m[QStringLiteral("name")] = c.name;
        m[QStringLiteral("sourcePath")] = QDir::cleanPath(c.sourcePath);
        m[QStringLiteral("parentPath")] = QDir::cleanPath(QFileInfo(c.sourcePath).absolutePath());
        m[QStringLiteral("itemCount")] = c.itemCount;
        foldersList.push_back(m);
    }

    m_cachedAlbums = std::move(albumsList);
    m_cachedDiskFolders = std::move(foldersList);
    m_cachedExportableCollections = std::move(exportable);
}

// Incrementally patches `itemCount` across `m_cachedAlbums`, `m_cachedDiskFolders`, and
// `m_cachedExportableCollections` (rebuilding display labels and pruning entries that drop to 0)
// so fast mutations like moves/deletes stay consistent without a full DB query.
void AppController::updateCachedCollectionCounts(const QHash<qint64, int>& affectedCounts) {
    if (affectedCounts.isEmpty()) return;

    for (int i = 0; i < m_cachedAlbums.size(); ++i) {
        QVariantMap m = m_cachedAlbums[i].toMap();
        const qint64 id = m.value(QStringLiteral("id")).toLongLong();
        auto it = affectedCounts.constFind(id);
        if (it != affectedCounts.constEnd()) {
            m[QStringLiteral("itemCount")] = it.value();
            m_cachedAlbums[i] = m;
        }
    }

    for (int i = 0; i < m_cachedDiskFolders.size(); ++i) {
        QVariantMap m = m_cachedDiskFolders[i].toMap();
        const qint64 id = m.value(QStringLiteral("id")).toLongLong();
        auto it = affectedCounts.constFind(id);
        if (it != affectedCounts.constEnd()) {
            m[QStringLiteral("itemCount")] = it.value();
            m_cachedDiskFolders[i] = m;
        }
    }

    for (int i = m_cachedExportableCollections.size() - 1; i >= 0; --i) {
        QVariantMap m = m_cachedExportableCollections[i].toMap();
        const qint64 id = m.value(QStringLiteral("id")).toLongLong();
        auto it = affectedCounts.constFind(id);
        if (it != affectedCounts.constEnd()) {
            if (it.value() <= 0) {
                m_cachedExportableCollections.removeAt(i);
            } else {
                const QString type = m.value(QStringLiteral("type")).toString();
                const QString name = m.value(QStringLiteral("name")).toString();
                m[QStringLiteral("itemCount")] = it.value();
                m[QStringLiteral("label")] = (type == QLatin1String("album") ? QStringLiteral("🖼 ") : QStringLiteral("📁 "))
                                             + name + QStringLiteral(" (%1)").arg(it.value());
                m_cachedExportableCollections[i] = m;
            }
        }
    }
}

void AppController::suppressWatchForMutation() {
    m_watchUnsuppressTimer.stop();
    if (m_scanner) {
        m_scanner->setWatchSuppressed(true);
    }
}

void AppController::scheduleWatchUnsuppress() {
    if (!hasPendingDiskOps() && m_scanner) {
        m_watchUnsuppressTimer.start();
    }
}

QString AppController::defaultImportFolder() const {
    return m_db ? m_db->getDefaultImportFolder() : QString();
}

bool AppController::defaultImportWritable() const {
    return AndroidMtpImporter::isDirectoryWritable(defaultImportFolder());
}

void AppController::setSearchFilter(const QString& f) {
    if (m_searchFilter != f) {
        m_searchFilter = f;
        emit filterChanged();
        reloadLibrary();
    }
}

void AppController::setStarredOnly(bool s) {
    if (m_starredOnly != s) {
        m_starredOnly = s;
        emit filterChanged();
        reloadLibrary();
    }
}

void AppController::setVideosOnly(bool v) {
    if (m_videosOnly != v) {
        m_videosOnly = v;
        emit filterChanged();
        reloadLibrary();
    }
}

void AppController::setGeotaggedOnly(bool g) {
    if (m_geotaggedOnly != g) {
        m_geotaggedOnly = g;
        emit filterChanged();
        reloadLibrary();
    }
}

void AppController::setShowHidden(bool h) {
    if (m_showHidden != h) {
        m_showHidden = h;
        m_uiSettings["showHidden"] = h;
        writeSettingsToDisk();
        emit filterChanged();
        reloadLibrary();
    }
}

void AppController::setCollectionSortMode(int mode) {
    if (m_collectionSortMode != mode) {
        m_collectionSortMode = mode;
        m_uiSettings["collectionSortMode"] = mode;
        writeSettingsToDisk();
        emit sortChanged();
        reloadLibrary();
    }
}

void AppController::setCollectionSortReversed(bool rev) {
    if (m_collectionSortReversed != rev) {
        m_collectionSortReversed = rev;
        m_uiSettings["collectionSortReversed"] = rev;
        writeSettingsToDisk();
        emit sortChanged();
        reloadLibrary();
    }
}

void AppController::setGroupByYear(bool group) {
    if (m_groupByYear != group) {
        m_groupByYear = group;
        m_uiSettings["groupByYear"] = group;
        writeSettingsToDisk();
        emit sortChanged();
        reloadLibrary();
    }
}

void AppController::setMediaSortMode(int mode) {
    if (m_mediaSortMode != mode) {
        m_mediaSortMode = mode;
        m_uiSettings["mediaSortMode"] = mode;
        writeSettingsToDisk();
        emit sortChanged();
        reloadLibrary();
    }
}

void AppController::setMediaSortReversed(bool rev) {
    if (m_mediaSortReversed != rev) {
        m_mediaSortReversed = rev;
        m_uiSettings["mediaSortReversed"] = rev;
        writeSettingsToDisk();
        emit sortChanged();
        reloadLibrary();
    }
}

void AppController::setUiFontScale(double scale) {
    scale = qBound(0.85, scale, 1.6);
    if (!qFuzzyCompare(m_uiFontScale, scale)) {
        m_uiFontScale = scale;
        emit uiFontScaleChanged();
    }
}

void AppController::addWatchedFolder(const QUrl& folderUrl, int scanMode) {
    QString localPath = folderUrl.toLocalFile();
    if (localPath.isEmpty()) return;
    m_db->upsertWatchedFolder(localPath, scanMode);
    emit watchedFoldersChanged();
    if (scanMode > 0) {
        m_scanner->scanFolderAsync(localPath, scanMode == 2);
    }
}

void AppController::updateWatchedFolderMode(const QString& path, int scanMode) {
    m_db->upsertWatchedFolder(path, scanMode);
    emit watchedFoldersChanged();
    m_scanner->refreshWatchers();
    if (scanMode > 0) {
        m_scanner->scanFolderAsync(path, false);
    }
}

void AppController::removeWatchedFolder(qint64 id) {
    m_db->removeWatchedFolder(id);
    emit watchedFoldersChanged();
    m_scanner->refreshWatchers();
}

void AppController::relocateWatchedFolder(const QString& oldPath, const QUrl& newFolderUrl) {
    QString newPath = newFolderUrl.toLocalFile();
    if (newPath.isEmpty()) return;
    int moved = m_db->relocateWatchedFolder(oldPath, newPath);
    if (moved >= 0) {
        m_statusText = tr("Relocated %1 item(s) from %2 to %3 (metadata preserved)")
                           .arg(moved)
                           .arg(QDir::toNativeSeparators(oldPath), QDir::toNativeSeparators(newPath));
        emit statusTextChanged();
        emit watchedFoldersChanged();
        m_scanner->refreshWatchers();
        reloadLibrary();
    } else {
        m_statusText = tr("Failed to relocate folder (destination may already exist in library)");
        emit statusTextChanged();
    }
}

void AppController::setDefaultImportFolder(qint64 id) {
    if (m_db->setDefaultImportFolder(id)) {
        emit watchedFoldersChanged();
    }
}

void AppController::rescanAll() {
    m_scanner->scanAllWatchedFolders(true);
}

void AppController::refreshAndroidDevices() {
    m_androidDevices = AndroidMtpImporter::detectDevices();
    emit androidDevicesChanged();
}

// Checks whether a sanitized Android import folder name collides with either:
// 1. An existing directory under `defaultImportFolder()` (using both direct and case-insensitive checks), or
// 2. Any existing album/folder collection name already stored in SQLite.
bool AppController::importAlbumNameExists(const QString& albumFolderName) const {
    QString cleanAlbum = albumFolderName.trimmed();
    cleanAlbum.replace('/', '_').replace('\\', '_').replace(':', '_');
    if (cleanAlbum.isEmpty()) return false;

    const QString targetRoot = defaultImportFolder();
    if (!targetRoot.isEmpty()) {
        QDir rootDir(targetRoot);
        if (rootDir.exists(cleanAlbum)) {
            return true;
        }
        // Case-insensitive directory check on case-sensitive filesystems as well
        for (const QString& entry : rootDir.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            if (entry.compare(cleanAlbum, Qt::CaseInsensitive) == 0) {
                return true;
            }
        }
    }

    if (m_db) {
        const auto cols = m_db->getCollections(true, 3, false);
        for (const auto& c : cols) {
            if (c.name.compare(albumFolderName.trimmed(), Qt::CaseInsensitive) == 0 ||
                c.name.compare(cleanAlbum, Qt::CaseInsensitive) == 0) {
                return true;
            }
        }
    }

    return false;
}

// Validates preconditions (no import in flight, writable default import folder, unique album name)
// and launches asynchronous MTP transfer via `m_androidImporter`.
void AppController::startAndroidImport(const QString& deviceId, const QString& albumFolderName, bool excludeDuplicates, bool deleteAfterImport) {
    if (m_androidImportRunning) return;
    QString targetRoot = defaultImportFolder();
    if (targetRoot.isEmpty() || !AndroidMtpImporter::isDirectoryWritable(targetRoot)) {
        m_androidImportStatus = "Please configure a writable Default Import Target in Folder Manager first.";
        emit androidImportChanged();
        return;
    }
    if (importAlbumNameExists(albumFolderName)) {
        m_androidImportStatus = "An album or folder with that name already exists. Please choose a different name.";
        emit androidImportChanged();
        return;
    }
    m_androidImportRunning = true;
    m_androidImportProgress = 0.0;
    m_androidImportStatus = "Connecting to Android device...";
    emit androidImportChanged();

    m_androidImporter.startImportAsync(deviceId, targetRoot, albumFolderName, excludeDuplicates, deleteAfterImport, m_db);
}

void AppController::cancelAndroidImport() {
    if (m_androidImportRunning) {
        m_androidImporter.cancelImport();
        m_androidImportStatus = "Canceling import...";
        emit androidImportChanged();
    }
}

void AppController::createAlbum(const QString& name) {
    if (name.trimmed().isEmpty()) return;
    m_db->createAlbum(name.trimmed());
    reloadLibrary();
}

void AppController::createAlbumFromSelection(const QString& name) {
    QString trimmed = name.trimmed();
    if (trimmed.isEmpty()) return;
    qint64 albumId = m_db->createAlbum(trimmed);
    if (albumId < 0) return;

    QVector<qint64> ids;
    ids.reserve(m_selectionTray.size());
    for (const auto& v : m_selectionTray) {
        const qint64 mediaId = v.toMap()["id"].toLongLong();
        if (mediaId > 0) ids.push_back(mediaId);
    }
    const int linked = qMax(0, m_db->addMediaListToCollection(albumId, ids));
    m_statusText = tr("Created album \"%1\" with %2 item(s)").arg(trimmed).arg(linked);
    emit statusTextChanged();
    reloadLibrary();
}

namespace {
bool isValidSingleFolderName(const QString& name);

// Windows silently drops a trailing '.'; parts of the app treat '\' as a separator everywhere.
bool isValidFolderRenameTarget(const QString& name) {
#ifdef Q_OS_WIN
    return isValidSingleFolderName(name) && !name.endsWith(QLatin1Char('.'));
#else
    return !name.isEmpty() && name != QLatin1String(".") && name != QLatin1String("..") &&
           !name.contains(QLatin1Char('/')) && !name.contains(QLatin1Char('\\')) && !name.contains(QChar(0));
#endif
}
}

// Renames an album in SQLite or a disk folder both on disk and in SQLite:
// 1. For folder collections whose target path changed, checks for destination collisions, suppresses
//    watchers and calls `unwatchTree` to release directory handles, and renames the directory on disk
//    (restoring watchers on failure).
// 2. Updates the collection name/path in SQLite, refreshes watchers, and reloads the library.
// 3. If the SQLite update fails after the directory was renamed, renames the directory back.
void AppController::renameCollection(qint64 collectionId, const QString& collectionType, const QString& sourcePath, const QString& newName) {
    QString trimmed = newName.trimmed();
    if (trimmed.isEmpty() || collectionId <= 0) return;

    const QString oldPath = QDir::cleanPath(sourcePath);
    QString newSourcePath;
    bool caseOnlyRename = false;
    bool watchersSuppressed = false;
    auto restoreWatchers = [&]() {
        if (m_scanner && watchersSuppressed) {
            m_scanner->refreshWatchers();
            m_scanner->setWatchSuppressed(false);
            watchersSuppressed = false;
        }
    };

    if (collectionType == "folder" && !sourcePath.isEmpty()) {
        if (!isValidFolderRenameTarget(trimmed)) {
            m_statusText = tr("Invalid folder name or parent directory.");
            emit statusTextChanged();
            return;
        }
        QFileInfo fi(sourcePath);
        QDir parentDir = fi.dir();
        QString targetPath = QDir::cleanPath(parentDir.absoluteFilePath(trimmed));
        if (targetPath != oldPath) {
#ifdef Q_OS_WIN
            caseOnlyRename = (oldPath.compare(targetPath, Qt::CaseInsensitive) == 0);
#endif
            if (!caseOnlyRename && QFileInfo::exists(targetPath)) {
                m_statusText = tr("Cannot rename folder: destination already exists");
                emit statusTextChanged();
                return;
            }
            if (m_scanner) {
                m_scanner->setWatchSuppressed(true);
                m_scanner->unwatchTree(sourcePath);
                watchersSuppressed = true;
            }
            if (!parentDir.rename(fi.fileName(), trimmed)) {
                restoreWatchers();
                m_statusText = tr("Failed to rename folder on disk (check permissions or open files)");
                emit statusTextChanged();
                return;
            }
            newSourcePath = targetPath;
        }
    }

    if (m_db->renameCollection(collectionId, trimmed, newSourcePath)) {
        m_statusText = tr("Renamed to \"%1\"").arg(trimmed);
        emit statusTextChanged();
        emit watchedFoldersChanged();
        if (m_scanner) {
            m_scanner->refreshWatchers();
            if (watchersSuppressed) m_scanner->setWatchSuppressed(false);
        }
        reloadLibrary();
    } else if (!newSourcePath.isEmpty()) {
        const bool restored = (caseOnlyRename || !QFileInfo::exists(oldPath)) && QDir().rename(newSourcePath, oldPath);
        restoreWatchers();
        m_statusText = restored
            ? tr("Failed to update the library database; the folder was not renamed")
            : tr("Failed to update the library database and could not undo the rename on disk: the folder is now \"%1\". Rescan to update the library.")
                  .arg(QDir::toNativeSeparators(newSourcePath));
        emit statusTextChanged();
    } else {
        restoreWatchers();
        m_statusText = tr("Failed to update collection name in database");
        emit statusTextChanged();
    }
}

void AppController::deleteAlbum(qint64 albumId, const QString& albumName) {
    if (albumId <= 0 || !m_db) return;
    if (m_db->deleteAlbum(albumId)) {
        m_statusText = tr("Deleted album \"%1\"").arg(albumName);
        emit statusTextChanged();
        reloadLibrary();
    } else {
        m_statusText = tr("Failed to delete album");
        emit statusTextChanged();
    }
}

void AppController::openCollectionOnDisk(const QString& sourcePath) {
    if (sourcePath.isEmpty()) return;
#ifdef Q_OS_WIN
    QProcess::startDetached("explorer.exe", {QDir::toNativeSeparators(sourcePath)});
#else
    QDesktopServices::openUrl(QUrl::fromLocalFile(sourcePath));
#endif
}

void AppController::updateCollectionDescription(qint64 collectionId, const QString& desc) {
    if (collectionId <= 0 || !m_db) return;
    QString clean = desc.trimmed();
    if (clean.size() > 256) {
        clean = clean.left(256);
    }
    if (m_db->updateCollectionDescription(collectionId, clean)) {
        m_statusText = clean.isEmpty()
            ? tr("Cleared collection description")
            : tr("Updated collection description");
        emit statusTextChanged();
        reloadLibrary();
    } else {
        m_statusText = tr("Failed to update collection description");
        emit statusTextChanged();
    }
}

void AppController::setCollectionDate(qint64 collectionId, bool automatic, qint64 customDateEpoch) {
    if (collectionId <= 0 || !m_db) return;
    if (m_db->setCollectionCustomDate(collectionId, !automatic, customDateEpoch)) {
        if (automatic) {
            m_statusText = tr("Collection date reset to automatic");
        } else {
            const QString formatted = QDateTime::fromSecsSinceEpoch(customDateEpoch).date().toString("dd MMM yyyy");
            m_statusText = tr("Collection date set to %1").arg(formatted);
        }
        emit statusTextChanged();
        reloadLibrary();
    } else {
        m_statusText = tr("Failed to update collection date");
        emit statusTextChanged();
    }
}

void AppController::setCollectionSort(qint64 collectionId, int sortMode, bool sortDesc) {
    m_db->updateCollectionSort(collectionId, sortMode, sortDesc);
    reloadLibrary();
}

void AppController::addMediaToAlbum(qint64 albumId, qint64 mediaId) {
    m_db->addMediaToCollection(albumId, mediaId);
    reloadLibrary();
}

void AppController::addMediaListToAlbum(qint64 albumId, const QVariantList& mediaIds) {
    if (albumId <= 0 || mediaIds.isEmpty()) return;
    QVector<qint64> ids;
    ids.reserve(mediaIds.size());
    for (const auto& v : mediaIds) {
        const qint64 id = v.toLongLong();
        if (id > 0) ids.push_back(id);
    }
    const int added = m_db->addMediaListToCollection(albumId, ids);
    if (added < 0) {
        m_statusText = tr("Failed to add items to album");
        emit statusTextChanged();
        return;
    }
    m_statusText = tr("Added %1 item(s) to album").arg(added);
    emit statusTextChanged();
    reloadLibrary();
}

void AppController::addTrayToAlbum(qint64 albumId) {
    if (albumId <= 0 || m_selectionTray.isEmpty()) return;
    QVector<qint64> ids;
    ids.reserve(m_selectionTray.size());
    for (const auto& v : m_selectionTray) {
        const qint64 id = v.toMap().value("id").toLongLong();
        if (id > 0) ids.push_back(id);
    }
    const int added = m_db->addMediaListToCollection(albumId, ids);
    if (added < 0) {
        m_statusText = tr("Failed to add tray items to album");
        emit statusTextChanged();
        return;
    }
    m_statusText = tr("Added %1 tray item(s) to album").arg(added);
    emit statusTextChanged();
    reloadLibrary();
}

void AppController::removeMediaListFromAlbum(qint64 albumId, const QVariantList& mediaIds) {
    if (albumId <= 0 || mediaIds.isEmpty()) return;
    QVector<qint64> ids;
    ids.reserve(mediaIds.size());
    for (const auto& v : mediaIds) {
        const qint64 id = v.toLongLong();
        if (id > 0) ids.push_back(id);
    }
    const int removed = m_db->removeMediaListFromCollection(albumId, ids);
    if (removed < 0) {
        m_statusText = tr("Failed to remove items from album");
        emit statusTextChanged();
        return;
    }
    m_statusText = tr("Removed %1 item(s) from album").arg(removed);
    emit statusTextChanged();
    reloadLibrary();
}

void AppController::rotateMedia(qint64 mediaId, int deltaDegrees) {
    auto rec = m_db->getMediaById(mediaId);
    const int nextRot = (((rec.rotation + deltaDegrees) % 360) + 360) % 360;
    m_db->setMediaRotation(mediaId, nextRot);
    m_galleryModel.updateMediaProperty(mediaId, "rotation", nextRot);
    m_mapClusterModel.updateMediaProperty(mediaId, "rotation", nextRot);
}

void AppController::rotateMediaList(const QVariantList& mediaIds, int deltaDegrees) {
    if (mediaIds.isEmpty()) return;
    QVector<qint64> ids;
    ids.reserve(mediaIds.size());
    for (const auto& v : mediaIds) {
        const qint64 id = v.toLongLong();
        if (id > 0) ids.push_back(id);
    }
    if (ids.isEmpty()) return;

    const QHash<qint64, int> updated = m_db->rotateMediaBatch(ids, deltaDegrees);
    if (updated.isEmpty()) return;

    QHash<qint64, QVariant> propValues;
    propValues.reserve(updated.size());
    for (auto it = updated.cbegin(); it != updated.cend(); ++it) {
        propValues.insert(it.key(), it.value());
    }
    m_galleryModel.updateMediaProperties(propValues, QStringLiteral("rotation"));
    m_mapClusterModel.updateMediaProperties(propValues, QStringLiteral("rotation"));
}

void AppController::toggleStar(qint64 mediaId, bool currentStarred) {
    const bool nextStarred = !currentStarred;
    m_db->setMediaStarred(mediaId, nextStarred);
    if (m_starredOnly && !nextStarred) {
        auto affected = m_galleryModel.removeMediaById(mediaId);
        for (auto it = affected.cbegin(); it != affected.cend(); ++it) {
            m_collectionModel.updateCollectionItemCount(it.key(), it.value());
        }
        m_mapClusterModel.removeMediaByIds({mediaId});
    } else {
        m_galleryModel.updateMediaProperty(mediaId, "isStarred", nextStarred);
        m_mapClusterModel.updateMediaProperty(mediaId, "isStarred", nextStarred);
    }
}

void AppController::toggleStarList(const QVariantList& items) {
    if (items.isEmpty()) return;
    QVector<QPair<qint64, bool>> dbUpdates;
    dbUpdates.reserve(items.size());
    QSet<qint64> unstarredIds;
    QHash<qint64, QVariant> propValues;
    for (const auto& v : items) {
        const QVariantMap m = v.toMap();
        const qint64 id = m.value(QStringLiteral("id")).toLongLong();
        if (id <= 0) continue;
        const bool nextStarred = !m.value(QStringLiteral("isStarred")).toBool();
        dbUpdates.push_back({id, nextStarred});
        if (m_starredOnly && !nextStarred) {
            unstarredIds.insert(id);
        } else {
            propValues.insert(id, nextStarred);
        }
    }
    if (dbUpdates.isEmpty()) return;
    if (!m_db->setMediaStarredBatch(dbUpdates)) return;

    if (!unstarredIds.isEmpty()) {
        auto affected = m_galleryModel.removeMediaByIds(unstarredIds);
        for (auto it = affected.cbegin(); it != affected.cend(); ++it) {
            m_collectionModel.updateCollectionItemCount(it.key(), it.value());
        }
        m_mapClusterModel.removeMediaByIds(unstarredIds);
    }
    if (!propValues.isEmpty()) {
        m_galleryModel.updateMediaProperties(propValues, QStringLiteral("isStarred"));
        m_mapClusterModel.updateMediaProperties(propValues, QStringLiteral("isStarred"));
    }
}

void AppController::hideMedia(qint64 mediaId, bool hidden) {
    m_db->setMediaHidden(mediaId, hidden);
    if (hidden && !m_showHidden) {
        auto affected = m_galleryModel.removeMediaById(mediaId);
        for (auto it = affected.cbegin(); it != affected.cend(); ++it) {
            m_collectionModel.updateCollectionItemCount(it.key(), it.value());
        }
        m_mapClusterModel.removeMediaByIds({mediaId});
    } else {
        m_galleryModel.updateMediaProperty(mediaId, "isHidden", hidden);
        m_mapClusterModel.updateMediaProperty(mediaId, "isHidden", hidden);
    }
}

void AppController::hideMediaList(const QVariantList& mediaIds, bool hidden) {
    if (mediaIds.isEmpty()) return;
    QVector<qint64> ids;
    QSet<qint64> idSet;
    ids.reserve(mediaIds.size());
    idSet.reserve(mediaIds.size());
    for (const auto& v : mediaIds) {
        const qint64 id = v.toLongLong();
        if (id > 0 && !idSet.contains(id)) {
            ids.push_back(id);
            idSet.insert(id);
        }
    }
    if (ids.isEmpty()) return;
    if (!m_db->setMediaHiddenBatch(ids, hidden)) return;

    if (hidden && !m_showHidden) {
        auto affected = m_galleryModel.removeMediaByIds(idSet);
        for (auto it = affected.cbegin(); it != affected.cend(); ++it) {
            m_collectionModel.updateCollectionItemCount(it.key(), it.value());
        }
        m_mapClusterModel.removeMediaByIds(idSet);
    } else {
        QHash<qint64, QVariant> propValues;
        propValues.reserve(ids.size());
        for (qint64 id : ids) {
            propValues.insert(id, hidden);
        }
        m_galleryModel.updateMediaProperties(propValues, QStringLiteral("isHidden"));
        m_mapClusterModel.updateMediaProperties(propValues, QStringLiteral("isHidden"));
    }
}

void AppController::setCollectionHidden(qint64 collectionId, bool hidden) {
    if (collectionId <= 0) return;
    if (!m_db->setCollectionHidden(collectionId, hidden)) return;
    reloadLibrary();
}

void AppController::saveEditStack(qint64 mediaId, const QString& editJson) {
    m_db->setMediaEditStack(mediaId, editJson);
    m_galleryModel.updateMediaProperty(mediaId, "editStackJson", editJson);
    m_mapClusterModel.updateMediaProperty(mediaId, "editStackJson", editJson);
}

// Opens the OS file manager with `fullPath` highlighted/selected:
// - Windows: invokes `SHOpenFolderAndSelectItems` (falling back to `explorer.exe /select,`).
// - macOS: invokes `open -R`.
// - Linux: calls D-Bus `org.freedesktop.FileManager1.ShowItems`, falling back to opening the parent folder.
void AppController::locateOnDisk(const QString& fullPath) {
    if (fullPath.isEmpty()) return;
#ifdef Q_OS_WIN
    const QString native = QDir::toNativeSeparators(fullPath);
    PIDLIST_ABSOLUTE pidl = ILCreateFromPathW(reinterpret_cast<LPCWSTR>(native.utf16()));
    if (pidl) {
        const HRESULT hr = SHOpenFolderAndSelectItems(pidl, 0, nullptr, 0);
        ILFree(pidl);
        if (SUCCEEDED(hr)) return;
    }
    QProcess::startDetached("explorer.exe", {QStringLiteral("/select,") + native});
#elif defined(Q_OS_MACOS)
    QProcess::startDetached("open", {"-R", fullPath});
#else
    // Linux: ask the desktop file manager (Nautilus, Dolphin, Thunar, Nemo, etc.) to highlight the exact file
    QString uri = QUrl::fromLocalFile(fullPath).toString();
    uri.replace('\'', "\\'");
    const int rc = QProcess::execute("gdbus", {
        "call", "--session",
        "--dest", "org.freedesktop.FileManager1",
        "--object-path", "/org/freedesktop/FileManager1",
        "--method", "org.freedesktop.FileManager1.ShowItems",
        QString("['%1']").arg(uri), ""
    });
    if (rc != 0) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(fullPath).absolutePath()));
    }
#endif
}

void AppController::openInExternalPlayer(const QString& fullPath) {
    QDesktopServices::openUrl(QUrl::fromLocalFile(fullPath));
}

// Three-tier non-blocking metadata lookup for the info panel / viewer:
// 1. L1 in-memory LRU cache (`m_metadataCache`): returns immediately on hit.
// 2. L2 SQLite DB record (`metadata_json` + typed columns): builds metadata with zero disk I/O via
//    `MediaMetadataReader::buildMetadataFromCache`; promotes to L1 and returns if `_v` marks it complete.
// 3. Cache miss (e.g. first view of a video or legacy row): returns the DB-derived baseline immediately
//    and schedules a deduplicated background `MediaMetadataReader::readMetadata` job on `m_metadataPool`
//    that persists results to SQLite, updates L1, and emits `mediaMetadataReady`.
QVariantMap AppController::getMediaMetadata(const QString& fullPath, int mediaType) {
    if (fullPath.isEmpty()) return {};
    const QString cacheKey = QDir::cleanPath(fullPath);

    // 1. Fast path: L1 in-memory LRU cache hit (0ms)
    {
        QMutexLocker lock(&m_metadataMutex);
        if (QVariantMap* cached = m_metadataCache.object(cacheKey)) {
            return *cached;
        }
    }

    // 2. Fast path: L2 SQLite DB record + persisted metadata_json (0 disk I/O, 0 ffprobe)
    const MediaRecord rec = m_db ? m_db->getMediaByPath(cacheKey) : MediaRecord{};
    const int effectiveType = (rec.id > 0) ? rec.mediaType : mediaType;
    bool isComplete = false;
    QVariantMap baseline = MediaMetadataReader::buildMetadataFromCache(
        fullPath, effectiveType, rec.fileSize, rec.fileMtime,
        rec.width, rec.height, rec.dateTaken, rec.hasGps,
        rec.metadataJson, &isComplete, rec.gpsLat, rec.gpsLon);

    if (isComplete) {
        QMutexLocker lock(&m_metadataMutex);
        m_metadataCache.insert(cacheKey, new QVariantMap(baseline), 1);
        return baseline;
    }

    // 3. Cache miss (e.g. first-ever view of a video or pre-migration item):
    //    return instant DB-derived baseline now and extract/persist full metadata off the GUI thread.
    bool shouldSchedule = false;
    {
        QMutexLocker lock(&m_metadataMutex);
        if (!m_metadataInFlight.contains(cacheKey)) {
            m_metadataInFlight.insert(cacheKey);
            shouldSchedule = true;
        }
    }

    if (shouldSchedule && !m_shuttingDown.load(std::memory_order_acquire)) {
        DatabaseManager* db = m_db;
        const qint64 mediaId = rec.id;
        m_metadataPool.start([this, db, mediaId, fullPath, cacheKey, effectiveType]() {
            if (m_shuttingDown.load(std::memory_order_acquire)) {
                QMutexLocker lock(&m_metadataMutex);
                m_metadataInFlight.remove(cacheKey);
                return;
            }

            const QVariantMap fullMeta = MediaMetadataReader::readMetadata(fullPath, effectiveType);
            if (!m_shuttingDown.load(std::memory_order_acquire)) {
                if (db && mediaId > 0) {
                    const bool metaHasGps = fullMeta.value("hasGps", false).toBool();
                    const double metaLat = fullMeta.value("gpsLat", 0.0).toDouble();
                    const double metaLon = fullMeta.value("gpsLon", 0.0).toDouble();
                    db->setMediaMetadataAndGps(mediaId,
                                               MediaMetadataReader::serializeMetadataJson(fullMeta),
                                               metaHasGps, metaLat, metaLon);
                }
                {
                    QMutexLocker lock(&m_metadataMutex);
                    m_metadataCache.insert(cacheKey, new QVariantMap(fullMeta), 1);
                    m_metadataInFlight.remove(cacheKey);
                }
                QMetaObject::invokeMethod(this, [this, fullPath, fullMeta]() {
                    emit mediaMetadataReady(fullPath, fullMeta);
                }, Qt::QueuedConnection);
            } else {
                QMutexLocker lock(&m_metadataMutex);
                m_metadataInFlight.remove(cacheKey);
            }
        });
    }

    return baseline;
}

void AppController::deleteFromDisk(qint64 mediaId, const QString& fullPath) {
    QVariantMap item;
    item["id"] = mediaId;
    item["fullPath"] = fullPath;
    deleteItemsFromDisk({item});
}

// Optimistic-UI asynchronous batch deletion (moves files to OS Trash / Recycle Bin):
// 1. Deduplicates target IDs, increments `m_pendingDeletes`, and suppresses filesystem watchers.
// 2. Immediately removes targets from `m_selectionTray`, `m_galleryModel`, `m_collectionModel`,
//    cached collection counts, and `m_mapClusterModel` so the UI responds in <5 ms.
// 3. Performs `QFile::moveToTrash` and `DatabaseManager::deleteMediaRecord` off the GUI thread,
//    scheduling watch unsuppression when the last batch finishes and reloading only if any file failed.
void AppController::deleteItemsFromDisk(const QVariantList& items) {
    if (items.isEmpty()) return;

    struct DeleteTarget {
        qint64 id = 0;
        QString fullPath;
        QString fileName;
    };

    QVector<DeleteTarget> targets;
    targets.reserve(items.size());
    QSet<qint64> targetIds;
    for (const auto& v : items) {
        const QVariantMap m = v.toMap();
        const qint64 id = m.value("id").toLongLong();
        const QString fullPath = m.value("fullPath").toString();
        if (id <= 0 || fullPath.isEmpty() || targetIds.contains(id)) continue;
        targetIds.insert(id);
        targets.push_back({id, fullPath, QFileInfo(fullPath).fileName()});
    }
    if (targets.isEmpty()) return;

    // 1. Suppress watcher so deleting files doesn't trigger a competing rescan
    ++m_pendingDeletes;
    suppressWatchForMutation();

    // 2. Optimistically remove from selection tray, gallery model, and collection counts immediately (<5ms)
    bool trayChanged = false;
    for (int i = m_selectionTray.size() - 1; i >= 0; --i) {
        if (targetIds.contains(m_selectionTray[i].toMap().value("id").toLongLong())) {
            m_selectionTray.removeAt(i);
            trayChanged = true;
        }
    }
    if (trayChanged) emit selectionTrayChanged();

    const auto affectedCollections = m_galleryModel.removeMediaByIds(targetIds);
    for (auto it = affectedCollections.cbegin(); it != affectedCollections.cend(); ++it) {
        m_collectionModel.updateCollectionItemCount(it.key(), it.value());
    }
    updateCachedCollectionCounts(affectedCollections);
    m_mapClusterModel.removeMediaByIds(targetIds);

    const int total = targets.size();
    const QString singleName = targets.first().fileName;
    m_statusText = (total == 1)
        ? tr("Moved \"%1\" to Recycle Bin / Trash.").arg(singleName)
        : tr("Moved %1 item(s) to Recycle Bin / Trash.").arg(total);
    emit statusTextChanged();

    // 3. Perform slow OS Recycle Bin + SQLite deletion off the GUI thread
    DatabaseManager* db = m_db;
    (void)QtConcurrent::run(&m_jobPool, [this, db, targets, total, singleName]() {
        QStringList failedNames;
        for (const auto& t : targets) {
            bool trashedOk = true;
            if (QFileInfo::exists(t.fullPath)) {
                trashedOk = QFile::moveToTrash(t.fullPath);
            }
            if (trashedOk) {
                if (db) db->deleteMediaRecord(t.id);
            } else {
                failedNames.push_back(t.fileName);
            }
        }

        QMetaObject::invokeMethod(this, [this, failedNames, total, singleName]() {
            if (m_pendingDeletes > 0) --m_pendingDeletes;
            if (m_pendingDeletes == 0) {
                scheduleWatchUnsuppress();
            }

            if (!failedNames.isEmpty()) {
                m_statusText = (failedNames.size() == 1)
                    ? tr("Could not move \"%1\" to Recycle Bin / Trash.").arg(failedNames.first())
                    : tr("Could not move %1 of %2 item(s) to Recycle Bin / Trash.")
                          .arg(failedNames.size()).arg(total);
                emit statusTextChanged();
                reloadLibrary();
            } else {
                emit albumsChanged();
            }
        }, Qt::QueuedConnection);
    });
}

namespace {
bool isValidSingleFolderName(const QString& name) {
    if (name.isEmpty() || name == "." || name == "..") return false;
    static const QString invalidChars = QStringLiteral("/\\:*?\"<>|");
    for (QChar ch : name) {
        if (invalidChars.contains(ch)) return false;
    }
    return true;
}

// Returns a non-colliding destination path inside `destDirPath`, appending " (2)", " (3)", ...
// before the file extension if `desiredFilename` already exists.
QString uniqueDestFilePath(const QString& destDirPath, const QString& desiredFilename) {
    QDir destDir(destDirPath);
    QString candidate = QDir::cleanPath(destDir.absoluteFilePath(desiredFilename));
    if (!QFileInfo::exists(candidate)) {
        return candidate;
    }
    QFileInfo fi(desiredFilename);
    QString base = fi.completeBaseName();
    QString ext = fi.suffix();
    for (int i = 2; i < 10000; ++i) {
        QString nextName = ext.isEmpty()
            ? QString("%1 (%2)").arg(base).arg(i)
            : QString("%1 (%2).%3").arg(base).arg(i).arg(ext);
        QString nextPath = QDir::cleanPath(destDir.absoluteFilePath(nextName));
        if (!QFileInfo::exists(nextPath)) {
            return nextPath;
        }
    }
    return candidate;
}

// Moves `srcPath` to `dstPath` safely: attempts an atomic same-volume `QFile::rename`, and falls back
// to copy + byte-size verification + source deletion across volumes (cleaning up `dstPath` on any failure).
bool moveFileSafely(const QString& srcPath, const QString& dstPath) {
    if (QDir::cleanPath(srcPath) == QDir::cleanPath(dstPath)) return true;
    if (QFile::rename(srcPath, dstPath)) {
        return true;
    }
    // Cross-volume fallback: copy, verify size, then remove original
    const qint64 srcSize = QFileInfo(srcPath).size();
    if (!QFile::copy(srcPath, dstPath)) {
        return false;
    }
    if (QFileInfo(dstPath).size() != srcSize) {
        QFile::remove(dstPath);
        return false;
    }
    if (!QFile::remove(srcPath)) {
        QFile::remove(dstPath);
        return false;
    }
    return true;
}

QString dateBucketName(qint64 dateTaken, qint64 fileMtime, const QString& granularity) {
    qint64 ts = dateTaken > 0 ? dateTaken : fileMtime;
    if (ts <= 0) return QStringLiteral("Undated");
    QDateTime dt = QDateTime::fromSecsSinceEpoch(ts);
    if (!dt.isValid()) return QStringLiteral("Undated");
    if (granularity == QLatin1String("year")) {
        return dt.toString(QStringLiteral("yyyy"));
    }
    if (granularity == QLatin1String("day")) {
        return dt.toString(QStringLiteral("yyyy-MM-dd"));
    }
    return dt.toString(QStringLiteral("yyyy-MM"));
}
} // namespace

void AppController::recordRecentMoveFolder(const QString& folderPath) {
    QString clean = QDir::cleanPath(folderPath);
    if (clean.isEmpty()) return;
    m_recentMoveFolders.removeAll(clean);
    m_recentMoveFolders.prepend(clean);
    while (m_recentMoveFolders.size() > 8) {
        m_recentMoveFolders.removeLast();
    }
    m_uiSettings["recentMoveFolders"] = m_recentMoveFolders;
    writeSettingsToDisk();
}

QString AppController::parentDirectoryOf(const QString& path) const {
    if (path.isEmpty()) return {};
    return QDir::cleanPath(QFileInfo(path).absolutePath());
}

// Moves a batch of media items to `destFolderPath` on disk and in SQLite asynchronously with full undo support:
// 1. Validates/optionally creates `destFolderPath` synchronously on the GUI thread and increments `m_pendingMoves`.
// 2. Runs DB lookup, `moveFileSafely`, and DB updates (rolling back disk moves on DB failure) on `m_diskOpPool`.
// 3. Posts completion back to the GUI thread to sync `m_selectionTray`, undo history, watchers, and gallery models.
QVariantMap AppController::moveMediaToFolder(const QVariantList& mediaIds, const QString& destFolderPath, bool createIfMissing) {
    QVariantMap result;
    result["moved"] = 0;
    result["queued"] = 0;
    result["skipped"] = 0;
    result["failed"] = 0;
    result["async"] = false;
    result["destFolder"] = QString();
    result["destCollectionId"] = qint64(0);

    QString destClean = QDir::cleanPath(destFolderPath.trimmed());
    if (mediaIds.isEmpty() || destClean.isEmpty() || !m_db) return result;

    QVector<qint64> ids;
    QSet<qint64> seenIds;
    ids.reserve(mediaIds.size());
    for (const auto& v : mediaIds) {
        const qint64 id = v.toLongLong();
        if (id > 0 && !seenIds.contains(id)) {
            seenIds.insert(id);
            ids.push_back(id);
        }
    }
    if (ids.isEmpty()) return result;

    bool createdNewDir = false;
    QDir destDir(destClean);
    if (!destDir.exists()) {
        if (!createIfMissing || !QDir().mkpath(destClean)) {
            m_statusText = tr("Destination folder does not exist or could not be created.");
            emit statusTextChanged();
            result["error"] = m_statusText;
            return result;
        }
        createdNewDir = true;
    }

    const QString destDirName = destDir.dirName();
    ++m_pendingMoves;
    suppressWatchForMutation();

    m_statusText = tr("Moving %1 item(s) to \"%2\"...").arg(ids.size()).arg(destDirName);
    emit statusTextChanged();

    DatabaseManager* db = m_db;
    m_diskOpPool.start([this, db, ids, destClean, destDirName, createdNewDir]() {
        qint64 destColId = db->upsertFolderCollection(destClean, destDirName, QDateTime::currentSecsSinceEpoch());
        QVector<MoveUndoEntry> batch;
        QHash<qint64, MediaRecord> movedRecords;
        int moved = 0;
        int skipped = 0;
        int failed = 0;
        QString dbErr;

        if (destColId <= 0) {
            dbErr = tr("Failed to register destination folder in database.");
            failed = static_cast<int>(ids.size());
        } else {
            for (qint64 id : ids) {
                MediaRecord rec = db->getMediaById(id);
                if (rec.id <= 0 || rec.fullPath.isEmpty()) {
                    ++failed;
                    continue;
                }

                const QString srcClean = QDir::cleanPath(rec.fullPath);
                const QString srcParent = QDir::cleanPath(QFileInfo(srcClean).absolutePath());
                if (srcParent == destClean) {
                    ++skipped;
                    continue;
                }

                if (!QFileInfo::exists(srcClean)) {
                    ++failed;
                    continue;
                }

                const QString dstPath = uniqueDestFilePath(destClean, rec.filename);
                const QString dstFilename = QFileInfo(dstPath).fileName();

                if (!moveFileSafely(srcClean, dstPath)) {
                    ++failed;
                    continue;
                }

                if (!db->moveMediaItem(rec.id, destColId, dstPath, dstFilename)) {
                    // Roll back disk move if DB update failed
                    moveFileSafely(dstPath, srcClean);
                    ++failed;
                    continue;
                }

                MoveUndoEntry entry;
                entry.mediaId = rec.id;
                entry.oldFolderCollectionId = rec.folderCollectionId;
                entry.newFolderCollectionId = destColId;
                entry.oldFullPath = srcClean;
                entry.newFullPath = dstPath;
                entry.oldFilename = rec.filename;
                entry.newFilename = dstFilename;
                batch.push_back(entry);

                rec.folderCollectionId = destColId;
                rec.fullPath = dstPath;
                rec.filename = dstFilename;
                movedRecords.insert(rec.id, rec);
                ++moved;
            }
        }

        QMetaObject::invokeMethod(this, [this, destClean, destDirName, destColId, createdNewDir,
                                         batch = std::move(batch), movedRecords = std::move(movedRecords),
                                         moved, skipped, failed, dbErr]() {
            if (m_pendingMoves > 0) --m_pendingMoves;
            if (m_scanner && createdNewDir) {
                m_scanner->watchDirectory(destClean);
            }
            scheduleWatchUnsuppress();

            bool trayUpdated = false;
            if (!movedRecords.isEmpty()) {
                for (int i = 0; i < m_selectionTray.size(); ++i) {
                    QVariantMap tm = m_selectionTray[i].toMap();
                    auto it = movedRecords.constFind(tm["id"].toLongLong());
                    if (it != movedRecords.constEnd()) {
                        tm["fullPath"] = it->fullPath;
                        tm["filename"] = it->filename;
                        tm["collectionId"] = destColId;
                        tm["collectionName"] = destDirName;
                        m_selectionTray[i] = tm;
                        trayUpdated = true;
                    }
                }
            }
            if (trayUpdated) {
                emit selectionTrayChanged();
            }

            if (!dbErr.isEmpty()) {
                m_statusText = dbErr;
                emit statusTextChanged();
            } else if (moved > 0) {
                m_moveUndoStack.push_back(batch);
                while (m_moveUndoStack.size() > 20) {
                    m_moveUndoStack.removeFirst();
                }
                recordRecentMoveFolder(destClean);
                if (failed > 0) {
                    m_statusText = tr("Moved %1 item(s) to \"%2\" (%3 failed) — Ctrl+Z to undo")
                                       .arg(moved).arg(destDirName).arg(failed);
                } else {
                    m_statusText = tr("Moved %1 item(s) to \"%2\" — Ctrl+Z to undo")
                                       .arg(moved).arg(destDirName);
                }
                emit statusTextChanged();
                emit moveHistoryChanged();

                const bool destAlreadyInGallery = !createdNewDir && (m_galleryModel.rowIndexForCollection(destColId) >= 0);
                if (destAlreadyInGallery) {
                    auto affected = m_galleryModel.moveMediaInPlace(movedRecords);
                    for (auto it = affected.cbegin(); it != affected.cend(); ++it) {
                        m_collectionModel.updateCollectionItemCount(it.key(), it.value());
                    }
                    updateCachedCollectionCounts(affected);
                    emit albumsChanged();
                } else {
                    reloadLibrary();
                }
            } else if (skipped > 0 && failed == 0) {
                m_statusText = tr("Selected item(s) are already in \"%1\".").arg(destDirName);
                emit statusTextChanged();
            } else {
                m_statusText = tr("Could not move selected item(s) to \"%1\".").arg(destDirName);
                emit statusTextChanged();
            }

            QVariantMap finalRes;
            finalRes["moved"] = moved;
            finalRes["skipped"] = skipped;
            finalRes["failed"] = failed;
            finalRes["destFolder"] = destClean;
            finalRes["destCollectionId"] = destColId;
            if (!dbErr.isEmpty()) finalRes["error"] = dbErr;
            QVariantList movedIds;
            movedIds.reserve(movedRecords.size());
            for (auto it = movedRecords.cbegin(); it != movedRecords.cend(); ++it) {
                movedIds.push_back(it.key());
            }
            finalRes["movedIds"] = movedIds;
            emit moveFinished(finalRes);
        }, Qt::QueuedConnection);
    });

    result["queued"] = static_cast<int>(ids.size());
    result["async"] = true;
    result["destFolder"] = destClean;
    return result;
}

QVariantMap AppController::moveMediaToNewSubfolder(const QVariantList& mediaIds, const QString& parentDirPath, const QString& newFolderName) {
    QVariantMap result;
    result["moved"] = 0;
    result["queued"] = 0;
    QString trimmed = newFolderName.trimmed();
    QString parentClean = QDir::cleanPath(parentDirPath.trimmed());
    if (!isValidSingleFolderName(trimmed) || parentClean.isEmpty()) {
        m_statusText = tr("Invalid folder name or parent directory.");
        emit statusTextChanged();
        result["error"] = m_statusText;
        return result;
    }
    QString targetPath = QDir::cleanPath(QDir(parentClean).absoluteFilePath(trimmed));
    return moveMediaToFolder(mediaIds, targetPath, true);
}

// Reverts the most recent batch on `m_moveUndoStack` asynchronously on `m_diskOpPool`:
// 1. Pops the last `MoveUndoEntry` batch, increments `m_pendingMoves`, and suppresses filesystem watchers.
// 2. Iterates entries in reverse off the GUI thread: recreates missing parent folders if needed, moves each
//    file back via `moveFileSafely`, and restores its DB folder link (rolling back the disk move on DB failure).
// 3. Posts completion back to the GUI thread to sync `m_selectionTray`, watchers, status, and library models.
void AppController::undoLastMove() {
    if (m_moveUndoStack.isEmpty() || !m_db) return;

    const QVector<MoveUndoEntry> batch = m_moveUndoStack.takeLast();
    emit moveHistoryChanged();

    ++m_pendingMoves;
    suppressWatchForMutation();
    m_statusText = tr("Undoing move for %1 item(s)...").arg(batch.size());
    emit statusTextChanged();

    DatabaseManager* db = m_db;
    m_diskOpPool.start([this, db, batch]() {
        struct RestoredInfo {
            QString fullPath;
            QString filename;
            qint64 collectionId = 0;
            QString collectionName;
        };
        QHash<qint64, RestoredInfo> restoredById;
        int restored = 0;
        int failed = 0;
        QSet<QString> recreatedDirs;

        for (int i = batch.size() - 1; i >= 0; --i) {
            const auto& e = batch[i];
            if (!QFileInfo::exists(e.newFullPath)) {
                ++failed;
                continue;
            }
            const QString oldParent = QDir::cleanPath(QFileInfo(e.oldFullPath).absolutePath());
            if (!QDir(oldParent).exists()) {
                QDir().mkpath(oldParent);
                recreatedDirs.insert(oldParent);
            }

            const QString restorePath = QFileInfo::exists(e.oldFullPath)
                ? uniqueDestFilePath(oldParent, e.oldFilename)
                : e.oldFullPath;
            const QString restoreFilename = QFileInfo(restorePath).fileName();

            if (!moveFileSafely(e.newFullPath, restorePath)) {
                ++failed;
                continue;
            }

            qint64 oldColId = e.oldFolderCollectionId;
            if (oldColId <= 0) {
                oldColId = db->upsertFolderCollection(oldParent, QDir(oldParent).dirName(), QDateTime::currentSecsSinceEpoch());
            }
            if (!db->moveMediaItem(e.mediaId, oldColId, restorePath, restoreFilename)) {
                moveFileSafely(restorePath, e.newFullPath);
                ++failed;
                continue;
            }

            restoredById.insert(e.mediaId, {restorePath, restoreFilename, oldColId, QDir(oldParent).dirName()});
            ++restored;
        }

        QMetaObject::invokeMethod(this, [this, restoredById = std::move(restoredById),
                                         recreatedDirs = std::move(recreatedDirs), restored, failed]() {
            if (m_pendingMoves > 0) --m_pendingMoves;
            if (m_scanner) {
                for (const QString& d : recreatedDirs) {
                    m_scanner->watchDirectory(d);
                }
            }
            scheduleWatchUnsuppress();

            bool trayUpdated = false;
            if (!restoredById.isEmpty()) {
                for (int t = 0; t < m_selectionTray.size(); ++t) {
                    QVariantMap tm = m_selectionTray[t].toMap();
                    auto it = restoredById.constFind(tm["id"].toLongLong());
                    if (it != restoredById.constEnd()) {
                        tm["fullPath"] = it->fullPath;
                        tm["filename"] = it->filename;
                        tm["collectionId"] = it->collectionId;
                        tm["collectionName"] = it->collectionName;
                        m_selectionTray[t] = tm;
                        trayUpdated = true;
                    }
                }
            }
            if (trayUpdated) {
                emit selectionTrayChanged();
            }

            if (restored > 0) {
                m_statusText = failed > 0
                    ? tr("Undid move for %1 item(s) (%2 could not be restored).").arg(restored).arg(failed)
                    : tr("Undid move for %1 item(s).").arg(restored);
            } else {
                m_statusText = tr("Could not undo last move.");
            }
            emit statusTextChanged();
            reloadLibrary();
        }, Qt::QueuedConnection);
    });
}

// Creates a new subfolder on disk and registers it in the library:
// 1. Validates the folder name and parent path and checks for an existing directory collision.
// 2. Suppresses watchers, creates the directory via `mkdir`, upserts its DB folder collection,
//    starts watching the new path, schedules watch unsuppression, and reloads the library.
QVariantMap AppController::createSubfolder(const QString& parentDirPath, const QString& newFolderName) {
    QVariantMap result;
    result["ok"] = false;
    QString trimmed = newFolderName.trimmed();
    QString parentClean = QDir::cleanPath(parentDirPath.trimmed());
    if (!isValidSingleFolderName(trimmed) || parentClean.isEmpty() || !QDir(parentClean).exists()) {
        result["error"] = tr("Invalid folder name or parent directory.");
        m_statusText = result["error"].toString();
        emit statusTextChanged();
        return result;
    }

    QString targetPath = QDir::cleanPath(QDir(parentClean).absoluteFilePath(trimmed));
    if (QFileInfo::exists(targetPath)) {
        result["error"] = tr("A folder named \"%1\" already exists.").arg(trimmed);
        m_statusText = result["error"].toString();
        emit statusTextChanged();
        return result;
    }

    suppressWatchForMutation();
    bool created = QDir(parentClean).mkdir(trimmed);
    if (!created) {
        scheduleWatchUnsuppress();
        result["error"] = tr("Failed to create folder \"%1\" on disk.").arg(trimmed);
        m_statusText = result["error"].toString();
        emit statusTextChanged();
        return result;
    }

    qint64 colId = m_db->upsertFolderCollection(targetPath, trimmed, QDateTime::currentSecsSinceEpoch());
    if (m_scanner) {
        m_scanner->watchDirectory(targetPath);
    }
    scheduleWatchUnsuppress();

    m_statusText = tr("Created folder \"%1\".").arg(trimmed);
    emit statusTextChanged();
    reloadLibrary();

    result["ok"] = true;
    result["path"] = targetPath;
    result["collectionId"] = colId;
    return result;
}

// Merges all media items from `sourceFolderPath` into `destFolderPath` asynchronously on `m_diskOpPool`:
// 1. Unwatches `sourceFolderPath` on the GUI thread when `trashEmptySource` is requested (releasing Windows handles).
// 2. Queries DB media, relocates files via `moveFileSafely` + DB update, and optionally trashes the emptied source dir.
// 3. Posts completion back to the GUI thread to update tray, undo history, watchers, and library models.
QVariantMap AppController::mergeFolderInto(qint64 sourceCollectionId, const QString& sourceFolderPath, const QString& destFolderPath, bool trashEmptySource) {
    QVariantMap result;
    result["moved"] = 0;
    result["queued"] = 0;
    result["sourceRemoved"] = false;
    result["async"] = false;

    const QString srcClean = QDir::cleanPath(sourceFolderPath.trimmed());
    const QString dstClean = QDir::cleanPath(destFolderPath.trimmed());
    if (sourceCollectionId <= 0 || srcClean.isEmpty() || dstClean.isEmpty() || srcClean == dstClean || !m_db) {
        return result;
    }
    if (!QDir(dstClean).exists()) {
        m_statusText = tr("Destination folder does not exist.");
        emit statusTextChanged();
        result["error"] = m_statusText;
        return result;
    }

    const QString srcDirName = QDir(srcClean).dirName();
    const QString dstDirName = QDir(dstClean).dirName();
    ++m_pendingMoves;
    suppressWatchForMutation();
    if (trashEmptySource && m_scanner) {
        m_scanner->unwatchTree(srcClean);
    }

    m_statusText = tr("Merging \"%1\" into \"%2\"...").arg(srcDirName, dstDirName);
    emit statusTextChanged();

    DatabaseManager* db = m_db;
    m_diskOpPool.start([this, db, sourceCollectionId, srcClean, dstClean, dstDirName, trashEmptySource]() {
        const auto media = db->getMediaForCollection(sourceCollectionId, QStringLiteral("folder"), {}, false, true);
        qint64 destColId = db->upsertFolderCollection(dstClean, dstDirName, QDateTime::currentSecsSinceEpoch());

        QVector<MoveUndoEntry> batch;
        QHash<qint64, MediaRecord> movedRecords;
        int moved = 0;
        int skipped = 0;
        int failed = 0;
        QString dbErr;

        if (destColId <= 0) {
            dbErr = tr("Failed to register destination folder in database.");
            failed = static_cast<int>(media.size());
        } else {
            for (const auto& m : media) {
                MediaRecord rec = m;
                const QString itemSrc = QDir::cleanPath(rec.fullPath);
                const QString itemParent = QDir::cleanPath(QFileInfo(itemSrc).absolutePath());
                if (itemParent == dstClean) {
                    ++skipped;
                    continue;
                }
                if (!QFileInfo::exists(itemSrc)) {
                    ++failed;
                    continue;
                }
                const QString dstPath = uniqueDestFilePath(dstClean, rec.filename);
                const QString dstFilename = QFileInfo(dstPath).fileName();
                if (!moveFileSafely(itemSrc, dstPath)) {
                    ++failed;
                    continue;
                }
                if (!db->moveMediaItem(rec.id, destColId, dstPath, dstFilename)) {
                    moveFileSafely(dstPath, itemSrc);
                    ++failed;
                    continue;
                }
                MoveUndoEntry entry;
                entry.mediaId = rec.id;
                entry.oldFolderCollectionId = rec.folderCollectionId;
                entry.newFolderCollectionId = destColId;
                entry.oldFullPath = itemSrc;
                entry.newFullPath = dstPath;
                entry.oldFilename = rec.filename;
                entry.newFilename = dstFilename;
                batch.push_back(entry);

                rec.folderCollectionId = destColId;
                rec.fullPath = dstPath;
                rec.filename = dstFilename;
                movedRecords.insert(rec.id, rec);
                ++moved;
            }
        }

        bool sourceRemoved = false;
        if (trashEmptySource && failed == 0 && dbErr.isEmpty()) {
            QDir srcDir(srcClean);
            if (srcDir.exists() && srcDir.entryList(QDir::NoDotAndDotDot | QDir::AllEntries | QDir::Hidden).isEmpty()) {
                if (QFile::moveToTrash(srcClean) || QDir().rmdir(srcClean)) {
                    db->deleteFolderCollection(sourceCollectionId);
                    sourceRemoved = true;
                }
            }
        }

        QMetaObject::invokeMethod(this, [this, dstClean, dstDirName, destColId, trashEmptySource,
                                         batch = std::move(batch), movedRecords = std::move(movedRecords),
                                         moved, skipped, failed, sourceRemoved, dbErr]() {
            if (m_pendingMoves > 0) --m_pendingMoves;
            if (trashEmptySource && m_scanner) {
                m_scanner->refreshWatchers();
            }
            scheduleWatchUnsuppress();

            bool trayUpdated = false;
            if (!movedRecords.isEmpty()) {
                for (int i = 0; i < m_selectionTray.size(); ++i) {
                    QVariantMap tm = m_selectionTray[i].toMap();
                    auto it = movedRecords.constFind(tm["id"].toLongLong());
                    if (it != movedRecords.constEnd()) {
                        tm["fullPath"] = it->fullPath;
                        tm["filename"] = it->filename;
                        tm["collectionId"] = destColId;
                        tm["collectionName"] = dstDirName;
                        m_selectionTray[i] = tm;
                        trayUpdated = true;
                    }
                }
            }
            if (trayUpdated) {
                emit selectionTrayChanged();
            }

            if (!dbErr.isEmpty()) {
                m_statusText = dbErr;
                emit statusTextChanged();
            } else if (moved > 0) {
                m_moveUndoStack.push_back(batch);
                while (m_moveUndoStack.size() > 20) {
                    m_moveUndoStack.removeFirst();
                }
                recordRecentMoveFolder(dstClean);
                if (failed > 0) {
                    m_statusText = tr("Moved %1 item(s) to \"%2\" (%3 failed) — Ctrl+Z to undo")
                                       .arg(moved).arg(dstDirName).arg(failed);
                } else {
                    m_statusText = tr("Moved %1 item(s) to \"%2\" — Ctrl+Z to undo")
                                       .arg(moved).arg(dstDirName);
                }
                emit statusTextChanged();
                emit moveHistoryChanged();
            } else if (sourceRemoved) {
                m_statusText = tr("Removed empty folder after merge.");
                emit statusTextChanged();
            } else if (skipped > 0 && failed == 0) {
                m_statusText = tr("Selected item(s) are already in \"%1\".").arg(dstDirName);
                emit statusTextChanged();
            } else {
                m_statusText = tr("Could not merge folder into \"%1\".").arg(dstDirName);
                emit statusTextChanged();
            }

            if (moved > 0 || sourceRemoved) {
                reloadLibrary();
            }

            QVariantMap finalRes;
            finalRes["moved"] = moved;
            finalRes["skipped"] = skipped;
            finalRes["failed"] = failed;
            finalRes["sourceRemoved"] = sourceRemoved;
            finalRes["destFolder"] = dstClean;
            finalRes["destCollectionId"] = destColId;
            if (!dbErr.isEmpty()) finalRes["error"] = dbErr;
            emit moveFinished(finalRes);
        }, Qt::QueuedConnection);
    });

    result["queued"] = 1;
    result["async"] = true;
    result["destFolder"] = dstClean;
    return result;
}

// Optimistic-UI asynchronous folder deletion (moves folder to OS Trash / Recycle Bin):
// 1. Increments `m_pendingDeletes`, suppresses watchers, and calls `unwatchTree` so OS directory
//    handles are released before deletion (crucial on Windows).
// 2. Immediately strips matching items from `m_selectionTray` and removes the subtree from
//    `m_galleryModel` and `m_collectionModel` so the UI updates in <5 ms.
// 3. Runs `QFile::moveToTrash` + `DatabaseManager::deleteFolderCollection` off the GUI thread,
//    reloads on failure, and re-enables watching after a 350 ms drain delay once all deletes finish.
bool AppController::deleteFolderOnDisk(qint64 collectionId, const QString& folderPath) {
    const QString cleanPath = QDir::cleanPath(folderPath.trimmed());
    if (collectionId <= 0 || cleanPath.isEmpty()) return false;

    // 1. Suppress watcher and release OS directory handles immediately on the GUI thread
    ++m_pendingDeletes;
    if (m_scanner) {
        m_scanner->setWatchSuppressed(true);
        m_scanner->unwatchTree(cleanPath);
    }

    // 2. Optimistically remove from selection tray, gallery model, and sidebar immediately (<5ms)
    const QString prefix = cleanPath.endsWith('/') ? cleanPath : (cleanPath + '/');
    bool trayChanged = false;
    for (int i = m_selectionTray.size() - 1; i >= 0; --i) {
        const QString p = QDir::cleanPath(m_selectionTray[i].toMap()["fullPath"].toString());
        if (p.startsWith(prefix, Qt::CaseInsensitive) || p.compare(cleanPath, Qt::CaseInsensitive) == 0) {
            m_selectionTray.removeAt(i);
            trayChanged = true;
        }
    }
    if (trayChanged) emit selectionTrayChanged();

    m_galleryModel.removeFolderTree(collectionId, cleanPath);
    m_collectionModel.removeFolderTree(collectionId, cleanPath);

    const QString dirName = QDir(cleanPath).dirName();
    m_statusText = tr("Moved folder \"%1\" to Recycle Bin / Trash.").arg(dirName);
    emit statusTextChanged();

    // 3. Perform slow OS Recycle Bin + SQLite deletion off the GUI thread
    DatabaseManager* db = m_db;
    (void)QtConcurrent::run(&m_jobPool, [this, db, collectionId, cleanPath, dirName]() {
        bool trashedOk = true;
        if (QFileInfo::exists(cleanPath)) {
            trashedOk = QFile::moveToTrash(cleanPath);
        }
        if (trashedOk && db) {
            db->deleteFolderCollection(collectionId);
        }

        QMetaObject::invokeMethod(this, [this, trashedOk, dirName]() {
            if (m_pendingDeletes > 0) --m_pendingDeletes;

            if (!trashedOk) {
                if (m_scanner) m_scanner->refreshWatchers();
                m_statusText = tr("Could not move folder \"%1\" to Recycle Bin / Trash.").arg(dirName);
                emit statusTextChanged();
                reloadLibrary();
            } else {
                emit albumsChanged();
            }

            if (!hasPendingDiskOps() && m_scanner) {
                // Brief delay lets any trailing OS directory-change event drain while still suppressed
                QTimer::singleShot(350, this, [this]() {
                    if (!hasPendingDiskOps() && m_scanner) {
                        m_scanner->setWatchSuppressed(false);
                    }
                });
            }
        }, Qt::QueuedConnection);
    });

    return true;
}

// Recursively counts nested subdirectories under `folderPath` and collects up to 6 relative names
// so the folder-deletion confirmation dialog can warn the user about nested content.
QVariantMap AppController::inspectFolderForDelete(const QString& folderPath) const {
    QVariantMap out;
    out["subfolderCount"] = 0;
    out["subfolderNames"] = QStringList{};
    const QString cleanPath = QDir::cleanPath(folderPath.trimmed());
    if (cleanPath.isEmpty() || !QDir(cleanPath).exists()) return out;

    QDir rootDir(cleanPath);
    QStringList names;
    int count = 0;
    QDirIterator it(cleanPath, QDir::Dirs | QDir::NoDotAndDotDot, QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString subPath = it.next();
        ++count;
        if (names.size() < 6) {
            names.push_back(rootDir.relativeFilePath(subPath));
        }
    }
    out["subfolderCount"] = count;
    out["subfolderNames"] = names;
    return out;
}

// Dry-run preview for `organizeFolderByDate`: queries the folder's media items from SQLite and
// tallies how many items would land in each `dateBucketName` folder without touching disk.
QVariantMap AppController::previewOrganizeFolderByDate(qint64 collectionId, const QString& granularity) const {
    QVariantMap out;
    out["totalItems"] = 0;
    out["folderCount"] = 0;
    out["folders"] = QVariantList{};
    if (collectionId <= 0 || !m_db) return out;

    auto media = m_db->getMediaForCollection(collectionId, QStringLiteral("folder"), {}, false, true);
    QMap<QString, int> counts;
    for (const auto& m : media) {
        counts[dateBucketName(m.dateTaken, m.fileMtime, granularity)] += 1;
    }

    QVariantList folders;
    for (auto it = counts.cbegin(); it != counts.cend(); ++it) {
        QVariantMap row;
        row["name"] = it.key();
        row["count"] = it.value();
        folders.push_back(row);
    }

    out["totalItems"] = static_cast<int>(media.size());
    out["folderCount"] = static_cast<int>(counts.size());
    out["folders"] = folders;
    return out;
}

// Sorts all media in a folder into date-bucketed subfolders (`yyyy`, `yyyy-MM`, `yyyy-MM-dd`, or `Undated`):
// 1. Suppresses filesystem watchers, iterates the folder's DB media records, lazily creates each
//    date subfolder on disk and registers its DB folder collection.
// 2. Relocates each file via `moveFileSafely` (rolling back the disk move if the DB update fails),
//    keeps `m_selectionTray` paths in sync, and records every move into a single undo batch.
// 3. Refreshes watchers, pushes the batch onto `m_moveUndoStack` (capped at 20), and reloads the library.
QVariantMap AppController::organizeFolderByDate(qint64 collectionId, const QString& sourceFolderPath, const QString& granularity) {
    QVariantMap result;
    result["moved"] = 0;
    result["failed"] = 0;
    result["foldersCreated"] = 0;

    const QString srcRoot = QDir::cleanPath(sourceFolderPath.trimmed());
    if (collectionId <= 0 || srcRoot.isEmpty() || !QDir(srcRoot).exists()) return result;

    auto media = m_db->getMediaForCollection(collectionId, QStringLiteral("folder"), {}, false, true);
    if (media.isEmpty()) return result;

    if (m_scanner) m_scanner->setWatchSuppressed(true);

    QHash<QString, qint64> bucketColIds;
    QVector<MoveUndoEntry> batch;
    int moved = 0;
    int failed = 0;
    int foldersCreated = 0;
    bool trayUpdated = false;

    for (const auto& rec : media) {
        const QString srcClean = QDir::cleanPath(rec.fullPath);
        if (!QFileInfo::exists(srcClean)) {
            ++failed;
            continue;
        }

        const QString bucket = dateBucketName(rec.dateTaken, rec.fileMtime, granularity);
        const QString destDirPath = QDir::cleanPath(QDir(srcRoot).absoluteFilePath(bucket));
        if (!QDir(destDirPath).exists()) {
            if (!QDir().mkpath(destDirPath)) {
                ++failed;
                continue;
            }
            ++foldersCreated;
        }

        qint64 destColId = bucketColIds.value(destDirPath, 0);
        if (destColId <= 0) {
            destColId = m_db->upsertFolderCollection(destDirPath, bucket, rec.dateTaken > 0 ? rec.dateTaken : rec.fileMtime);
            bucketColIds.insert(destDirPath, destColId);
        }
        if (destColId <= 0) {
            ++failed;
            continue;
        }

        const QString dstPath = uniqueDestFilePath(destDirPath, rec.filename);
        const QString dstFilename = QFileInfo(dstPath).fileName();
        if (!moveFileSafely(srcClean, dstPath)) {
            ++failed;
            continue;
        }
        if (!m_db->moveMediaItem(rec.id, destColId, dstPath, dstFilename)) {
            moveFileSafely(dstPath, srcClean);
            ++failed;
            continue;
        }

        MoveUndoEntry entry;
        entry.mediaId = rec.id;
        entry.oldFolderCollectionId = rec.folderCollectionId;
        entry.newFolderCollectionId = destColId;
        entry.oldFullPath = srcClean;
        entry.newFullPath = dstPath;
        entry.oldFilename = rec.filename;
        entry.newFilename = dstFilename;
        batch.push_back(entry);
        ++moved;

        for (int i = 0; i < m_selectionTray.size(); ++i) {
            QVariantMap tm = m_selectionTray[i].toMap();
            if (tm["id"].toLongLong() == rec.id) {
                tm["fullPath"] = dstPath;
                tm["filename"] = dstFilename;
                tm["collectionId"] = destColId;
                tm["collectionName"] = bucket;
                m_selectionTray[i] = tm;
                trayUpdated = true;
            }
        }
    }

    if (m_scanner) {
        m_scanner->refreshWatchers();
        m_scanner->setWatchSuppressed(false);
    }

    if (trayUpdated) emit selectionTrayChanged();

    if (moved > 0) {
        m_moveUndoStack.push_back(batch);
        while (m_moveUndoStack.size() > 20) {
            m_moveUndoStack.removeFirst();
        }
        m_statusText = tr("Organized %1 item(s) into %2 date subfolder(s) — Ctrl+Z to undo")
                           .arg(moved).arg(bucketColIds.size());
        emit statusTextChanged();
        emit moveHistoryChanged();
        reloadLibrary();
    }

    result["moved"] = moved;
    result["failed"] = failed;
    result["foldersCreated"] = foldersCreated;
    return result;
}

void AppController::exportSelectionToFolder(const QUrl& destFolderUrl) {
    exportItemsToFolder(m_selectionTray, destFolderUrl);
}

void AppController::exportItemsToFolder(const QVariantList& items, const QUrl& destFolderUrl) {
    if (items.isEmpty()) return;
    QString destDir = destFolderUrl.toLocalFile();
    if (destDir.isEmpty()) return;
    int exported = 0;
    for (const auto& v : items) {
        QVariantMap m = v.toMap();
        QString src = m["fullPath"].toString();
        QString dst = destDir + "/" + QFileInfo(src).fileName();
        if (QFile::copy(src, dst)) ++exported;
    }
    m_statusText = tr("Exported %1 photo(s) to %2").arg(exported).arg(destDir);
    emit statusTextChanged();
}

void AppController::emailSelection() {
    emailItems(m_selectionTray);
}

void AppController::emailItems(const QVariantList& items) {
    if (items.isEmpty()) return;

    m_statusText = tr("Preparing email draft for %1 item(s)...").arg(items.size());
    emit statusTextChanged();

    const auto colDescriptions = m_db ? m_db->getCollectionDescriptions() : QHash<qint64, QString>{};
    auto res = EmailDraftBuilder::buildDraftEml(items, 19LL * 1024 * 1024, colDescriptions, m_mediaProvider);
    if (!res.success) {
        m_statusText = tr("Failed to prepare email: ") + res.errorMessage;
        emit statusTextChanged();
        return;
    }

    QDesktopServices::openUrl(QUrl::fromLocalFile(res.emlPath));

    double mb = res.totalAttachmentBytes / (1024.0 * 1024.0);
    m_statusText = res.wasResized
        ? QString("Opened email draft (%1 items, resized to %2 MB)").arg(res.itemCount).arg(mb, 0, 'f', 1)
        : QString("Opened email draft (%1 items, %2 MB)").arg(res.itemCount).arg(mb, 0, 'f', 1);
    emit statusTextChanged();
}

namespace {

struct ShareSourceItem {
    QString fullPath;
    QString filename;
    int mediaType = 0;
    int rotation = 0;
    QString editStackJson;
};

MediaEditParams parseShareEditParams(const QString& editJson, int rotation) {
    return MediaEditParams::fromJson(editJson, rotation);
}

QImage flattenForJpeg(const QImage& img) {
    if (img.isNull()) return {};
    if (img.hasAlphaChannel()) {
        QImage src = (img.format() == QImage::Format_ARGB32) ? img : img.convertToFormat(QImage::Format_ARGB32);
        QImage flat(src.size(), QImage::Format_RGB32);
        flat.fill(Qt::white);
        for (int y = 0; y < src.height(); ++y) {
            const QRgb* s = reinterpret_cast<const QRgb*>(src.constScanLine(y));
            QRgb* d = reinterpret_cast<QRgb*>(flat.scanLine(y));
            for (int x = 0; x < src.width(); ++x) {
                const int a = qAlpha(s[x]);
                const int inv = 255 - a;
                d[x] = qRgb((qRed(s[x]) * a + 255 * inv) / 255,
                            (qGreen(s[x]) * a + 255 * inv) / 255,
                            (qBlue(s[x]) * a + 255 * inv) / 255);
            }
        }
        return flat;
    }
    return (img.format() == QImage::Format_RGB32) ? img : img.convertToFormat(QImage::Format_RGB32);
}

bool isLinkLike(const QFileInfo& fi) {
    return fi.isSymLink() || fi.isJunction();
}

bool isPrivateRealDir(const QFileInfo& fi) {
    if (isLinkLike(fi) || !fi.isDir()) return false;
#ifdef Q_OS_UNIX
    if (fi.ownerId() != static_cast<uint>(::geteuid())) return false;
    if (fi.permissions() & (QFileDevice::WriteGroup | QFileDevice::WriteOther)) return false;
#endif
    return true;
}

bool othersCannotReplaceEntriesIn(const QString& dirPath) {
#ifdef Q_OS_UNIX
    struct stat st;
    if (::stat(QFile::encodeName(dirPath).constData(), &st) != 0 || !S_ISDIR(st.st_mode)) return false;
    // A directory's owner can rename its entries, sticky or not.
    if (st.st_uid != 0 && st.st_uid != ::geteuid()) return false;
    return (st.st_mode & S_ISVTX) || !(st.st_mode & (S_IWGRP | S_IWOTH));
#else
    Q_UNUSED(dirPath);
    return true;
#endif
}

bool removeDirTreeNoFollow(const QString& dirPath) {
    bool ok = true;
    const auto entries = QDir(dirPath).entryInfoList(
        QDir::AllEntries | QDir::Hidden | QDir::System | QDir::NoDotAndDotDot);
    for (const QFileInfo& entry : entries) {
        const QString path = entry.absoluteFilePath();
        if (entry.isDir() && !isLinkLike(entry)) {
            ok = removeDirTreeNoFollow(path) && ok;
        } else if (!QFile::remove(path)) {
            // Windows directory links need rmdir(), which removes only the link itself.
            ok = QDir().rmdir(path) && ok;
        }
    }
    return QDir().rmdir(dirPath) && ok;
}

} // namespace

bool AppController::ensurePrivateDir(const QString& dirPath) {
    if (dirPath.isEmpty()) return false;
    QDir().mkpath(dirPath);
    // Check before chmod so that a link's target is never touched.
    const QFileInfo fi(dirPath);
    if (isLinkLike(fi) || !fi.isDir()) return false;
#ifdef Q_OS_UNIX
    if (fi.ownerId() != static_cast<uint>(::geteuid())) return false;
    QFile::setPermissions(dirPath, QFileDevice::ReadOwner | QFileDevice::WriteOwner | QFileDevice::ExeOwner);
#endif
    return isPrivateRealDir(QFileInfo(dirPath));
}

void AppController::cleanupOldShareTempDirs(const QString& rootShareDir, qint64 maxAgeSecs) {
    if (!isPrivateRealDir(QFileInfo(rootShareDir))) return;

    // Must match the session directory names shareItems() creates.
    static const QRegularExpression sessionNameRe(QStringLiteral("^[0-9a-f]{12}$"));
    const QDateTime cutoff = QDateTime::currentDateTimeUtc().addSecs(-maxAgeSecs);
    const auto entries = QDir(rootShareDir).entryInfoList(
        QDir::Dirs | QDir::NoSymLinks | QDir::NoDotAndDotDot);
    for (const QFileInfo& entry : entries) {
        if (!isPrivateRealDir(entry)) continue;
        if (!sessionNameRe.match(entry.fileName()).hasMatch()) continue;
        if (entry.lastModified().toUTC() < cutoff) {
            removeDirTreeNoFollow(entry.absoluteFilePath());
        }
    }
}

void AppController::cleanupLegacyShareTempDir(const QString& legacyRoot, qint64 maxAgeSecs) {
    // The root is checked and then used by path, so nobody may be able to swap it in between.
    if (!othersCannotReplaceEntriesIn(QFileInfo(legacyRoot).absolutePath())) return;
    cleanupOldShareTempDirs(legacyRoot, maxAgeSecs);
    QDir().rmdir(legacyRoot);
}

void AppController::shareItem(const QVariantMap& item) {
    if (item.isEmpty()) return;
    shareItems(QVariantList{item});
}

void AppController::shareItems(const QVariantList& items) {
    if (items.isEmpty()) return;

    QVector<ShareSourceItem> sources;
    sources.reserve(items.size());
    for (const QVariant& v : items) {
        const QVariantMap m = v.toMap();
        const QString fullPath = m.value(QStringLiteral("fullPath")).toString();
        if (fullPath.isEmpty()) continue;

        ShareSourceItem src;
        src.fullPath = fullPath;
        src.filename = m.value(QStringLiteral("filename")).toString();
        if (src.filename.isEmpty()) src.filename = QFileInfo(fullPath).fileName();
        src.mediaType = m.value(QStringLiteral("mediaType"), 0).toInt();
        src.rotation = m.value(QStringLiteral("rotation"), 0).toInt();
        src.editStackJson = m.value(QStringLiteral("editStackJson")).toString();
        sources.push_back(src);
    }
    if (sources.isEmpty()) return;

    QWindow* activeWin = QGuiApplication::focusWindow();
    if (!activeWin) {
        for (QWindow* w : QGuiApplication::topLevelWindows()) {
            if (w && w->isVisible()) {
                activeWin = w;
                break;
            }
        }
    }
    const quintptr hwnd = activeWin ? static_cast<quintptr>(activeWin->winId()) : 0;

    m_statusText = sources.size() == 1
        ? tr("Preparing %1 for sharing...").arg(sources.first().filename)
        : tr("Preparing %1 items for sharing...").arg(sources.size());
    emit statusTextChanged();

    MediaImageProvider* mediaProvider = m_mediaProvider;
    QPointer<AppController> self(this);

    (void)QtConcurrent::run(&m_jobPool, [self, sources, hwnd, mediaProvider, shuttingDown = &m_shuttingDown]() {
        const QString shareRoot = QStandardPaths::writableLocation(QStandardPaths::CacheLocation)
            + QStringLiteral("/Share");
        QString sessionDir;
        if (ensurePrivateDir(shareRoot)) {
            cleanupOldShareTempDirs(shareRoot);
            sessionDir = shareRoot + QStringLiteral("/")
                + QUuid::createUuid().toString(QUuid::Id128).left(12);
            if (!ensurePrivateDir(sessionDir)) sessionDir.clear();
        }

        cleanupLegacyShareTempDir(QStandardPaths::writableLocation(QStandardPaths::TempLocation)
                                  + QStringLiteral("/Picasa4EvaShare"));

        QStringList preparedPaths;
        preparedPaths.reserve(sources.size());
        QSet<QString> usedNames;
        int convertedJpegs = 0;

        for (const ShareSourceItem& src : sources) {
            if (shuttingDown->load(std::memory_order_acquire)) return;
            if (src.mediaType == 0) {
                if (sessionDir.isEmpty()) continue;
                const MediaEditParams params = parseShareEditParams(src.editStackJson, src.rotation);
                QImage img;
                if (mediaProvider) {
                    img = mediaProvider->renderImage(src.fullPath, params);
                }
                if (img.isNull()) {
                    QImageReader reader(src.fullPath);
                    reader.setAutoTransform(true);
                    img = reader.read();
                    if (img.isNull()) {
                        img = WinImageDecoder::loadWicImage(src.fullPath);
                    }
                    if (!img.isNull() && params.rotation != 0) {
                        img = img.transformed(QTransform().rotate(params.rotation), Qt::SmoothTransformation);
                    }
                }
                if (img.isNull()) continue;

                const QImage rgb = flattenForJpeg(img);
                QString baseName = QFileInfo(src.filename).completeBaseName();
                if (baseName.isEmpty()) baseName = QStringLiteral("photo");

                QString candidate = baseName + QStringLiteral(".jpg");
                int suffix = 2;
                while (usedNames.contains(candidate.toLower())) {
                    candidate = QStringLiteral("%1_%2.jpg").arg(baseName).arg(suffix++);
                }
                usedNames.insert(candidate.toLower());

                const QString outPath = sessionDir + QStringLiteral("/") + candidate;
                if (rgb.save(outPath, "JPEG", 92)) {
                    preparedPaths.push_back(outPath);
                    ++convertedJpegs;
                }
            } else {
                if (QFileInfo::exists(src.fullPath)) {
                    preparedPaths.push_back(src.fullPath);
                }
            }
        }

        const QString shareTitle = (preparedPaths.size() == 1)
            ? QFileInfo(preparedPaths.first()).fileName()
            : tr("%1 items from Picasa 4 (ever)").arg(preparedPaths.size());

        QMetaObject::invokeMethod(qApp, [self, hwnd, preparedPaths, shareTitle, convertedJpegs]() {
            if (!self) return;
            if (preparedPaths.isEmpty()) {
                self->m_statusText = tr("Failed to prepare media for sharing");
                emit self->statusTextChanged();
                return;
            }

#ifdef Q_OS_WIN
            QString err;
            if (WinShareHelper::showShareUi(hwnd, preparedPaths, shareTitle, &err)) {
                self->m_statusText = (convertedJpegs > 0)
                    ? tr("Sharing %1 item(s) as JPEG").arg(preparedPaths.size())
                    : tr("Sharing %1 item(s)").arg(preparedPaths.size());
                emit self->statusTextChanged();
            } else {
                self->locateOnDisk(preparedPaths.first());
                self->m_statusText = tr("Windows Share unavailable (%1) — opened converted JPEG folder").arg(err);
                emit self->statusTextChanged();
            }
#else
            self->locateOnDisk(preparedPaths.first());
            self->m_statusText = tr("Prepared %1 JPEG(s) for sharing").arg(preparedPaths.size());
            emit self->statusTextChanged();
#endif
        }, Qt::QueuedConnection);
    });
}

void AppController::addToTray(const QVariantMap& mediaItem) {
    qint64 id = mediaItem["id"].toLongLong();
    for (int i = 0; i < m_selectionTray.size(); ++i) {
        if (m_selectionTray[i].toMap()["id"].toLongLong() == id) {
            return;
        }
    }
    m_selectionTray.push_back(mediaItem);
    emit selectionTrayChanged();
}

void AppController::removeFromTray(qint64 mediaId) {
    for (int i = 0; i < m_selectionTray.size(); ++i) {
        if (m_selectionTray[i].toMap()["id"].toLongLong() == mediaId) {
            m_selectionTray.removeAt(i);
            emit selectionTrayChanged();
            return;
        }
    }
}

void AppController::toggleInTray(const QVariantMap& mediaItem) {
    qint64 id = mediaItem["id"].toLongLong();
    for (int i = 0; i < m_selectionTray.size(); ++i) {
        if (m_selectionTray[i].toMap()["id"].toLongLong() == id) {
            m_selectionTray.removeAt(i);
            emit selectionTrayChanged();
            return;
        }
    }
    m_selectionTray.push_back(mediaItem);
    emit selectionTrayChanged();
}

void AppController::clearTray() {
    m_selectionTray.clear();
    emit selectionTrayChanged();
}

void AppController::preloadViewport(double contentY, double viewportHeight) {
    auto targets = m_galleryModel.thumbTargetsNearY(contentY, viewportHeight);
    m_thumbs->preloadPaths(targets, 320);
}

void AppController::preloadMedia(const QStringList& filePaths) {
    if (m_mediaProvider && !filePaths.isEmpty()) {
        m_mediaProvider->preloadImages(filePaths);
    }
}

void AppController::setIdleThumbnailsPaused(bool paused) {
    if (m_thumbs) {
        m_thumbs->setIdleWarmupPaused(paused);
    }
}

void AppController::setFastScrolling(bool fast) {
    if (m_thumbs) {
        m_thumbs->setFastScrolling(fast);
    }
}

void AppController::setThumbnailScrollMode(int mode) {
    if (!m_thumbs) return;
    switch (mode) {
    case 1:
        m_thumbs->setScrollMode(ThumbnailProvider::ScrollMode::CacheOnly);
        break;
    case 2:
        m_thumbs->setScrollMode(ThumbnailProvider::ScrollMode::Fast);
        break;
    default:
        m_thumbs->setScrollMode(ThumbnailProvider::ScrollMode::Normal);
        break;
    }
}

void AppController::openDatabaseFolder() {
    if (!m_db) return;
    QString dbPath = m_db->databasePath();
    if (dbPath.isEmpty()) return;
#ifdef Q_OS_WIN
    QProcess::startDetached("explorer.exe", {"/select,", QDir::toNativeSeparators(dbPath)});
#else
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(dbPath).absolutePath()));
#endif
}

QString AppController::vacuumThumbCache() {
    if (!m_thumbs || !m_db) return {};
    const QString result = m_thumbs->vacuumBlobCache(m_db->getAllActiveMediaThumbTargets());
    m_statusText = result;
    emit statusTextChanged();
    return result;
}

void AppController::openExternalUrl(const QString& url) {
    QDesktopServices::openUrl(QUrl(url));
}

void AppController::startHtmlGalleryExport(qint64 collectionId, const QString& collectionType,
                                           const QString& galleryTitle, const QUrl& outputFileUrl,
                                           int maxDimension, int jpegQuality) {
    if (!m_db || m_htmlExportRunning) return;
    QString outPath = outputFileUrl.isLocalFile() ? outputFileUrl.toLocalFile() : outputFileUrl.toString();
    outPath = outPath.trimmed();
    if (outPath.isEmpty()) {
        m_htmlExportStatus = "Please choose an output HTML file.";
        emit htmlExportChanged();
        return;
    }
    if (!outPath.endsWith(".html", Qt::CaseInsensitive) && !outPath.endsWith(".htm", Qt::CaseInsensitive)) {
        outPath += ".html";
    }

    auto media = m_db->getMediaForCollection(collectionId, collectionType, QString(), false,
                                             m_showHidden, m_mediaSortMode, m_mediaSortReversed,
                                             false, false);
    m_htmlExportRunning = true;
    m_htmlExportProgress = 0.0;
    m_htmlExportLastPath.clear();
    m_htmlExportStatus = "Preparing HTML gallery...";
    emit htmlExportChanged();

    m_htmlExporter.exportCollectionAsync(galleryTitle.trimmed(), media, outPath, maxDimension, jpegQuality, m_mediaProvider);
}

void AppController::cancelHtmlGalleryExport() {
    if (m_htmlExportRunning) {
        m_htmlExporter.cancel();
    }
}

void AppController::openHtmlFileInBrowser(const QString& localFilePath) {
    if (!localFilePath.isEmpty()) {
        QDesktopServices::openUrl(QUrl::fromLocalFile(localFilePath));
    }
}

void AppController::applyReloadResult(const QVector<CollectionRecord>& cols,
                                      const QHash<qint64, FilteredCollectionCount>* precomputedCounts) {
    rebuildCollectionCaches(cols);
    auto matchedCols = m_galleryModel.rebuild(m_db, cols, m_searchFilter, m_starredOnly,
                                              m_showHidden, m_videosOnly, m_geotaggedOnly,
                                              m_mediaSortMode, m_mediaSortReversed,
                                              precomputedCounts);
    const bool hasFilter = !m_searchFilter.trimmed().isEmpty() || m_starredOnly || m_videosOnly || m_geotaggedOnly;
    const bool groupByYear = m_groupByYear && (m_collectionSortMode == 0 || m_collectionSortMode == 1);
    m_collectionModel.setCollections(hasFilter ? matchedCols : cols, groupByYear);
    emit albumsChanged();
}

void AppController::reloadLibrarySync() {
    if (!m_db) return;
    m_reloadGeneration.fetch_add(1, std::memory_order_acq_rel);
    m_reloadPool.clear();
    auto cols = m_db->getCollections(m_showHidden, m_collectionSortMode, m_collectionSortReversed);
    applyReloadResult(cols, nullptr);
}

// Asynchronous UI library refresh pipeline:
// 1. Coalesces rapid reload triggers via `m_reloadGeneration` and `m_reloadPool.clear()`.
// 2. Runs SQLite collection aggregation (`getCollections` + optional `getFilteredCollectionCounts`) off the GUI thread.
// 3. Applies the latest generation back on the GUI thread via `applyReloadResult()` without stalling rendering.
void AppController::reloadLibrary() {
    if (!m_db || m_shuttingDown.load(std::memory_order_acquire)) return;

    const uint64_t gen = m_reloadGeneration.fetch_add(1, std::memory_order_acq_rel) + 1;
    m_reloadPool.clear();

    DatabaseManager* db = m_db;
    const bool showHidden = m_showHidden;
    const int colSortMode = m_collectionSortMode;
    const bool colSortRev = m_collectionSortReversed;
    const QString trimmedSearch = m_searchFilter.trimmed();
    const bool starredOnly = m_starredOnly;
    const bool videosOnly = m_videosOnly;
    const bool geotaggedOnly = m_geotaggedOnly;
    const bool hasFilter = !trimmedSearch.isEmpty() || starredOnly || videosOnly || geotaggedOnly;

    m_reloadPool.start([this, db, gen, showHidden, colSortMode, colSortRev,
                        trimmedSearch, starredOnly, videosOnly, geotaggedOnly, hasFilter]() {
        if (m_shuttingDown.load(std::memory_order_acquire) ||
            m_reloadGeneration.load(std::memory_order_acquire) != gen) {
            return;
        }

        auto cols = db->getCollections(showHidden, colSortMode, colSortRev);
        QHash<qint64, FilteredCollectionCount> counts;
        if (hasFilter) {
            if (m_shuttingDown.load(std::memory_order_acquire) ||
                m_reloadGeneration.load(std::memory_order_acquire) != gen) {
                return;
            }
            counts = db->getFilteredCollectionCounts(trimmedSearch, starredOnly, showHidden,
                                                     videosOnly, geotaggedOnly);
        }

        if (m_shuttingDown.load(std::memory_order_acquire) ||
            m_reloadGeneration.load(std::memory_order_acquire) != gen) {
            return;
        }

        QMetaObject::invokeMethod(this, [this, gen, cols = std::move(cols),
                                         counts = std::move(counts), hasFilter]() {
            if (m_shuttingDown.load(std::memory_order_acquire) ||
                m_reloadGeneration.load(std::memory_order_acquire) != gen) {
                return;
            }
            applyReloadResult(cols, hasFilter ? &counts : nullptr);
        }, Qt::QueuedConnection);
    });
}

// Collects a human-readable snapshot of process and cache memory usage for the diagnostics UI:
// Queries OS resident memory (Win32 `K32GetProcessMemoryInfo`, macOS `task_info`, or Linux
// `/proc/self/statm`) alongside L1 thumbnail cache and full-res edit cache occupancy.
QVariantMap AppController::getMemoryStats() const {
    auto fmtMb = [](qint64 kb) -> QString {
        if (kb < 1024) return QString("%1 KB").arg(kb);
        return QString("%1 MB").arg(static_cast<double>(kb) / 1024.0, 0, 'f', 1);
    };

    qint64 rssKb = 0;
#ifdef Q_OS_WIN
    PROCESS_MEMORY_COUNTERS pmc{};
    if (K32GetProcessMemoryInfo(GetCurrentProcess(), &pmc, sizeof(pmc))) {
        rssKb = static_cast<qint64>(pmc.WorkingSetSize / 1024);
    }
#elif defined(Q_OS_MACOS)
    mach_task_basic_info info{};
    mach_msg_type_number_t count = MACH_TASK_BASIC_INFO_COUNT;
    if (task_info(mach_task_self(), MACH_TASK_BASIC_INFO, reinterpret_cast<task_info_t>(&info), &count) == KERN_SUCCESS) {
        rssKb = static_cast<qint64>(info.resident_size / 1024);
    }
#elif defined(Q_OS_LINUX)
    QFile f("/proc/self/statm");
    if (f.open(QIODevice::ReadOnly)) {
        const QList<QByteArray> parts = f.readAll().simplified().split(' ');
        if (parts.size() >= 2) {
            const qint64 pages = parts[1].toLongLong();
            const qint64 pageSize = static_cast<qint64>(sysconf(_SC_PAGESIZE));
            if (pages > 0 && pageSize > 0) {
                rssKb = (pages * pageSize) / 1024;
            }
        }
    }
#endif

    qint64 thumbUsedKb = 0, thumbMaxKb = 0;
    int thumbCount = 0;
    if (m_thumbs) {
        m_thumbs->cacheStats(thumbUsedKb, thumbMaxKb, thumbCount);
    }

    qint64 mediaUsedKb = 0, mediaMaxKb = 0;
    int mediaCount = 0;
    if (m_mediaProvider) {
        m_mediaProvider->cacheStats(mediaUsedKb, mediaMaxKb, mediaCount);
    }

    QVariantMap out;
    out["processRam"] = rssKb > 0 ? fmtMb(rssKb) : QStringLiteral("N/A");
    out["thumbCache"] = QString("%1 / %2 (%3 items)")
                            .arg(fmtMb(thumbUsedKb), fmtMb(thumbMaxKb))
                            .arg(thumbCount);
    out["editCache"] = QString("%1 / %2 (%3 items)")
                           .arg(fmtMb(mediaUsedKb), fmtMb(mediaMaxKb))
                           .arg(mediaCount);
    return out;
}

QString AppController::settingsFilePath() const {
    if (!m_db) return {};
    const QString dbPath = m_db->databasePath();
    if (dbPath.isEmpty()) return {};
    return QFileInfo(dbPath).absolutePath() + "/settings.json";
}

// Loads persisted UI preferences from `settings.json` alongside the SQLite database:
// Parses the JSON object into `m_uiSettings`, restores bounded filter/sort flags and gallery thumbnail
// size, and cleans/deduplicates the persisted `recentMoveFolders` list.
void AppController::loadSettingsFromDisk() {
    const QString path = settingsFilePath();
    if (path.isEmpty()) return;

    QFile file(path);
    if (!file.exists() || !file.open(QIODevice::ReadOnly)) return;

    QJsonParseError err;
    QJsonDocument doc = QJsonDocument::fromJson(file.readAll(), &err);
    if (err.error != QJsonParseError::NoError || !doc.isObject()) return;

    m_uiSettings = doc.object().toVariantMap();

    if (m_uiSettings.contains("showHidden"))
        m_showHidden = m_uiSettings.value("showHidden").toBool();
    if (m_uiSettings.contains("collectionSortMode"))
        m_collectionSortMode = qBound(0, m_uiSettings.value("collectionSortMode").toInt(), 3);
    if (m_uiSettings.contains("collectionSortReversed"))
        m_collectionSortReversed = m_uiSettings.value("collectionSortReversed").toBool();
    if (m_uiSettings.contains("groupByYear"))
        m_groupByYear = m_uiSettings.value("groupByYear").toBool();
    if (m_uiSettings.contains("mediaSortMode"))
        m_mediaSortMode = qBound(0, m_uiSettings.value("mediaSortMode").toInt(), 3);
    if (m_uiSettings.contains("mediaSortReversed"))
        m_mediaSortReversed = m_uiSettings.value("mediaSortReversed").toBool();
    if (m_uiSettings.contains("thumbSize"))
        m_galleryModel.setThumbSize(m_uiSettings.value("thumbSize").toDouble());
    if (m_uiSettings.contains("recentMoveFolders")) {
        QStringList loaded;
        const QVariantList raw = m_uiSettings.value("recentMoveFolders").toList();
        for (const auto& v : raw) {
            QString p = QDir::cleanPath(v.toString().trimmed());
            if (!p.isEmpty() && !loaded.contains(p)) {
                loaded.push_back(p);
            }
        }
        m_recentMoveFolders = loaded;
    }
}

void AppController::writeSettingsToDisk() const {
    const QString path = settingsFilePath();
    if (path.isEmpty()) return;

    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) return;

    QJsonDocument doc(QJsonObject::fromVariantMap(m_uiSettings));
    file.write(doc.toJson(QJsonDocument::Indented));
    file.commit();
}

QVariantMap AppController::loadUiSettings() const {
    return m_uiSettings;
}

void AppController::saveUiSettings(const QVariantMap& patch) {
    for (auto it = patch.cbegin(); it != patch.cend(); ++it) {
        m_uiSettings.insert(it.key(), it.value());
    }
    m_uiSettings["showHidden"] = m_showHidden;
    m_uiSettings["collectionSortMode"] = m_collectionSortMode;
    m_uiSettings["collectionSortReversed"] = m_collectionSortReversed;
    m_uiSettings["groupByYear"] = m_groupByYear;
    m_uiSettings["mediaSortMode"] = m_mediaSortMode;
    m_uiSettings["mediaSortReversed"] = m_mediaSortReversed;
    writeSettingsToDisk();
}

// Validates and clamps saved window geometry against currently attached monitors:
// 1. Enforces minimum window dimensions (640x440) and, when `hasPos` is set, selects the screen
//    with the largest overlap area against the saved rectangle (falling back to primary/first screen).
// 2. Caps width/height to the screen's available geometry (reserving 40 px vertically for title bar/borders).
// 3. Clamps `(x, y)` inside that screen if a saved screen matched; otherwise clears `hasPos` so the OS centers it.
QVariantMap AppController::clampWindowGeometry(int x, int y, int width, int height, bool hasPos) const {
    const int minW = 640;
    const int minH = 440;
    int w = qMax(width, minW);
    int h = qMax(height, minH);

    const QList<QScreen*> screens = QGuiApplication::screens();
    const QScreen* targetScreen = nullptr;

    if (hasPos) {
        const QRect savedRect(x, y, w, h);
        qint64 bestArea = 0;
        for (const QScreen* screen : screens) {
            if (!screen) continue;
            const QRect overlap = screen->availableGeometry().intersected(savedRect);
            if (!overlap.isEmpty()) {
                const qint64 area = static_cast<qint64>(overlap.width()) * overlap.height();
                if (area > bestArea) {
                    bestArea = area;
                    targetScreen = screen;
                }
            }
        }
    }

    const bool matchedSavedScreen = (targetScreen != nullptr);
    if (!targetScreen) {
        targetScreen = QGuiApplication::primaryScreen();
    }
    if (!targetScreen && !screens.isEmpty()) {
        targetScreen = screens.first();
    }

    QVariantMap out;
    if (!targetScreen) {
        out["hasPos"] = false;
        out["width"] = w;
        out["height"] = h;
        return out;
    }

    const QRect avail = targetScreen->availableGeometry();
    // Reserve ~40px vertically for native title bar / window borders so controls stay reachable
    const int maxW = qMax(minW, avail.width());
    const int maxH = qMax(minH, avail.height() - 40);
    if (avail.width() > 0 && w > maxW) w = maxW;
    if (avail.height() > 0 && h > maxH) h = maxH;

    if (matchedSavedScreen) {
        const int clampedX = qBound(avail.left(), x, qMax(avail.left(), avail.right() - w + 1));
        const int clampedY = qBound(avail.top(), y, qMax(avail.top(), avail.bottom() - h + 1));
        out["hasPos"] = true;
        out["x"] = clampedX;
        out["y"] = clampedY;
    } else {
        out["hasPos"] = false;
    }

    out["width"] = w;
    out["height"] = h;
    return out;
}

// ---------------------------------------------------------------------------
// Photo Collage Maker (Phase 1 & Phase 2)
// ---------------------------------------------------------------------------

void AppController::pushCollageUndoSnapshot() {
    if (m_collageLayout.nodes.isEmpty()) return;
    m_collageUndoStack.push_back(m_collageLayout);
    if (m_collageUndoStack.size() > 40) {
        m_collageUndoStack.removeFirst();
    }
    m_collageRedoStack.clear();
}

void AppController::syncCollageNodesVariant() {
    m_collageNodesVariant.clear();
    m_collageNodesVariant.reserve(m_collageLayout.nodes.size());
    for (const CollageNode& node : m_collageLayout.nodes) {
        m_collageNodesVariant.push_back(node.toVariantMap());
    }
}

void AppController::syncCollagePhotosVariant() {
    m_collagePhotosVariant.clear();
    m_collagePhotosVariant.reserve(m_collagePhotos.size());
    for (const CollagePhoto& p : m_collagePhotos) {
        QVariantMap m;
        m[QStringLiteral("mediaId")] = p.mediaId;
        m[QStringLiteral("fullPath")] = p.fullPath;
        m[QStringLiteral("filename")] = p.filename;
        m[QStringLiteral("thumbUrl")] = p.thumbUrl;
        m[QStringLiteral("rotation")] = p.rotation;
        m_collagePhotosVariant.push_back(m);
    }
}

// Initializes a fresh collage workspace from `m_selectionTray`:
// 1. Clears prior photos, layout, and undo/redo stacks, skipping video items (counting them in `m_collageSkippedVideos`).
// 2. Hydrates authoritative paths, dimensions, rotation, average color, edit stack, date, and fingerprint
//    from SQLite, falling back to 1600x1200 dimensions and generating thumbnail URLs + date/name captions.
// 3. Computes the aggregate average color, seeds the layout PRNG, resets export state, and notifies QML.
int AppController::prepareCollageFromTray() {
    m_collagePhotos.clear();
    m_collageUndoStack.clear();
    m_collageRedoStack.clear();
    m_collageLayout = CollageLayoutResult{};
    m_collageNodesVariant.clear();
    m_collageSkippedVideos = 0;

    for (const QVariant& itemVar : m_selectionTray) {
        const QVariantMap item = itemVar.toMap();
        const int mediaType = item.value(QStringLiteral("mediaType"), 0).toInt();
        if (mediaType != 0) {
            ++m_collageSkippedVideos;
            continue;
        }

        const qint64 mediaId = item.value(QStringLiteral("id")).toLongLong();
        CollagePhoto photo;
        photo.mediaId = mediaId;
        photo.fullPath = item.value(QStringLiteral("fullPath")).toString();
        photo.filename = item.value(QStringLiteral("filename")).toString();
        photo.thumbUrl = item.value(QStringLiteral("thumbUrl")).toString();
        photo.rotation = item.value(QStringLiteral("rotation"), 0).toInt();
        photo.width = item.value(QStringLiteral("width"), 0).toInt();
        photo.height = item.value(QStringLiteral("height"), 0).toInt();

        qint64 dateTaken = 0;
        QString fileFingerprint;
        if (m_db && mediaId > 0) {
            const MediaRecord rec = m_db->getMediaById(mediaId);
            if (rec.id > 0) {
                if (!rec.fullPath.isEmpty()) photo.fullPath = rec.fullPath;
                if (!rec.filename.isEmpty()) photo.filename = rec.filename;
                if (rec.width > 0 && rec.height > 0) {
                    photo.width = rec.width;
                    photo.height = rec.height;
                }
                photo.rotation = rec.rotation;
                photo.avgColor = rec.avgColor;
                photo.editStackJson = rec.editStackJson;
                dateTaken = rec.dateTaken;
                fileFingerprint = rec.fileFingerprint;
            }
        }

        if (photo.fullPath.isEmpty()) continue;
        if (photo.width <= 0 || photo.height <= 0) {
            photo.width = 1600;
            photo.height = 1200;
        }
        if (photo.thumbUrl.isEmpty()) {
            photo.thumbUrl = ThumbnailProvider::buildThumbUrl(photo.fullPath, fileFingerprint);
        }

        if (dateTaken > 0) {
            photo.caption = QDateTime::fromSecsSinceEpoch(dateTaken).date().toString(QStringLiteral("d MMM yyyy"));
        } else {
            photo.caption = QFileInfo(photo.filename.isEmpty() ? photo.fullPath : photo.filename).completeBaseName();
        }

        m_collagePhotos.push_back(std::move(photo));
    }

    syncCollagePhotosVariant();
    m_collageAvgColor = CollageEngine::computeAverageColor(m_collagePhotos);
    m_collageSeed = static_cast<quint32>(QDateTime::currentMSecsSinceEpoch() & 0xFFFFFFFFu);
    if (m_collageSeed == 0) m_collageSeed = 1;

    m_collageExportStatus.clear();
    m_collageExportProgress = 0.0;
    m_collageExportLastPath.clear();
    emit collageExportChanged();
    emit collageChanged();
    return m_collagePhotos.size();
}

void AppController::regenerateCollageLayout(const QVariantMap& settingsMap, bool newSeed, bool recordUndo) {
    if (recordUndo && !m_collageLayout.nodes.isEmpty()) {
        pushCollageUndoSnapshot();
    }
    if (newSeed) {
        m_collageSeed = m_collageSeed * 1664525u + 1013904223u;
        if (m_collageSeed == 0) m_collageSeed = 1;
    }

    CollageSettings settings = CollageSettings::fromVariantMap(settingsMap);
    settings.seed = m_collageSeed;

    m_collageLayout = CollageEngine::buildLayout(m_collagePhotos, settings);
    syncCollageNodesVariant();
    emit collageChanged();
}

void AppController::shuffleCollageOrder(const QVariantMap& settingsMap) {
    if (m_collagePhotos.size() > 1) {
        std::random_device rd;
        std::mt19937 gen(rd());
        std::shuffle(m_collagePhotos.begin(), m_collagePhotos.end(), gen);
        syncCollagePhotosVariant();
    }
    regenerateCollageLayout(settingsMap, true, true);
}

void AppController::updateCollageNodeTransform(int index, double x, double y,
                                               double width, double height,
                                               double angleDeg, bool recordUndo) {
    if (index < 0 || index >= m_collageLayout.nodes.size()) return;
    if (recordUndo) {
        pushCollageUndoSnapshot();
    }
    CollageNode& node = m_collageLayout.nodes[index];
    node.x = x;
    node.y = y;
    node.width = std::clamp(width, 40.0, CollageEngine::SHEET_UNITS * 1.4);
    node.height = std::clamp(height, 40.0, CollageEngine::SHEET_UNITS * 1.4);
    node.angleDeg = angleDeg;
    syncCollageNodesVariant();
    emit collageChanged();
}

int AppController::bringCollageNodeToFront(int index) {
    const int n = m_collageLayout.nodes.size();
    if (index < 0 || index >= n) return index;
    if (index == n - 1) return index;
    pushCollageUndoSnapshot();
    CollageNode item = m_collageLayout.nodes.takeAt(index);
    m_collageLayout.nodes.push_back(std::move(item));
    syncCollageNodesVariant();
    emit collageChanged();
    return n - 1;
}

int AppController::sendCollageNodeToBack(int index) {
    const int n = m_collageLayout.nodes.size();
    if (index < 0 || index >= n) return index;
    if (index == 0) return index;
    pushCollageUndoSnapshot();
    CollageNode item = m_collageLayout.nodes.takeAt(index);
    m_collageLayout.nodes.prepend(std::move(item));
    syncCollageNodesVariant();
    emit collageChanged();
    return 0;
}

void AppController::snapCollageNodeRotation(int index, double angleDeg) {
    if (index < 0 || index >= m_collageLayout.nodes.size()) return;
    pushCollageUndoSnapshot();
    m_collageLayout.nodes[index].angleDeg = angleDeg;
    syncCollageNodesVariant();
    emit collageChanged();
}

void AppController::swapCollageNodes(int indexA, int indexB) {
    const int n = m_collageLayout.nodes.size();
    if (indexA < 0 || indexA >= n || indexB < 0 || indexB >= n || indexA == indexB) return;
    pushCollageUndoSnapshot();
    CollageNode& a = m_collageLayout.nodes[indexA];
    CollageNode& b = m_collageLayout.nodes[indexB];
    std::swap(a.mediaId, b.mediaId);
    std::swap(a.fullPath, b.fullPath);
    std::swap(a.thumbUrl, b.thumbUrl);
    std::swap(a.caption, b.caption);
    std::swap(a.editStackJson, b.editStackJson);
    std::swap(a.photoRotation, b.photoRotation);
    syncCollageNodesVariant();
    emit collageChanged();
}

void AppController::removeCollageNode(int index) {
    if (index < 0 || index >= m_collageLayout.nodes.size()) return;
    pushCollageUndoSnapshot();
    m_collageLayout.nodes.removeAt(index);
    syncCollageNodesVariant();
    emit collageChanged();
}

void AppController::undoCollage() {
    if (m_collageUndoStack.isEmpty()) return;
    m_collageRedoStack.push_back(m_collageLayout);
    m_collageLayout = m_collageUndoStack.takeLast();
    syncCollageNodesVariant();
    emit collageChanged();
}

void AppController::redoCollage() {
    if (m_collageRedoStack.isEmpty()) return;
    m_collageUndoStack.push_back(m_collageLayout);
    m_collageLayout = m_collageRedoStack.takeLast();
    syncCollageNodesVariant();
    emit collageChanged();
}

// Renders and saves the current collage asynchronously:
// 1. Guards against concurrent exports, normalizes the output path/extension (defaulting to `.jpg`),
//    verifies nodes exist, and resolves background photo rotation/edits or average-color fill.
// 2. Runs `CollageEngine::renderToImage` on a worker thread with queued progress updates and atomic
//    cancellation checks.
// 3. Commits the rendered PNG/JPEG atomically via `QSaveFile`, updates UI status, and triggers a
//    library scan if the file was saved inside a watched folder.
void AppController::startCollageExport(const QVariantMap& settingsMap, const QUrl& outputFileUrl,
                                       int outputWidth, int jpegQuality) {
    if (m_collageExportRunning) return;

    QString outPath = outputFileUrl.isLocalFile() ? outputFileUrl.toLocalFile() : outputFileUrl.toString();
    outPath = QDir::cleanPath(outPath.trimmed());
    if (outPath.isEmpty()) return;

    const QString suffix = QFileInfo(outPath).suffix().toLower();
    if (suffix != QStringLiteral("jpg") && suffix != QStringLiteral("jpeg") && suffix != QStringLiteral("png")) {
        outPath += QStringLiteral(".jpg");
    }

    if (m_collageLayout.nodes.isEmpty()) {
        m_collageExportStatus = QStringLiteral("No photos to render.");
        emit collageExportChanged();
        return;
    }

    CollageSettings settings = CollageSettings::fromVariantMap(settingsMap);
    // Resolve background photo rotation & edit stack from loaded tray photos
    if (settings.backgroundMode == QStringLiteral("image") && !settings.backgroundPhotoPath.isEmpty()) {
        for (const CollagePhoto& p : m_collagePhotos) {
            if (p.fullPath == settings.backgroundPhotoPath) {
                settings.backgroundPhotoRotation = p.rotation;
                settings.backgroundPhotoEditStack = p.editStackJson;
                break;
            }
        }
    }

    const QColor resolvedBg = (settings.backgroundMode == QStringLiteral("avgcolor"))
        ? m_collageAvgColor
        : settings.backgroundColor;
    const CollageLayoutResult layoutCopy = m_collageLayout;
    const int quality = std::clamp(jpegQuality, 60, 100);
    const int targetW = std::clamp(outputWidth, 640, 8192);

    m_collageCancelRequested.store(false);
    m_collageExportRunning = true;
    m_collageExportProgress = 0.0;
    m_collageExportStatus = QStringLiteral("Rendering collage...");
    m_collageExportLastPath.clear();
    emit collageExportChanged();

    MediaImageProvider* mediaProv = m_mediaProvider;

    (void)QtConcurrent::run(&m_jobPool, [this, layoutCopy, settings, resolvedBg, targetW, quality, outPath, mediaProv]() {
        auto progressCb = [this](int current, int total, const QString& status) {
            const double frac = (total > 0) ? (static_cast<double>(current) / static_cast<double>(total)) : 0.0;
            QMetaObject::invokeMethod(this, [this, frac, status]() {
                m_collageExportProgress = frac;
                m_collageExportStatus = status;
                emit collageExportChanged();
            }, Qt::QueuedConnection);
        };

        const QImage rendered = CollageEngine::renderToImage(
            layoutCopy, settings, resolvedBg, targetW, mediaProv, progressCb, m_collageCancelRequested);

        if (m_collageCancelRequested.load()) {
            QMetaObject::invokeMethod(this, [this]() {
                m_collageExportRunning = false;
                m_collageExportProgress = 0.0;
                m_collageExportStatus = QStringLiteral("Collage export cancelled.");
                emit collageExportChanged();
            }, Qt::QueuedConnection);
            return;
        }

        if (rendered.isNull()) {
            QMetaObject::invokeMethod(this, [this]() {
                m_collageExportRunning = false;
                m_collageExportStatus = QStringLiteral("Failed to render collage image.");
                emit collageExportChanged();
            }, Qt::QueuedConnection);
            return;
        }

        const QString ext = QFileInfo(outPath).suffix().toLower();
        const char* fmt = (ext == QStringLiteral("png")) ? "PNG" : "JPEG";

        QSaveFile outFile(outPath);
        bool ok = false;
        if (outFile.open(QIODevice::WriteOnly)) {
            if (rendered.save(&outFile, fmt, (ext == QStringLiteral("png")) ? -1 : quality)) {
                ok = outFile.commit();
            }
        }

        const QString finalDims = QStringLiteral("%1 × %2").arg(rendered.width()).arg(rendered.height());
        QMetaObject::invokeMethod(this, [this, ok, outPath, finalDims]() {
            m_collageExportRunning = false;
            m_collageExportProgress = ok ? 1.0 : 0.0;
            if (ok) {
                m_collageExportLastPath = outPath;
                m_collageExportStatus = QStringLiteral("Saved collage (%1) to %2")
                                            .arg(finalDims, QFileInfo(outPath).fileName());
                m_statusText = m_collageExportStatus;
                emit statusTextChanged();

                // If saved inside a watched folder, refresh the library so it appears right away
                if (m_db && m_scanner) {
                    const QString cleanOut = QDir::cleanPath(outPath);
                    const auto folders = m_db->getWatchedFolders();
                    for (const auto& wf : folders) {
                        const QString cleanWf = QDir::cleanPath(wf.path);
                        if (!cleanWf.isEmpty() && cleanOut.startsWith(cleanWf, Qt::CaseInsensitive)) {
                            m_scanner->scanAllWatchedFolders();
                            break;
                        }
                    }
                }
            } else {
                m_collageExportStatus = QStringLiteral("Could not save file: %1").arg(outPath);
            }
            emit collageExportChanged();
        }, Qt::QueuedConnection);
    });
}

void AppController::cancelCollageExport() {
    m_collageCancelRequested.store(true);
}

QVariantList AppController::collagePageFormats() const {
    QVariantList list;
    const auto formats = CollageEngine::pageFormats();
    for (const auto& f : formats) {
        QVariantMap m;
        m[QStringLiteral("key")] = f.key;
        m[QStringLiteral("label")] = f.label;
        m[QStringLiteral("description")] = f.description;
        m[QStringLiteral("display")] = f.description.isEmpty()
            ? f.label
            : QStringLiteral("%1 (%2)").arg(f.label, f.description);
        list.push_back(m);
    }
    return list;
}

QUrl AppController::defaultCollageSaveFolderUrl() const {
    QString dir = defaultImportFolder();
    if (dir.isEmpty() || !QDir(dir).exists()) {
        dir = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
    }
    if (dir.isEmpty()) {
        dir = QDir::homePath();
    }
    return QUrl::fromLocalFile(dir);
}

QString AppController::defaultCollageFilename() const {
    return QStringLiteral("Collage_%1.jpg")
        .arg(QDateTime::currentDateTime().toString(QStringLiteral("yyyy-MM-dd_HHmmss")));
}

// Populates `m_mapClusterModel` for the requested map scope and returns the resulting viewport bounds:
// - `"tray"` scope: iterates `m_selectionTray`, deduplicates IDs, backfills missing GPS coordinates
//   and flags from SQLite when needed, applies active visibility/star/video/search filters in-memory,
//   and constructs `GeotaggedMediaPoint` entries.
// - Library or `"collection"` scope: delegates directly to `DatabaseManager::getGeotaggedMedia`.
QVariantMap AppController::loadMapData(const QString& scope, qint64 collectionId,
                                       const QString& collectionType,
                                       bool starredOnly, bool videosOnly,
                                       bool showHidden, const QString& searchFilter) {
    QVector<GeotaggedMediaPoint> points;
    if (scope == QLatin1String("tray")) {
        QSet<qint64> seen;
        const QString trimmed = searchFilter.trimmed();
        for (const auto& v : m_selectionTray) {
            const QVariantMap m = v.toMap();
            const qint64 id = m.value(QStringLiteral("id")).toLongLong();
            if (id <= 0 || seen.contains(id)) continue;
            seen.insert(id);

            bool hasGps = m.value(QStringLiteral("hasGps")).toBool();
            double lat = m.value(QStringLiteral("gpsLat")).toDouble();
            double lon = m.value(QStringLiteral("gpsLon")).toDouble();
            MediaRecord dbRec;
            if ((!hasGps || (lat == 0.0 && lon == 0.0)) && m_db) {
                dbRec = m_db->getMediaById(id);
                if (dbRec.id > 0 && dbRec.hasGps) {
                    hasGps = true;
                    lat = dbRec.gpsLat;
                    lon = dbRec.gpsLon;
                }
            }
            if (!hasGps || (lat == 0.0 && lon == 0.0)) continue;

            const bool isStarred = dbRec.id > 0 ? dbRec.isStarred : m.value(QStringLiteral("isStarred")).toBool();
            const bool isHidden = dbRec.id > 0 ? dbRec.isHidden : m.value(QStringLiteral("isHidden")).toBool();
            const int mediaType = dbRec.id > 0 ? dbRec.mediaType : m.value(QStringLiteral("mediaType")).toInt();
            const QString filename = m.value(QStringLiteral("filename")).toString();
            const QString colName = m.value(QStringLiteral("collectionName")).toString();

            if (!showHidden && isHidden) continue;
            if (starredOnly && !isStarred) continue;
            if (videosOnly && mediaType != 1) continue;
            if (!trimmed.isEmpty() && !filename.contains(trimmed, Qt::CaseInsensitive)
                && !colName.contains(trimmed, Qt::CaseInsensitive)) {
                continue;
            }

            GeotaggedMediaPoint p;
            p.id = id;
            p.folderCollectionId = dbRec.id > 0 ? dbRec.folderCollectionId : m.value(QStringLiteral("collectionId")).toLongLong();
            p.collectionName = colName;
            p.fullPath = m.value(QStringLiteral("fullPath")).toString();
            p.filename = filename;
            p.mediaType = mediaType;
            p.width = m.value(QStringLiteral("width")).toInt();
            p.height = m.value(QStringLiteral("height")).toInt();
            p.fileSize = m.value(QStringLiteral("fileSize")).toLongLong();
            p.dateTaken = m.value(QStringLiteral("dateTaken")).toLongLong();
            p.rotation = dbRec.id > 0 ? dbRec.rotation : m.value(QStringLiteral("rotation")).toInt();
            p.isStarred = isStarred;
            p.isHidden = isHidden;
            p.editStackJson = dbRec.id > 0 ? dbRec.editStackJson : m.value(QStringLiteral("editStackJson")).toString();
            p.gpsLat = lat;
            p.gpsLon = lon;
            points.push_back(std::move(p));
        }
    } else if (m_db) {
        const qint64 effectiveColId = (scope == QLatin1String("collection") && collectionId > 0) ? collectionId : 0;
        const QString effectiveColType = effectiveColId > 0 ? collectionType : QString();
        points = m_db->getGeotaggedMedia(effectiveColId, effectiveColType, searchFilter,
                                         starredOnly, showHidden, videosOnly);
    }

    m_mapClusterModel.setPoints(std::move(points));
    return m_mapClusterModel.activeBounds();
}

void AppController::clearMapData() {
    m_mapClusterModel.clear();
}
