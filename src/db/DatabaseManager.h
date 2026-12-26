#pragma once

#include <QObject>
#include <QSqlDatabase>
#include <QVariantList>
#include <QVariantMap>
#include <QVector>
#include <QString>
#include <QMutex>

struct CollectionRecord {
    qint64 id = 0;
    QString uid;
    QString type; // "folder", "album", "person", "project"
    QString name;
    qint64 displayDate = 0;
    bool hasCustomDate = false;
    qint64 customDate = 0;
    qint64 minDate = 0;
    qint64 maxDate = 0;
    QString description;
    QString sourcePath;
    int sortMode = 0;
    bool sortDesc = false;
    bool isHidden = false;
    int itemCount = 0;
    int gpsCount = 0;
};

struct MediaRecord {
    qint64 id = 0;
    qint64 folderCollectionId = 0;
    QString fullPath;
    QString filename;
    qint64 fileSize = 0;
    qint64 fileMtime = 0;
    int mediaType = 0; // 0 = Image, 1 = Video
    int width = 0;
    int height = 0;
    qint64 dateTaken = 0;
    quint32 avgColor = 0xFF333333;
    int rotation = 0;
    bool isStarred = false;
    bool isHidden = false;
    bool hasGps = false;
    double gpsLat = 0.0;
    double gpsLon = 0.0;
    bool isMissing = false;
    QString fileFingerprint;
    QString editStackJson;
    QString metadataJson;
};

struct GeotaggedMediaPoint {
    qint64 id = 0;
    qint64 folderCollectionId = 0;
    QString collectionName;
    QString fullPath;
    QString filename;
    int mediaType = 0;
    int width = 0;
    int height = 0;
    qint64 fileSize = 0;
    qint64 dateTaken = 0;
    int rotation = 0;
    bool isStarred = false;
    bool isHidden = false;
    QString editStackJson;
    QString fileFingerprint;
    double gpsLat = 0.0;
    double gpsLon = 0.0;
};

struct ThumbnailTarget {
    QString filePath;
    QString fileFingerprint;
};

struct FilteredCollectionCount {
    int flagMatchedCount = 0;
    int searchMatchedCount = 0;
    int flagGpsCount = 0;
    int searchGpsCount = 0;
};

struct WatchedFolderRecord {
    qint64 id = 0;
    QString path;
    int scanMode = 1; // 0=Disabled, 1=ScanOnce, 2=ScanAlways
    qint64 lastScannedAt = 0;
    bool isDefaultImport = false;
};

struct ExistingMediaInfo {
    qint64 fileSize = 0;
    qint64 fileMtime = 0;
    qint64 dateTaken = 0;
};

class DatabaseManager : public QObject {
    Q_OBJECT
public:
    static constexpr int CURRENT_SCHEMA_VERSION = 5;

    explicit DatabaseManager(QObject* parent = nullptr);
    ~DatabaseManager();

    bool initialize(const QString& dbPath);
    bool isSchemaIncompatible() const { return m_schemaIncompatible; }
    QString databasePath() const { return m_dbPath; }

    // Watched Folders
    QVector<WatchedFolderRecord> getWatchedFolders();
    qint64 upsertWatchedFolder(const QString& path, int scanMode);
    bool removeWatchedFolder(qint64 id);
    int relocateWatchedFolder(const QString& oldRootPath, const QString& newRootPath);
    bool setDefaultImportFolder(qint64 id);
    QString getDefaultImportFolder();

    // Collections
    qint64 upsertFolderCollection(const QString& folderPath, const QString& name, qint64 displayDate);
    qint64 findFolderCollection(const QString& folderPath, QString* outName = nullptr);
    qint64 createAlbum(const QString& name, const QString& description = {});
    QVector<CollectionRecord> getCollections(bool includeHidden = false, int sortMode = 0, bool reverseSort = false);
    QHash<qint64, FilteredCollectionCount> getFilteredCollectionCounts(const QString& searchFilter,
                                                                       bool starredOnly, bool showHidden,
                                                                       bool videosOnly, bool geotaggedOnly);
    bool updateCollectionDescription(qint64 collectionId, const QString& description);
    bool setCollectionCustomDate(qint64 collectionId, bool useCustomDate, qint64 customDateEpoch);
    QHash<qint64, QString> getCollectionDescriptions();
    bool renameCollection(qint64 collectionId, const QString& newName, const QString& newSourcePath = {});
    bool deleteAlbum(qint64 collectionId);
    bool deleteFolderCollection(qint64 collectionId);
    bool updateCollectionSort(qint64 collectionId, int sortMode, bool sortDesc);
    bool setCollectionHidden(qint64 collectionId, bool hidden);

