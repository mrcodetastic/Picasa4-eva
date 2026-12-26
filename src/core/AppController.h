#pragma once

#include <QCache>
#include <QMutex>
#include <QObject>
#include <QSet>
#include <QThreadPool>
#include <QVariantList>
#include <atomic>
#include "db/DatabaseManager.h"
#include "scanner/FolderScanner.h"
#include "cache/ThumbnailProvider.h"
#include "cache/MediaImageProvider.h"
#include "models/CollectionTreeModel.h"
#include "models/UnifiedGalleryModel.h"
#include "models/MapClusterModel.h"
#include "core/AndroidMtpImporter.h"
#include "core/HtmlGalleryExporter.h"
#include "collage/CollageEngine.h"

class AppController : public QObject {
    Q_OBJECT
    Q_PROPERTY(CollectionTreeModel* collectionModel READ collectionModel CONSTANT)
    Q_PROPERTY(UnifiedGalleryModel* galleryModel READ galleryModel CONSTANT)
    Q_PROPERTY(MapClusterModel* mapClusterModel READ mapClusterModel CONSTANT)
    Q_PROPERTY(QVariantList watchedFolders READ watchedFolders NOTIFY watchedFoldersChanged)
    Q_PROPERTY(QVariantList albums READ albums NOTIFY albumsChanged)
    Q_PROPERTY(QVariantList diskFolders READ diskFolders NOTIFY albumsChanged)
    Q_PROPERTY(QVariantList exportableCollections READ exportableCollections NOTIFY albumsChanged)
    Q_PROPERTY(QStringList recentMoveFolders READ recentMoveFolders NOTIFY moveHistoryChanged)
    Q_PROPERTY(bool canUndoMove READ canUndoMove NOTIFY moveHistoryChanged)
    Q_PROPERTY(QString lastMoveDestFolder READ lastMoveDestFolder NOTIFY moveHistoryChanged)
    Q_PROPERTY(QString defaultImportFolder READ defaultImportFolder NOTIFY watchedFoldersChanged)
    Q_PROPERTY(bool defaultImportWritable READ defaultImportWritable NOTIFY watchedFoldersChanged)
    Q_PROPERTY(QVariantList androidDevices READ androidDevices NOTIFY androidDevicesChanged)
    Q_PROPERTY(bool androidImportRunning READ androidImportRunning NOTIFY androidImportChanged)
    Q_PROPERTY(QString androidImportStatus READ androidImportStatus NOTIFY androidImportChanged)
    Q_PROPERTY(double androidImportProgress READ androidImportProgress NOTIFY androidImportChanged)
    Q_PROPERTY(bool htmlExportRunning READ htmlExportRunning NOTIFY htmlExportChanged)
    Q_PROPERTY(QString htmlExportStatus READ htmlExportStatus NOTIFY htmlExportChanged)
    Q_PROPERTY(double htmlExportProgress READ htmlExportProgress NOTIFY htmlExportChanged)
    Q_PROPERTY(QString htmlExportLastPath READ htmlExportLastPath NOTIFY htmlExportChanged)
    Q_PROPERTY(QVariantList collageNodes READ collageNodes NOTIFY collageChanged)
    Q_PROPERTY(QVariantList collagePhotosList READ collagePhotosList NOTIFY collageChanged)
    Q_PROPERTY(double collagePageAspect READ collagePageAspect NOTIFY collageChanged)
    Q_PROPERTY(QString collageAvgColor READ collageAvgColor NOTIFY collageChanged)
    Q_PROPERTY(int collagePhotoCount READ collagePhotoCount NOTIFY collageChanged)
    Q_PROPERTY(int collageSkippedVideos READ collageSkippedVideos NOTIFY collageChanged)
    Q_PROPERTY(bool canUndoCollage READ canUndoCollage NOTIFY collageChanged)
    Q_PROPERTY(bool canRedoCollage READ canRedoCollage NOTIFY collageChanged)
    Q_PROPERTY(bool collageExportRunning READ collageExportRunning NOTIFY collageExportChanged)
    Q_PROPERTY(QString collageExportStatus READ collageExportStatus NOTIFY collageExportChanged)
    Q_PROPERTY(double collageExportProgress READ collageExportProgress NOTIFY collageExportChanged)
    Q_PROPERTY(QString collageExportLastPath READ collageExportLastPath NOTIFY collageExportChanged)
    Q_PROPERTY(QVariantList selectionTray READ selectionTray NOTIFY selectionTrayChanged)
    Q_PROPERTY(QString statusText READ statusText NOTIFY statusTextChanged)
    Q_PROPERTY(QString searchFilter READ searchFilter WRITE setSearchFilter NOTIFY filterChanged)
    Q_PROPERTY(bool starredOnly READ starredOnly WRITE setStarredOnly NOTIFY filterChanged)
    Q_PROPERTY(bool videosOnly READ videosOnly WRITE setVideosOnly NOTIFY filterChanged)
    Q_PROPERTY(bool geotaggedOnly READ geotaggedOnly WRITE setGeotaggedOnly NOTIFY filterChanged)
    Q_PROPERTY(bool showHidden READ showHidden WRITE setShowHidden NOTIFY filterChanged)
    Q_PROPERTY(int collectionSortMode READ collectionSortMode WRITE setCollectionSortMode NOTIFY sortChanged)
    Q_PROPERTY(bool collectionSortReversed READ collectionSortReversed WRITE setCollectionSortReversed NOTIFY sortChanged)
    Q_PROPERTY(bool groupByYear READ groupByYear WRITE setGroupByYear NOTIFY sortChanged)
    Q_PROPERTY(int mediaSortMode READ mediaSortMode WRITE setMediaSortMode NOTIFY sortChanged)
    Q_PROPERTY(bool mediaSortReversed READ mediaSortReversed WRITE setMediaSortReversed NOTIFY sortChanged)
    Q_PROPERTY(double uiFontScale READ uiFontScale WRITE setUiFontScale NOTIFY uiFontScaleChanged)
    Q_PROPERTY(QString databasePath READ databasePath CONSTANT)

public:
    explicit AppController(DatabaseManager* db, FolderScanner* scanner,
                           ThumbnailProvider* thumbs, MediaImageProvider* mediaProvider,
                           QObject* parent = nullptr);
    ~AppController() override;

