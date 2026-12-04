#include "AppController.h"

#include <QDesktopServices>
#include <QUrl>
#include <QUrlQuery>
#include <QFile>
#include <QFileInfo>
#include <QDir>
#include <QProcess>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSaveFile>
#include "MediaMetadataReader.h"
#include "EmailDraftBuilder.h"

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <psapi.h>
#elif defined(Q_OS_MACOS)
#include <mach/mach.h>
#elif defined(Q_OS_LINUX)
#include <unistd.h>
#endif

AppController::AppController(DatabaseManager* db, FolderScanner* scanner,
                             ThumbnailProvider* thumbs, MediaImageProvider* mediaProvider,
                             QObject* parent)
    : QObject(parent), m_db(db), m_scanner(scanner), m_thumbs(thumbs), m_mediaProvider(mediaProvider) {
    loadSettingsFromDisk();

    m_scanReloadTimer.setSingleShot(true);
    m_scanReloadTimer.setInterval(250);
    connect(&m_scanReloadTimer, &QTimer::timeout, this, &AppController::reloadLibrary);

    connect(m_scanner, &FolderScanner::scanStarted, this, [this](const QString& p) {
        m_statusText = tr("Scanning: ") + p;
        emit statusTextChanged();
    });
    connect(m_scanner, &FolderScanner::scanFinished, this, [this](int count) {
        m_statusText = tr("Scan complete (%1 items indexed)").arg(count);
        emit statusTextChanged();
        m_scanReloadTimer.start();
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
            [this](int imported, int skipped, const QString& destFolder, const QString& errorMessage) {
                m_androidImportRunning = false;
                m_androidImportProgress = errorMessage.isEmpty() ? 1.0 : 0.0;
                if (!errorMessage.isEmpty()) {
                    m_androidImportStatus = "Error: " + errorMessage;
                    m_statusText = tr("Android import failed: ") + errorMessage;
                } else {
                    m_androidImportStatus = QString("Import complete: %1 new file(s) copied, %2 duplicate(s) skipped.")
                                                .arg(imported).arg(skipped);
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
    QVariantList list;
    if (!m_db) return list;
    for (const auto& c : m_db->getCollections(m_showHidden, 3, false)) {
        if (c.type == "album") {
            QVariantMap m;
            m["id"] = c.id;
            m["name"] = c.name;
            m["itemCount"] = c.itemCount;
            list.push_back(m);
        }
    }
    return list;
}

QVariantList AppController::exportableCollections() const {
    QVariantList list;
    if (!m_db) return list;
    const auto cols = m_db->getCollections(m_showHidden, m_collectionSortMode, m_collectionSortReversed);
    for (const auto& c : cols) {
        if (c.itemCount <= 0) continue;
        QVariantMap m;
        m["id"] = c.id;
        m["type"] = c.type;
        m["name"] = c.name;
        m["itemCount"] = c.itemCount;
        m["label"] = (c.type == "album" ? QStringLiteral("🖼 ") : QStringLiteral("📁 "))
                     + c.name + QString(" (%1)").arg(c.itemCount);
        list.push_back(m);
    }
    return list;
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
        m_scanner->scanFolderAsync(path, scanMode == 2);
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
    m_scanner->scanAllWatchedFolders();
}

void AppController::refreshAndroidDevices() {
    m_androidDevices = AndroidMtpImporter::detectDevices();
    emit androidDevicesChanged();
}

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

void AppController::startAndroidImport(const QString& deviceId, const QString& albumFolderName, bool excludeDuplicates) {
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

    m_androidImporter.startImportAsync(deviceId, targetRoot, albumFolderName, excludeDuplicates, m_db);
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

    int linked = 0;
    for (const auto& v : m_selectionTray) {
        qint64 mediaId = v.toMap()["id"].toLongLong();
        if (mediaId > 0 && m_db->addMediaToCollection(albumId, mediaId)) {
            ++linked;
        }
    }
    m_statusText = tr("Created album \"%1\" with %2 item(s)").arg(trimmed).arg(linked);
    emit statusTextChanged();
    reloadLibrary();
}

void AppController::renameCollection(qint64 collectionId, const QString& collectionType, const QString& sourcePath, const QString& newName) {
    QString trimmed = newName.trimmed();
    if (trimmed.isEmpty() || collectionId <= 0) return;

    QString newSourcePath;
    if (collectionType == "folder" && !sourcePath.isEmpty()) {
        QFileInfo fi(sourcePath);
        QDir parentDir = fi.dir();
        QString targetPath = QDir::cleanPath(parentDir.absoluteFilePath(trimmed));
        if (targetPath != QDir::cleanPath(sourcePath)) {
            if (QFileInfo::exists(targetPath)) {
                m_statusText = tr("Cannot rename folder: destination already exists");
                emit statusTextChanged();
                return;
            }
            if (!parentDir.rename(fi.fileName(), trimmed)) {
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
        m_scanner->refreshWatchers();
        reloadLibrary();
    } else {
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
    m_db->updateCollectionDescription(collectionId, desc);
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
    int added = 0;
    for (const auto& v : mediaIds) {
        qint64 id = v.toLongLong();
        if (id > 0 && m_db->addMediaToCollection(albumId, id)) {
            ++added;
        }
    }
    m_statusText = tr("Added %1 item(s) to album").arg(added);
    emit statusTextChanged();
    reloadLibrary();
}

void AppController::addTrayToAlbum(qint64 albumId) {
    if (albumId <= 0 || m_selectionTray.isEmpty()) return;
    int added = 0;
    for (const auto& v : m_selectionTray) {
        qint64 id = v.toMap().value("id").toLongLong();
        if (id > 0 && m_db->addMediaToCollection(albumId, id)) {
            ++added;
        }
    }
    m_statusText = tr("Added %1 tray item(s) to album").arg(added);
    emit statusTextChanged();
    reloadLibrary();
}

void AppController::removeMediaListFromAlbum(qint64 albumId, const QVariantList& mediaIds) {
    if (albumId <= 0 || mediaIds.isEmpty()) return;
    int removed = 0;
    for (const auto& v : mediaIds) {
        qint64 id = v.toLongLong();
        if (id > 0 && m_db->removeMediaFromCollection(albumId, id)) {
            ++removed;
        }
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
}

void AppController::toggleStar(qint64 mediaId, bool currentStarred) {
    const bool nextStarred = !currentStarred;
    m_db->setMediaStarred(mediaId, nextStarred);
    if (m_starredOnly && !nextStarred) {
        auto affected = m_galleryModel.removeMediaById(mediaId);
        for (auto it = affected.cbegin(); it != affected.cend(); ++it) {
            m_collectionModel.updateCollectionItemCount(it.key(), it.value());
        }
    } else {
        m_galleryModel.updateMediaProperty(mediaId, "isStarred", nextStarred);
    }
}

void AppController::hideMedia(qint64 mediaId, bool hidden) {
    m_db->setMediaHidden(mediaId, hidden);
    if (hidden && !m_showHidden) {
        auto affected = m_galleryModel.removeMediaById(mediaId);
        for (auto it = affected.cbegin(); it != affected.cend(); ++it) {
            m_collectionModel.updateCollectionItemCount(it.key(), it.value());
        }
    } else {
        m_galleryModel.updateMediaProperty(mediaId, "isHidden", hidden);
    }
}

void AppController::saveEditStack(qint64 mediaId, const QString& editJson) {
    m_db->setMediaEditStack(mediaId, editJson);
    m_galleryModel.updateMediaProperty(mediaId, "editStackJson", editJson);
}

void AppController::locateOnDisk(const QString& fullPath) {
#ifdef Q_OS_WIN
    QProcess::startDetached("explorer.exe", {"/select,", QDir::toNativeSeparators(fullPath)});
#else
    QDesktopServices::openUrl(QUrl::fromLocalFile(QFileInfo(fullPath).absolutePath()));
#endif
}

void AppController::openInExternalPlayer(const QString& fullPath) {
    QDesktopServices::openUrl(QUrl::fromLocalFile(fullPath));
}

QVariantMap AppController::getMediaMetadata(const QString& fullPath, int mediaType) const {
    if (fullPath.isEmpty()) return {};
    return MediaMetadataReader::readMetadata(fullPath, mediaType);
}

void AppController::deleteFromDisk(qint64 mediaId, const QString& fullPath) {
    if (QFileInfo::exists(fullPath)) {
        if (!QFile::moveToTrash(fullPath)) {
            m_statusText = tr("Could not move \"%1\" to Recycle Bin / Trash.").arg(QFileInfo(fullPath).fileName());
            emit statusTextChanged();
            return;
        }
    }
    removeFromTray(mediaId);
    m_db->deleteMediaRecord(mediaId);
    m_statusText = tr("Moved \"%1\" to Recycle Bin / Trash.").arg(QFileInfo(fullPath).fileName());
    emit statusTextChanged();
    auto affected = m_galleryModel.removeMediaById(mediaId);
    for (auto it = affected.cbegin(); it != affected.cend(); ++it) {
        m_collectionModel.updateCollectionItemCount(it.key(), it.value());
    }
    emit albumsChanged();
}

void AppController::exportSelectionToFolder(const QUrl& destFolderUrl) {
    QString destDir = destFolderUrl.toLocalFile();
    if (destDir.isEmpty()) return;
    int exported = 0;
    for (const auto& v : m_selectionTray) {
        QVariantMap m = v.toMap();
        QString src = m["fullPath"].toString();
        QString dst = destDir + "/" + QFileInfo(src).fileName();
        if (QFile::copy(src, dst)) ++exported;
    }
    m_statusText = tr("Exported %1 photo(s) to %2").arg(exported).arg(destDir);
    emit statusTextChanged();
}

void AppController::emailSelection() {
    if (m_selectionTray.isEmpty()) return;

    m_statusText = tr("Preparing email draft for %1 item(s)...").arg(m_selectionTray.size());
    emit statusTextChanged();

    auto res = EmailDraftBuilder::buildDraftEml(m_selectionTray);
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
    auto paths = m_galleryModel.pathsNearY(contentY, viewportHeight);
    m_thumbs->preloadPaths(paths, 320);
}

void AppController::preloadMedia(const QStringList& filePaths) {
    if (m_mediaProvider && !filePaths.isEmpty()) {
        m_mediaProvider->preloadImages(filePaths);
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

    m_htmlExporter.exportCollectionAsync(galleryTitle.trimmed(), media, outPath, maxDimension, jpegQuality);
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

void AppController::reloadLibrary() {
    auto cols = m_db->getCollections(m_showHidden, m_collectionSortMode, m_collectionSortReversed);
    auto matchedCols = m_galleryModel.rebuild(m_db, cols, m_searchFilter, m_starredOnly,
                                              m_showHidden, m_videosOnly, m_geotaggedOnly,
                                              m_mediaSortMode, m_mediaSortReversed);
    const bool hasFilter = !m_searchFilter.trimmed().isEmpty() || m_starredOnly || m_videosOnly || m_geotaggedOnly;
    const bool groupByYear = m_groupByYear && (m_collectionSortMode == 0 || m_collectionSortMode == 1);
    m_collectionModel.setCollections(hasFilter ? matchedCols : cols, groupByYear);
    emit albumsChanged();
}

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