    // Media Items
    qint64 upsertMediaItem(const MediaRecord& item);
    int upsertMediaItemsBatch(const QVector<MediaRecord>& items);
    QHash<QString, ExistingMediaInfo> getExistingMediaInfoInFolder(qint64 folderCollectionId);
    bool moveMediaItem(qint64 mediaId, qint64 destFolderCollectionId, const QString& newFullPath, const QString& newFilename);
    bool hasFingerprint(const QString& fingerprint, qint64 fileSize);
    int removeMissingMediaInFolder(qint64 folderCollectionId, const QSet<QString>& existingFilenames);
    int markMissingFoldersUnderRoot(const QString& rootPath, const QSet<QString>& existingDirPaths);
    int reattachMissingMediaToFreshCopies();
    QVector<MediaRecord> getMediaForCollection(qint64 collectionId, const QString& collectionType,
                                               const QString& searchFilter = {}, bool starredOnly = false,
                                               bool showHidden = false, int sortMode = 0, bool sortDesc = false,
                                               bool videosOnly = false, bool geotaggedOnly = false);
    QVector<GeotaggedMediaPoint> getGeotaggedMedia(qint64 collectionId = 0, const QString& collectionType = {},
                                                   const QString& searchFilter = {}, bool starredOnly = false,
                                                   bool showHidden = false, bool videosOnly = false);
    MediaRecord getMediaById(qint64 mediaId);
    MediaRecord getMediaByPath(const QString& fullPath);
    int getTotalIndexedMediaCount();
    QStringList getAllActiveMediaPaths();
    QVector<ThumbnailTarget> getAllActiveMediaThumbTargets();

    // Collection Members (Albums / People / Projects)
    bool addMediaToCollection(qint64 collectionId, qint64 mediaId);
    int addMediaListToCollection(qint64 collectionId, const QVector<qint64>& mediaIds);
    bool removeMediaFromCollection(qint64 collectionId, qint64 mediaId);
    int removeMediaListFromCollection(qint64 collectionId, const QVector<qint64>& mediaIds);

    // Edits & Flags
    bool setMediaRotation(qint64 mediaId, int rotation);
    QHash<qint64, int> rotateMediaBatch(const QVector<qint64>& mediaIds, int deltaDegrees);
    bool setMediaStarred(qint64 mediaId, bool starred);
    bool setMediaStarredBatch(const QVector<QPair<qint64, bool>>& updates);
    bool setMediaHidden(qint64 mediaId, bool hidden);
    bool setMediaHiddenBatch(const QVector<qint64>& mediaIds, bool hidden);
    bool setMediaEditStack(qint64 mediaId, const QString& editStackJson);
    bool setMediaMetadataJson(qint64 mediaId, const QString& metadataJson);
    bool setMediaMetadataAndGps(qint64 mediaId, const QString& metadataJson,
                                bool hasGps, double gpsLat, double gpsLon);
    bool deleteMediaRecord(qint64 mediaId);

private:
    QSqlDatabase openConnection(const QString& connectionName);
    bool runMigrations(QSqlDatabase& db);
    struct GoneFileCheck;
    struct UpsertStatements;
    void probeReattachCandidates(const QVector<MediaRecord>& items, GoneFileCheck& gone);
    qint64 upsertMediaItemUnlocked(QSqlDatabase& db, const MediaRecord& item, const GoneFileCheck& gone,
                                   UpsertStatements& stmts);

    QString m_dbPath;
    bool m_schemaIncompatible = false;
    QMutex m_writeMutex;
};