    void shutdownBackgroundJobs();

    CollectionTreeModel* collectionModel() { return &m_collectionModel; }
    UnifiedGalleryModel* galleryModel() { return &m_galleryModel; }
    MapClusterModel* mapClusterModel() { return &m_mapClusterModel; }
    QVariantList watchedFolders() const;
    QVariantList albums() const;
    QVariantList diskFolders() const;
    QVariantList exportableCollections() const;
    QStringList recentMoveFolders() const { return m_recentMoveFolders; }
    bool canUndoMove() const { return !m_moveUndoStack.isEmpty(); }
    QString lastMoveDestFolder() const { return m_recentMoveFolders.isEmpty() ? QString() : m_recentMoveFolders.first(); }
    QString defaultImportFolder() const;
    bool defaultImportWritable() const;
    QVariantList androidDevices() const { return m_androidDevices; }
    bool androidImportRunning() const { return m_androidImportRunning; }
    QString androidImportStatus() const { return m_androidImportStatus; }
    double androidImportProgress() const { return m_androidImportProgress; }
    bool htmlExportRunning() const { return m_htmlExportRunning; }
    QString htmlExportStatus() const { return m_htmlExportStatus; }
    double htmlExportProgress() const { return m_htmlExportProgress; }
    QString htmlExportLastPath() const { return m_htmlExportLastPath; }
    QVariantList collageNodes() const { return m_collageNodesVariant; }
    QVariantList collagePhotosList() const { return m_collagePhotosVariant; }
    double collagePageAspect() const { return m_collageLayout.pageAspect; }
    QString collageAvgColor() const { return m_collageAvgColor.name(); }
    int collagePhotoCount() const { return m_collagePhotos.size(); }
    int collageSkippedVideos() const { return m_collageSkippedVideos; }
    bool canUndoCollage() const { return !m_collageUndoStack.isEmpty(); }
    bool canRedoCollage() const { return !m_collageRedoStack.isEmpty(); }
    bool collageExportRunning() const { return m_collageExportRunning; }
    QString collageExportStatus() const { return m_collageExportStatus; }
    double collageExportProgress() const { return m_collageExportProgress; }
    QString collageExportLastPath() const { return m_collageExportLastPath; }
    QVariantList selectionTray() const { return m_selectionTray; }
    QString statusText() const { return m_statusText; }
    QString databasePath() const { return m_db ? m_db->databasePath() : QString(); }

    QString searchFilter() const { return m_searchFilter; }
    void setSearchFilter(const QString& f);

    bool starredOnly() const { return m_starredOnly; }
    void setStarredOnly(bool s);

    bool videosOnly() const { return m_videosOnly; }
    void setVideosOnly(bool v);

    bool geotaggedOnly() const { return m_geotaggedOnly; }
    void setGeotaggedOnly(bool g);

    bool showHidden() const { return m_showHidden; }
    void setShowHidden(bool h);

    int collectionSortMode() const { return m_collectionSortMode; }
    void setCollectionSortMode(int mode);

    bool collectionSortReversed() const { return m_collectionSortReversed; }
    void setCollectionSortReversed(bool rev);

    bool groupByYear() const { return m_groupByYear; }
    void setGroupByYear(bool group);

    int mediaSortMode() const { return m_mediaSortMode; }
    void setMediaSortMode(int mode);

    bool mediaSortReversed() const { return m_mediaSortReversed; }
    void setMediaSortReversed(bool rev);

    double uiFontScale() const { return m_uiFontScale; }
    void setUiFontScale(double scale);

    // Folder Manager
    Q_INVOKABLE void addWatchedFolder(const QUrl& folderUrl, int scanMode);
    Q_INVOKABLE void updateWatchedFolderMode(const QString& path, int scanMode);
    Q_INVOKABLE void removeWatchedFolder(qint64 id);
    Q_INVOKABLE void relocateWatchedFolder(const QString& oldPath, const QUrl& newFolderUrl);
    Q_INVOKABLE void setDefaultImportFolder(qint64 id);
    Q_INVOKABLE void rescanAll();

    // Android MTP Import
    Q_INVOKABLE void refreshAndroidDevices();
    Q_INVOKABLE bool importAlbumNameExists(const QString& albumFolderName) const;
    Q_INVOKABLE void startAndroidImport(const QString& deviceId, const QString& albumFolderName, bool excludeDuplicates, bool deleteAfterImport = false);
    Q_INVOKABLE void cancelAndroidImport();

    // Collections & Albums
    Q_INVOKABLE void createAlbum(const QString& name);
    Q_INVOKABLE void createAlbumFromSelection(const QString& name);
    Q_INVOKABLE void renameCollection(qint64 collectionId, const QString& collectionType, const QString& sourcePath, const QString& newName);
    Q_INVOKABLE void deleteAlbum(qint64 albumId, const QString& albumName);
    Q_INVOKABLE void openCollectionOnDisk(const QString& sourcePath);
    Q_INVOKABLE void updateCollectionDescription(qint64 collectionId, const QString& desc);
    Q_INVOKABLE void setCollectionDate(qint64 collectionId, bool automatic, qint64 customDateEpoch);
    Q_INVOKABLE void setCollectionSort(qint64 collectionId, int sortMode, bool sortDesc);
    Q_INVOKABLE void addMediaToAlbum(qint64 albumId, qint64 mediaId);
    Q_INVOKABLE void addMediaListToAlbum(qint64 albumId, const QVariantList& mediaIds);
    Q_INVOKABLE void addTrayToAlbum(qint64 albumId);
    Q_INVOKABLE void removeMediaListFromAlbum(qint64 albumId, const QVariantList& mediaIds);

    // Media Actions
    Q_INVOKABLE void rotateMedia(qint64 mediaId, int deltaDegrees);
    Q_INVOKABLE void rotateMediaList(const QVariantList& mediaIds, int deltaDegrees);
    Q_INVOKABLE void toggleStar(qint64 mediaId, bool currentStarred);
    Q_INVOKABLE void toggleStarList(const QVariantList& items);
    Q_INVOKABLE void hideMedia(qint64 mediaId, bool hidden);
    Q_INVOKABLE void hideMediaList(const QVariantList& mediaIds, bool hidden);
    Q_INVOKABLE void setCollectionHidden(qint64 collectionId, bool hidden);
    Q_INVOKABLE void saveEditStack(qint64 mediaId, const QString& editJson);
    Q_INVOKABLE void locateOnDisk(const QString& fullPath);
    Q_INVOKABLE void openInExternalPlayer(const QString& fullPath);
    Q_INVOKABLE void deleteFromDisk(qint64 mediaId, const QString& fullPath);
    Q_INVOKABLE void deleteItemsFromDisk(const QVariantList& items);
    Q_INVOKABLE QVariantMap moveMediaToFolder(const QVariantList& mediaIds, const QString& destFolderPath, bool createIfMissing = false);
    Q_INVOKABLE QVariantMap moveMediaToNewSubfolder(const QVariantList& mediaIds, const QString& parentDirPath, const QString& newFolderName);
    Q_INVOKABLE void undoLastMove();
    Q_INVOKABLE QVariantMap createSubfolder(const QString& parentDirPath, const QString& newFolderName);
    Q_INVOKABLE QVariantMap mergeFolderInto(qint64 sourceCollectionId, const QString& sourceFolderPath, const QString& destFolderPath, bool trashEmptySource = true);
    Q_INVOKABLE bool deleteFolderOnDisk(qint64 collectionId, const QString& folderPath);
    Q_INVOKABLE QVariantMap inspectFolderForDelete(const QString& folderPath) const;
    Q_INVOKABLE QVariantMap previewOrganizeFolderByDate(qint64 collectionId, const QString& granularity) const;
    Q_INVOKABLE QVariantMap organizeFolderByDate(qint64 collectionId, const QString& sourceFolderPath, const QString& granularity);
    Q_INVOKABLE QString parentDirectoryOf(const QString& path) const;
    Q_INVOKABLE void exportSelectionToFolder(const QUrl& destFolderUrl);
    Q_INVOKABLE void exportItemsToFolder(const QVariantList& items, const QUrl& destFolderUrl);
    Q_INVOKABLE void emailSelection();
    Q_INVOKABLE void emailItems(const QVariantList& items);
    Q_INVOKABLE void shareItem(const QVariantMap& item);
    Q_INVOKABLE void shareItems(const QVariantList& items);
    // Share staging helpers; static so they can be unit-tested.
    static bool ensurePrivateDir(const QString& dirPath);
    static void cleanupOldShareTempDirs(const QString& rootShareDir, qint64 maxAgeSecs = 24 * 3600);
    static void cleanupLegacyShareTempDir(const QString& legacyRoot, qint64 maxAgeSecs = 24 * 3600);
    Q_INVOKABLE QVariantMap getMediaMetadata(const QString& fullPath, int mediaType);

    // Selection Tray
    Q_INVOKABLE void addToTray(const QVariantMap& mediaItem);
    Q_INVOKABLE void removeFromTray(qint64 mediaId);
    Q_INVOKABLE void toggleInTray(const QVariantMap& mediaItem);
    Q_INVOKABLE void clearTray();

    // Pre-loading & Utilities
    Q_INVOKABLE void preloadViewport(double contentY, double viewportHeight);
    Q_INVOKABLE void preloadMedia(const QStringList& filePaths);
    Q_INVOKABLE void setIdleThumbnailsPaused(bool paused);
    Q_INVOKABLE void setFastScrolling(bool fast);
    Q_INVOKABLE void setThumbnailScrollMode(int mode); // 0=normal (L1+L2+L3), 1=cache-only (L1+L2), 2=fast (L1 only)
    Q_INVOKABLE void openDatabaseFolder();
    Q_INVOKABLE QString vacuumThumbCache();
    Q_INVOKABLE void openExternalUrl(const QString& url);
    Q_INVOKABLE void reloadLibrary();
    void reloadLibrarySync();
    Q_INVOKABLE QVariantMap getMemoryStats() const;

    // HTML Gallery Export
    Q_INVOKABLE void startHtmlGalleryExport(qint64 collectionId, const QString& collectionType,
                                            const QString& galleryTitle, const QUrl& outputFileUrl,
                                            int maxDimension, int jpegQuality);
    Q_INVOKABLE void cancelHtmlGalleryExport();
    Q_INVOKABLE void openHtmlFileInBrowser(const QString& localFilePath);

    // Photo Collage Maker (Phase 1 & Phase 2)
    Q_INVOKABLE int prepareCollageFromTray();
    Q_INVOKABLE void regenerateCollageLayout(const QVariantMap& settings, bool newSeed = false, bool recordUndo = true);
    Q_INVOKABLE void shuffleCollageOrder(const QVariantMap& settings);
    Q_INVOKABLE void updateCollageNodeTransform(int index, double x, double y, double width, double height, double angleDeg, bool recordUndo = true);
    Q_INVOKABLE int bringCollageNodeToFront(int index);
    Q_INVOKABLE int sendCollageNodeToBack(int index);
    Q_INVOKABLE void snapCollageNodeRotation(int index, double angleDeg);
    Q_INVOKABLE void swapCollageNodes(int indexA, int indexB);
    Q_INVOKABLE void removeCollageNode(int index);
    Q_INVOKABLE void undoCollage();
    Q_INVOKABLE void redoCollage();
    Q_INVOKABLE void startCollageExport(const QVariantMap& settings, const QUrl& outputFileUrl,
                                        int outputWidth, int jpegQuality = 92);
    Q_INVOKABLE void cancelCollageExport();
    Q_INVOKABLE QVariantList collagePageFormats() const;
    Q_INVOKABLE QUrl defaultCollageSaveFolderUrl() const;
    Q_INVOKABLE QString defaultCollageFilename() const;

    // Map View
    Q_INVOKABLE QVariantMap loadMapData(const QString& scope, qint64 collectionId = 0,
                                        const QString& collectionType = {},
                                        bool starredOnly = false, bool videosOnly = false,
                                        bool showHidden = false, const QString& searchFilter = {});
    Q_INVOKABLE void clearMapData();

    // Persistent UI Settings (stored as settings.json in database folder)
    Q_INVOKABLE QVariantMap loadUiSettings() const;
    Q_INVOKABLE void saveUiSettings(const QVariantMap& patch);
    Q_INVOKABLE QVariantMap clampWindowGeometry(int x, int y, int width, int height, bool hasPos) const;

signals:
    void watchedFoldersChanged();
    void albumsChanged();
    void selectionTrayChanged();
    void statusTextChanged();
    void filterChanged();
    void sortChanged();
    void androidDevicesChanged();
    void androidImportChanged();
    void htmlExportChanged();
    void collageChanged();
    void collageExportChanged();
    void moveHistoryChanged();
    void moveFinished(const QVariantMap& result);
    void uiFontScaleChanged();
    void mediaMetadataReady(const QString& fullPath, const QVariantMap& metadata);

private:
    struct MoveUndoEntry {
        qint64 mediaId = 0;
        qint64 oldFolderCollectionId = 0;
        qint64 newFolderCollectionId = 0;
        QString oldFullPath;
        QString newFullPath;
        QString oldFilename;
        QString newFilename;
    };

    void pushCollageUndoSnapshot();
    void syncCollageNodesVariant();
    void syncCollagePhotosVariant();
    void recordRecentMoveFolder(const QString& folderPath);
    void rebuildCollectionCaches(const QVector<CollectionRecord>& cols);
    void applyReloadResult(const QVector<CollectionRecord>& cols,
                           const QHash<qint64, FilteredCollectionCount>* precomputedCounts);
    void updateCachedCollectionCounts(const QHash<qint64, int>& affectedCounts);
    bool hasPendingDiskOps() const { return m_pendingDeletes > 0 || m_pendingMoves > 0; }
    void suppressWatchForMutation();
    void scheduleWatchUnsuppress();
    QString settingsFilePath() const;
    void loadSettingsFromDisk();
    void writeSettingsToDisk() const;

    DatabaseManager* m_db;
    FolderScanner* m_scanner;
    ThumbnailProvider* m_thumbs;
    MediaImageProvider* m_mediaProvider;
    AndroidMtpImporter m_androidImporter;
    HtmlGalleryExporter m_htmlExporter;
    CollectionTreeModel m_collectionModel;
    UnifiedGalleryModel m_galleryModel;
    MapClusterModel m_mapClusterModel;
    QVariantList m_cachedAlbums;
    QVariantList m_cachedDiskFolders;
    QVariantList m_cachedExportableCollections;
    QVariantList m_selectionTray;
    QVariantList m_androidDevices;
    bool m_androidImportRunning = false;
    QString m_androidImportStatus;
    double m_androidImportProgress = 0.0;
    bool m_htmlExportRunning = false;
    QString m_htmlExportStatus;
    double m_htmlExportProgress = 0.0;
    QString m_htmlExportLastPath;
    QVector<CollagePhoto> m_collagePhotos;
    QVariantList m_collagePhotosVariant;
    CollageLayoutResult m_collageLayout;
    QVariantList m_collageNodesVariant;
    QVector<CollageLayoutResult> m_collageUndoStack;
    QVector<CollageLayoutResult> m_collageRedoStack;
    QColor m_collageAvgColor = QColor(QStringLiteral("#334155"));
    int m_collageSkippedVideos = 0;
    quint32 m_collageSeed = 1;
    bool m_collageExportRunning = false;
    QString m_collageExportStatus;
    double m_collageExportProgress = 0.0;
    QString m_collageExportLastPath;
    std::atomic_bool m_collageCancelRequested{false};
    QString m_statusText = "Ready";
    QString m_searchFilter;
    bool m_starredOnly = false;
    bool m_videosOnly = false;
    bool m_geotaggedOnly = false;
    bool m_showHidden = false;
    int m_collectionSortMode = 0;      // 0=Date, 1=Recent Changes, 2=Size, 3=Name
    bool m_collectionSortReversed = false;
    bool m_groupByYear = true;
    int m_mediaSortMode = 0;           // 0=Date, 1=Recent Changes, 2=Size, 3=Name
    bool m_mediaSortReversed = false;
    double m_uiFontScale = 1.0;
    QVariantMap m_uiSettings;
    QStringList m_recentMoveFolders;
    QVector<QVector<MoveUndoEntry>> m_moveUndoStack;
    QTimer m_scanReloadTimer;
    QTimer m_idleThumbTimer;
    QTimer m_watchUnsuppressTimer;
    int m_pendingDeletes = 0;
    int m_pendingMoves = 0;
    QMutex m_metadataMutex;
    QCache<QString, QVariantMap> m_metadataCache;
    QSet<QString> m_metadataInFlight;
    QThreadPool m_metadataPool;
    // Serialized off-UI-thread pools joined in shutdownBackgroundJobs().
    QThreadPool m_diskOpPool;
    QThreadPool m_reloadPool;
    std::atomic<uint64_t> m_reloadGeneration{0};
    // Not the global pool, so that the delete/share/collage jobs can be joined on shutdown.
    QThreadPool m_jobPool;
    std::atomic<bool> m_shuttingDown{false};
};
