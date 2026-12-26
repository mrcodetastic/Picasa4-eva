#include "DatabaseManager.h"

#include <QSqlQuery>
#include <QSqlError>
#include <QUuid>
#include <QDateTime>
#include <QDir>
#include <QFileInfo>
#include <QCoreApplication>
#include <QThread>
#include <QDebug>
#include <QHash>
#include <QSet>

#include <algorithm>
#include <filesystem>
#include <system_error>

namespace {
// Not LIKE: '%' and '_' are legal in folder names, and LIKE ignores ASCII case.
QString pathPrefixMatchSql(const QString& column, const QString& placeholder) {
    QString sql = QStringLiteral("substr(%1, 1, length(%2)) = %2").arg(column, placeholder);
#ifdef Q_OS_WIN
    sql += QStringLiteral(" COLLATE NOCASE");
#endif
    return sql;
}

// length() in SQL counts characters; QString::size() counts UTF-16 units.
QString pathAfterPrefixSql(const QString& column, const QString& placeholder) {
    return QStringLiteral("substr(%1, length(%2) + 1)").arg(column, placeholder);
}

// Merges leftover rows of vanished folders at the paths the renamed tree takes into that tree.
bool absorbStaleFolderRows(QSqlDatabase& db, qint64 collectionId, const QString& oldPath, const QString& newPath) {
    const QString oldPrefix = oldPath.endsWith('/') ? oldPath : (oldPath + "/");
    const QString newPrefix = newPath.endsWith('/') ? newPath : (newPath + "/");

    struct StaleRow {
        qint64 id = 0;
        QString path;
        bool hasUserMetadata = false;
    };
    QVector<StaleRow> staleRows;
    {
        QSqlQuery sel(db);
        sel.prepare("SELECT id, source_path, "
                    "COALESCE(description, '') != '' OR custom_date IS NOT NULL OR COALESCE(is_hidden, 0) != 0 "
                    "FROM collections WHERE type = 'folder' AND id != :id AND (source_path = :newPath OR " +
                    pathPrefixMatchSql("source_path", ":newPref") + ")");
        sel.bindValue(":id", collectionId);
        sel.bindValue(":newPath", newPath);
        sel.bindValue(":newPref", newPrefix);
        if (!sel.exec()) return false;
        while (sel.next()) {
            StaleRow row;
            row.id = sel.value(0).toLongLong();
            row.path = sel.value(1).toString();
            row.hasUserMetadata = sel.value(2).toInt() != 0;
            staleRows.push_back(row);
        }
    }

    for (const StaleRow& stale : staleRows) {
        qint64 heirId = collectionId;
        if (stale.path != newPath) {
            QSqlQuery heir(db);
            heir.prepare("SELECT id FROM collections WHERE source_path = :p");
            heir.bindValue(":p", oldPrefix + stale.path.mid(newPrefix.size()));
            if (!heir.exec()) return false;
            if (!heir.next()) continue;
            heirId = heir.value(0).toLongLong();
            // Case-only rename on Windows: this is the folder's own live subfolder, not a leftover.
            if (heirId == stale.id) continue;
        }
        if (stale.hasUserMetadata) {
            qWarning() << "renameCollection: a library entry with a description, custom date or hidden flag already exists at"
                       << stale.path;
            return false;
        }

        QSqlQuery q(db);
        q.prepare("UPDATE media_items SET folder_collection_id = :heir WHERE folder_collection_id = :stale");
        q.bindValue(":heir", heirId);
        q.bindValue(":stale", stale.id);
        if (!q.exec()) return false;

        q.prepare("DELETE FROM collections WHERE id = :stale");
        q.bindValue(":stale", stale.id);
        if (!q.exec()) return false;
    }
    return true;
}
void scheduleThreadConnectionCleanup(const QString& conn) {
    QThread* cur = QThread::currentThread();
    QCoreApplication* app = QCoreApplication::instance();
    if (!cur || !app || cur == app->thread()) return;
    static thread_local QSet<QString> registered;
    if (registered.contains(conn)) return;
    registered.insert(conn);
    QObject::connect(cur, &QThread::finished, cur, [conn]() {
        if (QSqlDatabase::contains(conn)) {
            QSqlDatabase::removeDatabase(conn);
        }
    }, Qt::DirectConnection);
}
}

DatabaseManager::DatabaseManager(QObject* parent) : QObject(parent) {}

DatabaseManager::~DatabaseManager() {}

QSqlDatabase DatabaseManager::openConnection(const QString& connectionName) {
    QString conn = connectionName + "_" + QString::number(reinterpret_cast<quintptr>(QThread::currentThreadId()));
    if (QSqlDatabase::contains(conn)) {
        {
            QSqlDatabase existing = QSqlDatabase::database(conn);
            if (existing.databaseName() == m_dbPath) {
                return existing;
            }
            existing.close();
        }
        QSqlDatabase::removeDatabase(conn);
    }
    QSqlDatabase db = QSqlDatabase::addDatabase("QSQLITE", conn);
    scheduleThreadConnectionCleanup(conn);
    db.setDatabaseName(m_dbPath);
    if (!db.open()) {
        qWarning() << "Failed to open SQLite DB:" << db.lastError().text();
        return db;
    }
    QSqlQuery q(db);
    q.exec("PRAGMA busy_timeout = 5000;");
    q.exec("PRAGMA synchronous = NORMAL;");
    q.exec("PRAGMA temp_store = MEMORY;");
    q.exec("PRAGMA mmap_size = 268435456;");
    q.exec("PRAGMA foreign_keys = ON;");
    return db;
}

bool DatabaseManager::initialize(const QString& dbPath) {
    m_dbPath = dbPath;
    m_schemaIncompatible = false;
    QFileInfo fi(dbPath);
    QDir().mkpath(fi.absolutePath());
    QSqlDatabase db = openConnection("init");
    if (!db.isOpen()) return false;
    QSqlQuery q(db);
    q.exec("PRAGMA journal_mode = WAL;");

    // Check if this is an existing database (has any user tables)
    int existingTableCount = 0;
    if (q.exec("SELECT COUNT(*) FROM sqlite_master WHERE type = 'table' AND name NOT LIKE 'sqlite_%';") && q.next()) {
        existingTableCount = q.value(0).toInt();
    }

    if (existingTableCount > 0) {
        QSqlQuery verQuery(db);
        bool ok = false;
        int dbVersion = 0;
        if (verQuery.exec("SELECT value FROM schema_meta WHERE key = 'schema_version' LIMIT 1;") && verQuery.next()) {
            dbVersion = verQuery.value(0).toString().toInt(&ok);
        }
        if (!ok || dbVersion < CURRENT_SCHEMA_VERSION) {
            qWarning() << "Incompatible database schema version. Found:" << (ok ? dbVersion : -1)
                       << "Expected >=" << CURRENT_SCHEMA_VERSION;
            m_schemaIncompatible = true;
            return false;
        }
    }

    return runMigrations(db);
}

bool DatabaseManager::runMigrations(QSqlDatabase& db) {
    QSqlQuery q(db);
    const QStringList statements = {
        R"(CREATE TABLE IF NOT EXISTS schema_meta (
            key TEXT PRIMARY KEY,
            value TEXT NOT NULL
        );)",
        R"(CREATE TABLE IF NOT EXISTS watched_folders (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            path TEXT UNIQUE NOT NULL,
            scan_mode INTEGER NOT NULL DEFAULT 1,
            last_scanned_at INTEGER DEFAULT 0,
            is_default_import INTEGER DEFAULT 0
        );)",
        R"(CREATE TABLE IF NOT EXISTS collections (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            uid TEXT UNIQUE NOT NULL,
            type TEXT NOT NULL,
            name TEXT NOT NULL,
            display_date INTEGER NOT NULL DEFAULT 0,
            custom_date INTEGER DEFAULT NULL,
            description TEXT DEFAULT '',
            source_path TEXT UNIQUE,
            sort_mode INTEGER DEFAULT 0,
            sort_desc INTEGER DEFAULT 0,
            is_hidden INTEGER DEFAULT 0
        );)",
        R"(CREATE TABLE IF NOT EXISTS media_items (
            id INTEGER PRIMARY KEY AUTOINCREMENT,
            folder_collection_id INTEGER NOT NULL,
            filename TEXT NOT NULL,
            full_path TEXT UNIQUE NOT NULL,
            file_size INTEGER NOT NULL DEFAULT 0,
            file_mtime INTEGER NOT NULL DEFAULT 0,
            media_type INTEGER NOT NULL DEFAULT 0,
            width INTEGER DEFAULT 0,
            height INTEGER DEFAULT 0,
            date_taken INTEGER NOT NULL DEFAULT 0,
            avg_color INTEGER DEFAULT 4281545523,
            rotation INTEGER DEFAULT 0,
            is_starred INTEGER DEFAULT 0,
            is_hidden INTEGER DEFAULT 0,
            has_gps INTEGER DEFAULT 0,
            gps_lat REAL DEFAULT 0.0,
            gps_lon REAL DEFAULT 0.0,
            is_missing INTEGER DEFAULT 0,
            missing_since INTEGER DEFAULT 0,
            file_fingerprint TEXT DEFAULT '',
            edit_stack_json TEXT DEFAULT '{}',
            metadata_json TEXT DEFAULT '',
            FOREIGN KEY(folder_collection_id) REFERENCES collections(id) ON DELETE CASCADE
        );)",
        R"(CREATE TABLE IF NOT EXISTS collection_members (
            collection_id INTEGER NOT NULL,
            media_id INTEGER NOT NULL,
            custom_order INTEGER DEFAULT 0,
            metadata_json TEXT DEFAULT '{}',
            PRIMARY KEY (collection_id, media_id),
            FOREIGN KEY(collection_id) REFERENCES collections(id) ON DELETE CASCADE,
            FOREIGN KEY(media_id) REFERENCES media_items(id) ON DELETE CASCADE
        );)",
        R"(CREATE INDEX IF NOT EXISTS idx_media_folder ON media_items(folder_collection_id);)",
        R"(CREATE INDEX IF NOT EXISTS idx_media_date ON media_items(date_taken);)",
        R"(CREATE INDEX IF NOT EXISTS idx_collections_type_date ON collections(type, display_date DESC);)",
        R"(CREATE INDEX IF NOT EXISTS idx_media_fingerprint ON media_items(file_fingerprint, file_size);)",
        R"(CREATE INDEX IF NOT EXISTS idx_media_folder_active_stats ON media_items(folder_collection_id, date_taken DESC, file_mtime, file_size) WHERE is_hidden = 0 AND is_missing = 0;)",
        R"(CREATE INDEX IF NOT EXISTS idx_media_folder_scan ON media_items(folder_collection_id, filename, file_size, file_mtime, date_taken) WHERE is_missing = 0;)",
        R"(CREATE INDEX IF NOT EXISTS idx_media_missing_fp ON media_items(file_fingerprint, file_size, id) WHERE is_missing = 1;)",
        R"(CREATE INDEX IF NOT EXISTS idx_collection_members_media ON collection_members(media_id);)",
        R"(CREATE INDEX IF NOT EXISTS idx_media_starred ON media_items(folder_collection_id) WHERE is_starred = 1 AND is_missing = 0;)",
        R"(CREATE INDEX IF NOT EXISTS idx_media_videos ON media_items(folder_collection_id) WHERE media_type = 1 AND is_missing = 0;)",
        R"(CREATE INDEX IF NOT EXISTS idx_media_gps ON media_items(folder_collection_id) WHERE has_gps = 1 AND is_missing = 0;)",
        R"(CREATE INDEX IF NOT EXISTS idx_media_gps_coords ON media_items(gps_lat, gps_lon) WHERE has_gps = 1 AND is_missing = 0;)"
    };

    for (const auto& sql : statements) {
        if (!q.exec(sql)) {
            qWarning() << "Schema init failed:" << q.lastError().text() << "SQL:" << sql;
            return false;
        }
    }

    // Additive migration: ensure missing_since exists on pre-existing databases
    bool hasMissingSince = false;
    if (q.exec("PRAGMA table_info(media_items);")) {
        while (q.next()) {
            if (q.value(1).toString() == QLatin1String("missing_since")) {
                hasMissingSince = true;
                break;
            }
        }
    }
    if (!hasMissingSince) {
        if (!q.exec("ALTER TABLE media_items ADD COLUMN missing_since INTEGER DEFAULT 0;")) {
            qWarning() << "Failed to add missing_since column:" << q.lastError().text();
            return false;
        }
    }

    q.prepare("INSERT OR IGNORE INTO schema_meta (key, value) VALUES ('schema_version', :v);");
    q.bindValue(":v", QString::number(CURRENT_SCHEMA_VERSION));
    if (!q.exec()) {
        qWarning() << "Failed to write schema_version:" << q.lastError().text();
        return false;
    }
    return true;
}

QVector<WatchedFolderRecord> DatabaseManager::getWatchedFolders() {
    QVector<WatchedFolderRecord> res;
    QSqlDatabase db = openConnection("read");
    QSqlQuery q(db);
    q.exec("SELECT id, path, scan_mode, last_scanned_at, is_default_import FROM watched_folders ORDER BY path ASC;");
    while (q.next()) {
        WatchedFolderRecord r;
        r.id = q.value(0).toLongLong();
        r.path = q.value(1).toString();
        r.scanMode = q.value(2).toInt();
        r.lastScannedAt = q.value(3).toLongLong();
        r.isDefaultImport = q.value(4).toInt() != 0;
        res.push_back(r);
    }
    return res;
}

qint64 DatabaseManager::upsertWatchedFolder(const QString& path, int scanMode) {
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    QSqlQuery q(db);
    QString norm = QDir::cleanPath(path);
    q.prepare(R"(
        INSERT INTO watched_folders (path, scan_mode, last_scanned_at)
        VALUES (:p, :m, :t)
        ON CONFLICT(path) DO UPDATE SET scan_mode = excluded.scan_mode, last_scanned_at = excluded.last_scanned_at
    )");
    q.bindValue(":p", norm);
    q.bindValue(":m", scanMode);
    q.bindValue(":t", QDateTime::currentSecsSinceEpoch());
    if (!q.exec()) {
        qWarning() << "upsertWatchedFolder failed:" << q.lastError().text();
        return -1;
    }
    q.prepare("SELECT id FROM watched_folders WHERE path = :p");
    q.bindValue(":p", norm);
    if (q.exec() && q.next()) return q.value(0).toLongLong();
    return -1;
}

bool DatabaseManager::removeWatchedFolder(qint64 id) {
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    QSqlQuery q(db);
    q.prepare("DELETE FROM watched_folders WHERE id = :id");
    q.bindValue(":id", id);
    return q.exec();
}

int DatabaseManager::relocateWatchedFolder(const QString& oldRootPath, const QString& newRootPath) {
    QString oldRoot = QDir::cleanPath(oldRootPath);
    QString newRoot = QDir::cleanPath(newRootPath);
    while (oldRoot.size() > 3 && oldRoot.endsWith('/')) oldRoot.chop(1);
    while (newRoot.size() > 3 && newRoot.endsWith('/')) newRoot.chop(1);
    if (oldRoot.isEmpty() || newRoot.isEmpty() || oldRoot == newRoot) return 0;

    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    if (!db.transaction()) return -1;

    QString oldPrefix = oldRoot.endsWith('/') ? oldRoot : (oldRoot + "/");
    QString newPrefix = newRoot.endsWith('/') ? newRoot : (newRoot + "/");

    QSqlQuery q(db);

    // 1. Update watched_folders entry
    q.prepare("UPDATE watched_folders SET path = :newRoot WHERE path = :oldRoot");
    q.bindValue(":newRoot", newRoot);
    q.bindValue(":oldRoot", oldRoot);
    if (!q.exec()) {
        db.rollback();
        return -1;
    }

    // 2. Update collections.source_path (exact root + all subfolders)
    q.prepare("UPDATE collections SET source_path = :newRoot, name = :newName WHERE source_path = :oldRoot");
    q.bindValue(":newRoot", newRoot);
    q.bindValue(":newName", QDir(newRoot).dirName());
    q.bindValue(":oldRoot", oldRoot);
    if (!q.exec()) {
        db.rollback();
        return -1;
    }

    q.prepare("UPDATE collections SET source_path = :newPrefix || " + pathAfterPrefixSql("source_path", ":oldPrefix") +
              " WHERE " + pathPrefixMatchSql("source_path", ":oldPrefix"));
    q.bindValue(":newPrefix", newPrefix);
    q.bindValue(":oldPrefix", oldPrefix);
    if (!q.exec()) {
        db.rollback();
        return -1;
    }

    // 3. Update media_items.full_path (and clear is_missing / missing_since)
    q.prepare("UPDATE media_items SET full_path = :newPrefix || " + pathAfterPrefixSql("full_path", ":oldPrefix") +
              ", is_missing = 0, missing_since = 0 "
              "WHERE " + pathPrefixMatchSql("full_path", ":oldPrefix"));
    q.bindValue(":newPrefix", newPrefix);
    q.bindValue(":oldPrefix", oldPrefix);
    if (!q.exec()) {
        db.rollback();
        return -1;
    }
    int movedMedia = q.numRowsAffected();

    if (!db.commit()) {
        db.rollback();
        return -1;
    }
    return movedMedia;
}

bool DatabaseManager::setDefaultImportFolder(qint64 id) {
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    if (!db.transaction()) return false;

    QSqlQuery q(db);
    if (!q.exec("UPDATE watched_folders SET is_default_import = 0")) {
        db.rollback();
        return false;
    }
    if (id > 0) {
        q.prepare("UPDATE watched_folders SET is_default_import = 1 WHERE id = :id");
        q.bindValue(":id", id);
        if (!q.exec()) {
            db.rollback();
            return false;
        }
    }
    return db.commit();
}

QString DatabaseManager::getDefaultImportFolder() {
    QSqlDatabase db = openConnection("read");
    QSqlQuery q(db);
    if (q.exec("SELECT path FROM watched_folders WHERE is_default_import = 1 LIMIT 1") && q.next()) {
        return q.value(0).toString();
    }
    return {};
}

bool DatabaseManager::hasFingerprint(const QString& fingerprint, qint64 fileSize) {
    if (fingerprint.isEmpty()) return false;
    QSqlDatabase db = openConnection("read");
    QSqlQuery q(db);
    q.prepare("SELECT 1 FROM media_items WHERE file_fingerprint = :fp AND file_size = :fs AND is_missing = 0 LIMIT 1");
    q.bindValue(":fp", fingerprint);
    q.bindValue(":fs", fileSize);
    return q.exec() && q.next();
}

qint64 DatabaseManager::findFolderCollection(const QString& folderPath, QString* outName) {
    QSqlDatabase db = openConnection("read");
    QSqlQuery q(db);
    q.prepare("SELECT id, name FROM collections WHERE type = 'folder' AND source_path = :p");
    q.bindValue(":p", QDir::cleanPath(folderPath));
    if (q.exec() && q.next()) {
        if (outName) *outName = q.value(1).toString();
        return q.value(0).toLongLong();
    }
    return -1;
}

qint64 DatabaseManager::upsertFolderCollection(const QString& folderPath, const QString& name, qint64 displayDate) {
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    QString norm = QDir::cleanPath(folderPath);
    QSqlQuery q(db);
    q.prepare("SELECT id FROM collections WHERE source_path = :p");
    q.bindValue(":p", norm);
    if (q.exec() && q.next()) {
        qint64 id = q.value(0).toLongLong();
        QSqlQuery u(db);
        u.prepare("UPDATE collections SET name = :n, display_date = CASE WHEN :d > 0 THEN :d ELSE display_date END WHERE id = :id");
        u.bindValue(":n", name);
        u.bindValue(":d", displayDate);
        u.bindValue(":id", id);
        u.exec();
        return id;
    }

    q.prepare(R"(
        INSERT INTO collections (uid, type, name, display_date, source_path)
        VALUES (:uid, 'folder', :n, :d, :p)
    )");
    q.bindValue(":uid", QUuid::createUuid().toString(QUuid::WithoutBraces));
    q.bindValue(":n", name);
    q.bindValue(":d", displayDate);
    q.bindValue(":p", norm);
    if (!q.exec()) {
        qWarning() << "upsertFolderCollection failed:" << q.lastError().text();
        return -1;
    }
    return q.lastInsertId().toLongLong();
}

qint64 DatabaseManager::createAlbum(const QString& name, const QString& description) {
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    QSqlQuery q(db);
    q.prepare(R"(
        INSERT INTO collections (uid, type, name, display_date, description)
        VALUES (:uid, 'album', :n, :d, :desc)
    )");
    q.bindValue(":uid", QUuid::createUuid().toString(QUuid::WithoutBraces));
    q.bindValue(":n", name);
    q.bindValue(":d", QDateTime::currentSecsSinceEpoch());
    q.bindValue(":desc", description);
    if (!q.exec()) return -1;
    return q.lastInsertId().toLongLong();
}

QVector<CollectionRecord> DatabaseManager::getCollections(bool includeHidden, int sortMode, bool reverseSort) {
    QVector<CollectionRecord> res;
    QSqlDatabase db = openConnection("read");
    QSqlQuery q(db);
    const QString folderHiddenClause = includeHidden ? QString() : QStringLiteral("is_hidden = 0 AND ");
    const QString memberHiddenClause = includeHidden ? QString() : QStringLiteral("m.is_hidden = 0 AND ");
    QString sql = QString(R"(
        WITH folder_stats AS (
            SELECT folder_collection_id AS col_id,
                   COUNT(*) AS item_count,
                   SUM(CASE WHEN has_gps = 1 AND (gps_lat != 0.0 OR gps_lon != 0.0) THEN 1 ELSE 0 END) AS gps_count,
                   MAX(file_mtime) AS recent_mtime,
                   SUM(file_size) AS total_size,
                   MIN(CASE WHEN date_taken > 0 THEN date_taken END) AS min_date,
                   MAX(CASE WHEN date_taken > 0 THEN date_taken END) AS max_date,
                   CAST(ROUND(AVG(CASE WHEN date_taken > 0 THEN date_taken END)) AS INTEGER) AS avg_date
            FROM media_items
            WHERE %1is_missing = 0
            GROUP BY folder_collection_id
        ),
        member_stats AS (
            SELECT cm.collection_id AS col_id,
                   COUNT(*) AS item_count,
                   SUM(CASE WHEN m.has_gps = 1 AND (m.gps_lat != 0.0 OR m.gps_lon != 0.0) THEN 1 ELSE 0 END) AS gps_count,
                   MAX(m.file_mtime) AS recent_mtime,
                   SUM(m.file_size) AS total_size,
                   MIN(CASE WHEN m.date_taken > 0 THEN m.date_taken END) AS min_date,
                   MAX(CASE WHEN m.date_taken > 0 THEN m.date_taken END) AS max_date,
                   CAST(ROUND(AVG(CASE WHEN m.date_taken > 0 THEN m.date_taken END)) AS INTEGER) AS avg_date
            FROM collection_members cm
            JOIN media_items m ON m.id = cm.media_id
            WHERE %2m.is_missing = 0
            GROUP BY cm.collection_id
        )
        SELECT c.id, c.uid, c.type, c.name, c.display_date, c.description, c.source_path,
               c.sort_mode, c.sort_desc, c.is_hidden,
               COALESCE(fs.item_count, ms.item_count, 0) AS item_count,
               COALESCE(fs.recent_mtime, ms.recent_mtime, c.display_date) AS recent_mtime,
               COALESCE(fs.total_size, ms.total_size, 0) AS total_size,
               COALESCE(fs.min_date, ms.min_date, c.display_date) AS min_date,
               COALESCE(fs.max_date, ms.max_date, c.display_date) AS max_date,
               COALESCE(c.custom_date, fs.avg_date, ms.avg_date, c.display_date) AS effective_date,
               c.custom_date,
               COALESCE(fs.gps_count, ms.gps_count, 0) AS gps_count
        FROM collections c
        LEFT JOIN folder_stats fs ON c.type = 'folder' AND fs.col_id = c.id
        LEFT JOIN member_stats ms ON c.type != 'folder' AND ms.col_id = c.id
    )").arg(folderHiddenClause, memberHiddenClause);
    if (!includeHidden) {
        sql += " WHERE c.is_hidden = 0 ";
    }

    QString orderClause;
    switch (sortMode) {
        case 1: // Recent Changes (newest first by default)
            orderClause = QString("recent_mtime %1, c.name COLLATE NOCASE ASC").arg(reverseSort ? "ASC" : "DESC");
            break;
        case 2: // Size (largest first by default)
            orderClause = QString("total_size %1, item_count %1, c.name COLLATE NOCASE ASC").arg(reverseSort ? "ASC" : "DESC");
            break;
        case 3: // Name (A-Z by default)
            orderClause = QString("c.name COLLATE NOCASE %1, effective_date DESC").arg(reverseSort ? "DESC" : "ASC");
            break;
        case 0: // Date (newest effective date first by default)
        default:
            orderClause = QString("effective_date %1, c.name COLLATE NOCASE ASC").arg(reverseSort ? "ASC" : "DESC");
            break;
    }

    sql += " ORDER BY CASE c.type WHEN 'album' THEN 0 WHEN 'person' THEN 1 WHEN 'project' THEN 2 ELSE 3 END, " + orderClause + ";";
    q.exec(sql);
    while (q.next()) {
        CollectionRecord r;
        r.id = q.value(0).toLongLong();
        r.uid = q.value(1).toString();
        r.type = q.value(2).toString();
        r.name = q.value(3).toString();
        r.displayDate = q.value(4).toLongLong();
        r.description = q.value(5).toString();
        r.sourcePath = q.value(6).toString();
        r.sortMode = q.value(7).toInt();
        r.sortDesc = q.value(8).toInt() != 0;
        r.isHidden = q.value(9).toInt() != 0;
        r.itemCount = q.value(10).toInt();
        r.minDate = q.value(13).toLongLong();
        r.maxDate = q.value(14).toLongLong();
        const qint64 effectiveDate = q.value(15).toLongLong();
        r.hasCustomDate = !q.value(16).isNull();
        r.customDate = r.hasCustomDate ? q.value(16).toLongLong() : 0;
        r.gpsCount = q.value(17).toInt();
        if (r.hasCustomDate || effectiveDate > 0) {
            r.displayDate = effectiveDate;
        }
        res.push_back(r);
    }
    return res;
}

QHash<qint64, FilteredCollectionCount> DatabaseManager::getFilteredCollectionCounts(
    const QString& searchFilter, bool starredOnly, bool showHidden, bool videosOnly, bool geotaggedOnly) {
    QHash<qint64, FilteredCollectionCount> res;
    QSqlDatabase db = openConnection("read");
    const QString trimmed = searchFilter.trimmed();
    const bool hasSearch = !trimmed.isEmpty();
    const QString searchPattern = hasSearch ? ("%" + trimmed + "%") : QString();

    QString filterClause = QStringLiteral(" WHERE is_missing = 0 ");
    if (!showHidden) filterClause += QStringLiteral(" AND is_hidden = 0 ");
    if (starredOnly) filterClause += QStringLiteral(" AND is_starred = 1 ");
    if (videosOnly) filterClause += QStringLiteral(" AND media_type = 1 ");
    if (geotaggedOnly) filterClause += QStringLiteral(" AND has_gps = 1 ");

    // 1. Folder collections (single grouped pass; uses partial indexes when no search text)
    {
        QSqlQuery q(db);
        QString sql;
        if (hasSearch) {
            sql = QStringLiteral("SELECT folder_collection_id, COUNT(*), "
                                 "SUM(CASE WHEN filename LIKE :search THEN 1 ELSE 0 END), "
                                 "SUM(CASE WHEN has_gps = 1 AND (gps_lat != 0.0 OR gps_lon != 0.0) THEN 1 ELSE 0 END), "
                                 "SUM(CASE WHEN filename LIKE :search AND has_gps = 1 AND (gps_lat != 0.0 OR gps_lon != 0.0) THEN 1 ELSE 0 END) "
                                 "FROM media_items ")
                + filterClause
                + QStringLiteral(" GROUP BY folder_collection_id;");
            q.prepare(sql);
            q.bindValue(":search", searchPattern);
        } else {
            sql = QStringLiteral("SELECT folder_collection_id, COUNT(*), "
                                 "SUM(CASE WHEN has_gps = 1 AND (gps_lat != 0.0 OR gps_lon != 0.0) THEN 1 ELSE 0 END) "
                                 "FROM media_items ")
                + filterClause
                + QStringLiteral(" GROUP BY folder_collection_id;");
            q.prepare(sql);
        }
        if (q.exec()) {
            while (q.next()) {
                const qint64 colId = q.value(0).toLongLong();
                FilteredCollectionCount c;
                c.flagMatchedCount = q.value(1).toInt();
                if (hasSearch) {
                    c.searchMatchedCount = q.value(2).toInt();
                    c.flagGpsCount = q.value(3).toInt();
                    c.searchGpsCount = q.value(4).toInt();
                } else {
                    c.searchMatchedCount = c.flagMatchedCount;
                    c.flagGpsCount = q.value(2).toInt();
                    c.searchGpsCount = c.flagGpsCount;
                }
                res.insert(colId, c);
            }
        }
    }

    // 2. Non-folder collections (albums / people / projects)
    {
        QString memberFilter = QStringLiteral(" WHERE m.is_missing = 0 ");
        if (!showHidden) memberFilter += QStringLiteral(" AND m.is_hidden = 0 ");
        if (starredOnly) memberFilter += QStringLiteral(" AND m.is_starred = 1 ");
        if (videosOnly) memberFilter += QStringLiteral(" AND m.media_type = 1 ");
        if (geotaggedOnly) memberFilter += QStringLiteral(" AND m.has_gps = 1 ");

        QSqlQuery q(db);
        QString sql;
        if (hasSearch) {
            sql = QStringLiteral("SELECT cm.collection_id, COUNT(*), "
                                 "SUM(CASE WHEN m.filename LIKE :search THEN 1 ELSE 0 END), "
                                 "SUM(CASE WHEN m.has_gps = 1 AND (m.gps_lat != 0.0 OR m.gps_lon != 0.0) THEN 1 ELSE 0 END), "
                                 "SUM(CASE WHEN m.filename LIKE :search AND m.has_gps = 1 AND (m.gps_lat != 0.0 OR m.gps_lon != 0.0) THEN 1 ELSE 0 END) "
                                 "FROM collection_members cm "
                                 "JOIN media_items m ON m.id = cm.media_id ")
                + memberFilter
                + QStringLiteral(" GROUP BY cm.collection_id;");
            q.prepare(sql);
            q.bindValue(":search", searchPattern);
        } else {
            sql = QStringLiteral("SELECT cm.collection_id, COUNT(*), "
                                 "SUM(CASE WHEN m.has_gps = 1 AND (m.gps_lat != 0.0 OR m.gps_lon != 0.0) THEN 1 ELSE 0 END) "
                                 "FROM collection_members cm "
                                 "JOIN media_items m ON m.id = cm.media_id ")
                + memberFilter
                + QStringLiteral(" GROUP BY cm.collection_id;");
            q.prepare(sql);
        }
        if (q.exec()) {
            while (q.next()) {
                const qint64 colId = q.value(0).toLongLong();
                FilteredCollectionCount c;
                c.flagMatchedCount = q.value(1).toInt();
                if (hasSearch) {
                    c.searchMatchedCount = q.value(2).toInt();
                    c.flagGpsCount = q.value(3).toInt();
                    c.searchGpsCount = q.value(4).toInt();
                } else {
                    c.searchMatchedCount = c.flagMatchedCount;
                    c.flagGpsCount = q.value(2).toInt();
                    c.searchGpsCount = c.flagGpsCount;
                }
                res.insert(colId, c);
            }
        }
    }

    return res;
}

bool DatabaseManager::updateCollectionDescription(qint64 collectionId, const QString& description) {
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    QSqlQuery q(db);
    q.prepare("UPDATE collections SET description = :d WHERE id = :id");
    q.bindValue(":d", description);
    q.bindValue(":id", collectionId);
    return q.exec();
}

bool DatabaseManager::setCollectionCustomDate(qint64 collectionId, bool useCustomDate, qint64 customDateEpoch) {
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    QSqlQuery q(db);
    if (useCustomDate) {
        q.prepare("UPDATE collections SET custom_date = :d WHERE id = :id");
        q.bindValue(":d", customDateEpoch);
    } else {
        q.prepare("UPDATE collections SET custom_date = NULL WHERE id = :id");
    }
    q.bindValue(":id", collectionId);
    return q.exec();
}

QHash<qint64, QString> DatabaseManager::getCollectionDescriptions() {
    QHash<qint64, QString> res;
    QSqlDatabase db = openConnection("read");
    QSqlQuery q(db);
    if (q.exec("SELECT id, description FROM collections WHERE description IS NOT NULL AND description != ''")) {
        while (q.next()) {
            res.insert(q.value(0).toLongLong(), q.value(1).toString());
        }
    }
    return res;
}

bool DatabaseManager::renameCollection(qint64 collectionId, const QString& newName, const QString& newSourcePath) {
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    if (!db.transaction()) return false;

    auto fail = [&db](const QSqlQuery& failed) {
        qWarning() << "renameCollection failed:" << failed.lastError().text();
        db.rollback();
        return false;
    };

    QString oldSourcePath;
    bool found = false;
    {
        QSqlQuery sel(db);
        sel.prepare("SELECT source_path FROM collections WHERE id = :id");
        sel.bindValue(":id", collectionId);
        if (sel.exec() && sel.next()) {
            oldSourcePath = sel.value(0).toString();
            found = true;
        }
    }
    if (!found) {
        db.rollback();
        return false;
    }

    const bool pathChanges = !oldSourcePath.isEmpty() && !newSourcePath.isEmpty() && oldSourcePath != newSourcePath;
    const QString oldPrefix = oldSourcePath.endsWith('/') ? oldSourcePath : (oldSourcePath + "/");
    const QString newPrefix = newSourcePath.endsWith('/') ? newSourcePath : (newSourcePath + "/");
    if (pathChanges) {
        if (newPrefix.startsWith(oldPrefix) || oldPrefix.startsWith(newPrefix) ||
            !absorbStaleFolderRows(db, collectionId, oldSourcePath, newSourcePath)) {
            db.rollback();
            return false;
        }
    }

    QSqlQuery q(db);
    if (!newSourcePath.isEmpty()) {
        q.prepare("UPDATE collections SET name = :n, source_path = :sp WHERE id = :id");
        q.bindValue(":n", newName);
        q.bindValue(":sp", newSourcePath);
        q.bindValue(":id", collectionId);
    } else {
        q.prepare("UPDATE collections SET name = :n WHERE id = :id");
        q.bindValue(":n", newName);
        q.bindValue(":id", collectionId);
    }
    if (!q.exec()) return fail(q);

    if (pathChanges) {
        QSqlQuery updSub(db);
        updSub.prepare("UPDATE collections SET source_path = :newPref || " + pathAfterPrefixSql("source_path", ":oldPref") +
                       " WHERE " + pathPrefixMatchSql("source_path", ":oldPref"));
        updSub.bindValue(":newPref", newPrefix);
        updSub.bindValue(":oldPref", oldPrefix);
        if (!updSub.exec()) return fail(updSub);

        QSqlQuery updMedia(db);
        updMedia.prepare("UPDATE media_items SET full_path = :newPref || " + pathAfterPrefixSql("full_path", ":oldPref") +
                         " WHERE " + pathPrefixMatchSql("full_path", ":oldPref"));
        updMedia.bindValue(":newPref", newPrefix);
        updMedia.bindValue(":oldPref", oldPrefix);
        if (!updMedia.exec()) return fail(updMedia);

        QSqlQuery updWatch(db);
        updWatch.prepare("UPDATE watched_folders SET path = :newRoot WHERE path = :oldRoot");
        updWatch.bindValue(":newRoot", newSourcePath);
        updWatch.bindValue(":oldRoot", oldSourcePath);
        if (!updWatch.exec()) return fail(updWatch);

        updWatch.prepare("UPDATE watched_folders SET path = :newPref || " + pathAfterPrefixSql("path", ":oldPref") +
                         " WHERE " + pathPrefixMatchSql("path", ":oldPref"));
        updWatch.bindValue(":newPref", newPrefix);
        updWatch.bindValue(":oldPref", oldPrefix);
        if (!updWatch.exec()) return fail(updWatch);
    }

    if (!db.commit()) {
        db.rollback();
        return false;
    }
    return true;
}

bool DatabaseManager::deleteAlbum(qint64 collectionId) {
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    if (!db.transaction()) return false;

    QSqlQuery delMembers(db);
    delMembers.prepare("DELETE FROM collection_members WHERE collection_id = :id");
    delMembers.bindValue(":id", collectionId);
    if (!delMembers.exec()) {
        db.rollback();
        return false;
    }

    QSqlQuery delCol(db);
    delCol.prepare("DELETE FROM collections WHERE id = :id AND type = 'album'");
    delCol.bindValue(":id", collectionId);
    if (!delCol.exec() || delCol.numRowsAffected() <= 0) {
        db.rollback();
        return false;
    }

    if (!db.commit()) {
        db.rollback();
        return false;
    }
    return true;
}

bool DatabaseManager::updateCollectionSort(qint64 collectionId, int sortMode, bool sortDesc) {
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    QSqlQuery q(db);
    q.prepare("UPDATE collections SET sort_mode = :m, sort_desc = :d WHERE id = :id");
    q.bindValue(":m", sortMode);
    q.bindValue(":d", sortDesc ? 1 : 0);
    q.bindValue(":id", collectionId);
    return q.exec();
}

bool DatabaseManager::setCollectionHidden(qint64 collectionId, bool hidden) {
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    QSqlQuery q(db);
    q.prepare("UPDATE collections SET is_hidden = :h WHERE id = :id");
    q.bindValue(":h", hidden ? 1 : 0);
    q.bindValue(":id", collectionId);
    return q.exec();
}

// Whether an indexed file has really left the disk; any doubt (offline or empty root, I/O error) means "not gone".
// probe() touches the disk and must run without the write lock; isGone() only reads the remembered verdicts.
struct DatabaseManager::GoneFileCheck {
    bool probe(QSqlDatabase& db, const QString& path) {
        const auto known = verdicts.constFind(path);
        if (known != verdicts.constEnd()) return known.value();
        const bool gone = isUnderOnlineRoots(db, path) && isDefinitelyAbsent(path);
        verdicts.insert(path, gone);
        return gone;
    }

    bool isGone(const QString& path) const { return verdicts.value(path, false); }

private:
    static bool isDefinitelyAbsent(const QString& path) {
        std::error_code ec;
        const auto st = std::filesystem::status(QFileInfo(path).filesystemFilePath(), ec);
        return st.type() == std::filesystem::file_type::not_found;
    }

    bool isUnderOnlineRoots(QSqlDatabase& db, const QString& path) {
        if (!rootsLoaded) {
            rootsLoaded = true;
            QSqlQuery q(db);
            if (q.exec("SELECT path FROM watched_folders")) {
                while (q.next()) {
                    const QString root = QDir::cleanPath(q.value(0).toString());
                    if (!root.isEmpty()) roots.push_back({root, -1});
                }
            }
        }
        bool underWatchedRoot = false;
#ifdef Q_OS_WIN
        constexpr Qt::CaseSensitivity pathCase = Qt::CaseInsensitive;
#else
        constexpr Qt::CaseSensitivity pathCase = Qt::CaseSensitive;
#endif
        for (Root& r : roots) {
            const QString prefix = r.path.endsWith('/') ? r.path : (r.path + '/');
            if (path.compare(r.path, pathCase) != 0 && !path.startsWith(prefix, pathCase)) continue;
            if (r.online < 0) {
                const QDir dir(r.path);
                r.online = (dir.exists() && !dir.isEmpty()) ? 1 : 0;
            }
            if (r.online == 0) return false;
            underWatchedRoot = true;
        }
        return underWatchedRoot;
    }

    struct Root {
        QString path;
        int online = -1; // -1 = not probed yet
    };
    bool rootsLoaded = false;
    QVector<Root> roots;
    QHash<QString, bool> verdicts;
};

// Must probe the same candidates, in the same order, as the query in upsertMediaItemUnlocked()
void DatabaseManager::probeReattachCandidates(const QVector<MediaRecord>& items, GoneFileCheck& gone) {
    const bool anyFingerprint = std::any_of(items.begin(), items.end(), [](const MediaRecord& item) {
        return !item.fileFingerprint.isEmpty();
    });
    if (!anyFingerprint) return;

    QSqlDatabase db = openConnection("read");
    QSqlQuery known(db);
    known.prepare("SELECT 1 FROM media_items WHERE full_path = :fp");
    QSqlQuery cand(db);
    cand.prepare(R"(
        SELECT full_path FROM media_items
        WHERE file_fingerprint = :fpHash AND file_size = :fs
        ORDER BY (filename = :fn) DESC, (file_mtime = :fm) DESC, id ASC LIMIT 64
    )");
    for (const MediaRecord& item : items) {
        if (item.fileFingerprint.isEmpty()) continue;
        known.bindValue(":fp", item.fullPath);
        if (!known.exec() || known.next()) continue;
        cand.bindValue(":fpHash", item.fileFingerprint);
        cand.bindValue(":fs", item.fileSize);
        cand.bindValue(":fn", item.filename);
        cand.bindValue(":fm", item.fileMtime);
        if (!cand.exec()) continue;
        while (cand.next()) gone.probe(db, cand.value(0).toString());
    }
}

struct DatabaseManager::UpsertStatements {
    explicit UpsertStatements(QSqlDatabase& db)
        : chk(db), upd(db), match(db), reattach(db), ins(db) {}

    QSqlQuery& chkQuery() {
        if (!chkPrepared) {
            chk.prepare("SELECT id FROM media_items WHERE full_path = :fp");
            chkPrepared = true;
        }
        return chk;
    }

    QSqlQuery& updQuery() {
        if (!updPrepared) {
            upd.prepare(R"(
                UPDATE media_items SET
                    folder_collection_id = :fc,
                    filename = :fn,
                    file_size = :fs,
                    file_mtime = :fm,
                    date_taken = CASE WHEN :dt > 0 THEN :dt ELSE date_taken END,
                    width = CASE WHEN :w > 0 THEN :w ELSE width END,
                    height = CASE WHEN :h > 0 THEN :h ELSE height END,
                    has_gps = :gps,
                    gps_lat = :glat,
                    gps_lon = :glon,
                    file_fingerprint = CASE WHEN :fpHash != '' THEN :fpHash ELSE file_fingerprint END,
                    metadata_json = CASE
                        WHEN :mj != '' THEN :mj
                        WHEN file_size != :fs OR file_mtime != :fm THEN ''
                        ELSE metadata_json
                    END,
                    is_missing = 0,
                    missing_since = 0
                WHERE id = :id
            )");
            updPrepared = true;
        }
        return upd;
    }

    QSqlQuery& matchQuery() {
        if (!matchPrepared) {
            match.prepare(R"(
                SELECT id, full_path FROM media_items
                WHERE file_fingerprint = :fpHash AND file_size = :fs
                ORDER BY (filename = :fn) DESC, (file_mtime = :fm) DESC, id ASC LIMIT 64
            )");
            matchPrepared = true;
        }
        return match;
    }

    QSqlQuery& reattachQuery() {
        if (!reattachPrepared) {
            reattach.prepare(R"(
                UPDATE media_items SET
                    folder_collection_id = :fc,
                    filename = :fn,
                    full_path = :fp,
                    file_mtime = :fm,
                    date_taken = CASE WHEN :dt > 0 THEN :dt ELSE date_taken END,
                    width = CASE WHEN :w > 0 THEN :w ELSE width END,
                    height = CASE WHEN :h > 0 THEN :h ELSE height END,
                    has_gps = :gps,
                    gps_lat = :glat,
                    gps_lon = :glon,
                    metadata_json = CASE WHEN :mj != '' THEN :mj ELSE metadata_json END,
                    is_missing = 0,
                    missing_since = 0
                WHERE id = :id
            )");
            reattachPrepared = true;
        }
        return reattach;
    }

    QSqlQuery& insQuery() {
        if (!insPrepared) {
            ins.prepare(R"(
                INSERT INTO media_items (folder_collection_id, filename, full_path, file_size, file_mtime,
                                         media_type, width, height, date_taken, avg_color, has_gps,
                                         gps_lat, gps_lon, is_missing, file_fingerprint, metadata_json)
                VALUES (:fc, :fn, :fp, :fs, :fm, :mt, :w, :h, :dt, :ac, :gps, :glat, :glon, 0, :fpHash, :mj)
            )");
            insPrepared = true;
        }
        return ins;
    }

    QSqlQuery chk;
    QSqlQuery upd;
    QSqlQuery match;
    QSqlQuery reattach;
    QSqlQuery ins;
    bool chkPrepared = false;
    bool updPrepared = false;
    bool matchPrepared = false;
    bool reattachPrepared = false;
    bool insPrepared = false;
};

qint64 DatabaseManager::upsertMediaItemUnlocked(QSqlDatabase& db, const MediaRecord& item, const GoneFileCheck& gone,
                                                UpsertStatements& stmts) {
    Q_UNUSED(db);
    // 1. Check if this exact full_path already exists
    {
        QSqlQuery& chk = stmts.chkQuery();
        chk.bindValue(":fp", item.fullPath);
        qint64 existingId = -1;
        if (chk.exec() && chk.next()) {
            existingId = chk.value(0).toLongLong();
        }
        chk.finish();
        if (existingId > 0) {
            QSqlQuery& upd = stmts.updQuery();
            upd.bindValue(":fc", item.folderCollectionId);
            upd.bindValue(":fn", item.filename);
            upd.bindValue(":fs", item.fileSize);
            upd.bindValue(":fm", item.fileMtime);
            upd.bindValue(":dt", item.dateTaken);
            upd.bindValue(":w", item.width);
            upd.bindValue(":h", item.height);
            upd.bindValue(":gps", item.hasGps ? 1 : 0);
            upd.bindValue(":glat", item.hasGps ? item.gpsLat : 0.0);
            upd.bindValue(":glon", item.hasGps ? item.gpsLon : 0.0);
            upd.bindValue(":fpHash", item.fileFingerprint);
            upd.bindValue(":mj", item.metadataJson);
            upd.bindValue(":id", existingId);
            upd.exec();
            return existingId;
        }
    }

    // 2. If not found by path, try to re-attach a record with the same content fingerprint + size whose file is gone
    if (!item.fileFingerprint.isEmpty()) {
        QSqlQuery& match = stmts.matchQuery();
        match.bindValue(":fpHash", item.fileFingerprint);
        match.bindValue(":fs", item.fileSize);
        match.bindValue(":fn", item.filename);
        match.bindValue(":fm", item.fileMtime);
        qint64 matchedId = -1;
        if (match.exec()) {
            while (match.next()) {
                if (gone.isGone(match.value(1).toString())) {
                    matchedId = match.value(0).toLongLong();
                    break;
                }
            }
        }
        match.finish();
        if (matchedId > 0) {
            QSqlQuery& reattach = stmts.reattachQuery();
            reattach.bindValue(":fc", item.folderCollectionId);
            reattach.bindValue(":fn", item.filename);
            reattach.bindValue(":fp", item.fullPath);
            reattach.bindValue(":fm", item.fileMtime);
            reattach.bindValue(":dt", item.dateTaken);
            reattach.bindValue(":w", item.width);
            reattach.bindValue(":h", item.height);
            reattach.bindValue(":gps", item.hasGps ? 1 : 0);
            reattach.bindValue(":glat", item.hasGps ? item.gpsLat : 0.0);
            reattach.bindValue(":glon", item.hasGps ? item.gpsLon : 0.0);
            reattach.bindValue(":mj", item.metadataJson);
            reattach.bindValue(":id", matchedId);
            if (reattach.exec()) {
                return matchedId;
            }
        }
    }

    // 3. Otherwise insert as a brand-new media item
    QSqlQuery& q = stmts.insQuery();
    q.bindValue(":fc", item.folderCollectionId);
    q.bindValue(":fn", item.filename);
    q.bindValue(":fp", item.fullPath);
    q.bindValue(":fs", item.fileSize);
    q.bindValue(":fm", item.fileMtime);
    q.bindValue(":mt", item.mediaType);
    q.bindValue(":w", item.width);
    q.bindValue(":h", item.height);
    q.bindValue(":dt", item.dateTaken);
    q.bindValue(":ac", static_cast<qint64>(item.avgColor));
    q.bindValue(":gps", item.hasGps ? 1 : 0);
    q.bindValue(":glat", item.hasGps ? item.gpsLat : 0.0);
    q.bindValue(":glon", item.hasGps ? item.gpsLon : 0.0);
    q.bindValue(":fpHash", item.fileFingerprint);
    q.bindValue(":mj", item.metadataJson);
    if (!q.exec()) {
        qWarning() << "upsertMediaItem failed:" << q.lastError().text();
        return -1;
    }
    return q.lastInsertId().toLongLong();
}

qint64 DatabaseManager::upsertMediaItem(const MediaRecord& item) {
    GoneFileCheck gone;
    probeReattachCandidates({item}, gone);
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    UpsertStatements stmts(db);
    return upsertMediaItemUnlocked(db, item, gone, stmts);
}

int DatabaseManager::upsertMediaItemsBatch(const QVector<MediaRecord>& items) {
    if (items.isEmpty()) return 0;
    GoneFileCheck gone;
    probeReattachCandidates(items, gone);
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    const bool inTx = db.transaction();
    int written = 0;
    {
        UpsertStatements stmts(db);
        for (const auto& item : items) {
            if (upsertMediaItemUnlocked(db, item, gone, stmts) > 0) {
                ++written;
            }
        }
    }
    if (inTx) {
        db.commit();
    }
    return written;
}

QHash<QString, ExistingMediaInfo> DatabaseManager::getExistingMediaInfoInFolder(qint64 folderCollectionId) {
    QHash<QString, ExistingMediaInfo> out;
    if (folderCollectionId <= 0) return out;
    QSqlDatabase db = openConnection("read");
    QSqlQuery q(db);
    q.prepare("SELECT filename, file_size, file_mtime, date_taken FROM media_items WHERE folder_collection_id = :fc AND is_missing = 0");
    q.bindValue(":fc", folderCollectionId);
    if (q.exec()) {
        while (q.next()) {
            ExistingMediaInfo info;
            info.fileSize = q.value(1).toLongLong();
            info.fileMtime = q.value(2).toLongLong();
            info.dateTaken = q.value(3).toLongLong();
            out.insert(q.value(0).toString(), info);
        }
    }
    return out;
}

int DatabaseManager::removeMissingMediaInFolder(qint64 folderCollectionId, const QSet<QString>& existingFilenames) {
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    QSqlQuery q(db);
    q.prepare("SELECT id, filename FROM media_items WHERE folder_collection_id = :fc AND is_missing = 0");
    q.bindValue(":fc", folderCollectionId);
    if (!q.exec()) return 0;

    QVector<qint64> toMarkMissing;
    while (q.next()) {
        if (!existingFilenames.contains(q.value(1).toString())) {
            toMarkMissing.push_back(q.value(0).toLongLong());
        }
    }
    if (toMarkMissing.isEmpty()) return 0;

    // Soft-delete in a single transaction so moved/renamed files can be re-attached by content fingerprint without losing metadata
    const qint64 nowSec = QDateTime::currentSecsSinceEpoch();
    const bool inTx = db.transaction();
    for (qint64 id : toMarkMissing) {
        QSqlQuery upd(db);
        upd.prepare("UPDATE media_items SET is_missing = 1, missing_since = :now WHERE id = :id AND is_missing = 0");
        upd.bindValue(":now", nowSec);
        upd.bindValue(":id", id);
        upd.exec();
    }
    if (inTx) db.commit();
    return static_cast<int>(toMarkMissing.size());
}

int DatabaseManager::markMissingFoldersUnderRoot(const QString& rootPath, const QSet<QString>& existingDirPaths) {
    QString cleanRoot = QDir::cleanPath(rootPath);
    while (cleanRoot.size() > 3 && cleanRoot.endsWith('/')) cleanRoot.chop(1);
    QString prefix = cleanRoot.endsWith('/') ? cleanRoot : (cleanRoot + "/");

    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    QSqlQuery q(db);
    q.prepare("SELECT id, source_path FROM collections WHERE type = 'folder' AND (source_path = :root OR " +
              pathPrefixMatchSql("source_path", ":pref") + ")");
    q.bindValue(":root", cleanRoot);
    q.bindValue(":pref", prefix);
    if (!q.exec()) return 0;

    QVector<qint64> missingCols;
    while (q.next()) {
        qint64 colId = q.value(0).toLongLong();
        QString srcPath = QDir::cleanPath(q.value(1).toString());
        if (!existingDirPaths.contains(srcPath)) {
            missingCols.push_back(colId);
        }
    }
    if (missingCols.isEmpty()) return 0;

    int affectedTotal = 0;
    const qint64 nowSec = QDateTime::currentSecsSinceEpoch();
    const bool inTx = db.transaction();
    for (qint64 colId : missingCols) {
        QSqlQuery upd(db);
        upd.prepare("UPDATE media_items SET is_missing = 1, missing_since = :now WHERE folder_collection_id = :cid AND is_missing = 0");
        upd.bindValue(":now", nowSec);
        upd.bindValue(":cid", colId);
        if (upd.exec() && upd.numRowsAffected() > 0) {
            affectedTotal += upd.numRowsAffected();
        }
    }
    if (inTx) db.commit();
    return affectedTotal;
}

int DatabaseManager::reattachMissingMediaToFreshCopies() {
    struct Orphan {
        qint64 id = 0;
        QString fullPath;
        QString filename;
        QString fileFingerprint;
        qint64 fileSize = 0;
        qint64 fileMtime = 0;
    };
    QVector<Orphan> orphans;
    {
        QSqlDatabase rdb = openConnection("read");
        QSqlQuery q(rdb);
        if (q.exec(R"(
            SELECT m.id, m.full_path, m.filename, m.file_fingerprint, m.file_size, m.file_mtime FROM media_items m
            WHERE m.is_missing = 1 AND m.file_fingerprint != ''
              AND (m.is_starred != 0 OR m.is_hidden != 0 OR m.rotation != 0
                   OR COALESCE(m.edit_stack_json, '') NOT IN ('', '{}')
                   OR EXISTS (SELECT 1 FROM collection_members cm WHERE cm.media_id = m.id))
              AND EXISTS (SELECT 1 FROM media_items f WHERE f.file_fingerprint = m.file_fingerprint
                          AND f.file_size = m.file_size AND f.file_mtime = m.file_mtime AND f.is_missing = 0)
        )")) {
            while (q.next()) {
                orphans.push_back({q.value(0).toLongLong(), q.value(1).toString(), q.value(2).toString(),
                                   q.value(3).toString(), q.value(4).toLongLong(), q.value(5).toLongLong()});
            }
        }
    }
    if (orphans.isEmpty()) return 0;
    // Sorted here rather than in SQL so the query only walks the partial index of missing rows
    std::sort(orphans.begin(), orphans.end(), [](const Orphan& a, const Orphan& b) { return a.id < b.id; });

    // file_mtime must match too: the fingerprint covers only the size and the first and last 64 KB
    static const QString untouchedDuplicate = QStringLiteral(R"(
        f.file_fingerprint = :fpHash AND f.file_size = :fs AND f.file_mtime = :fm AND f.is_missing = 0
        AND COALESCE(f.is_starred, 0) = 0 AND COALESCE(f.is_hidden, 0) = 0 AND COALESCE(f.rotation, 0) = 0
        AND COALESCE(f.edit_stack_json, '') IN ('', '{}')
        AND NOT EXISTS (SELECT 1 FROM collection_members cm WHERE cm.media_id = f.id)
    )");
    QSqlDatabase rdb = openConnection("read");
    GoneFileCheck gone;
    int reattached = 0;
    for (const Orphan& orphan : orphans) {
        if (!gone.probe(rdb, orphan.fullPath)) continue;

        qint64 freshId = 0;
        QString freshPath;
        {
            QSqlQuery cand(rdb);
            cand.prepare(QStringLiteral("SELECT f.id, f.full_path FROM media_items f WHERE ") + untouchedDuplicate +
                         QStringLiteral(" ORDER BY (f.filename = :fn) DESC, f.id ASC LIMIT 64"));
            cand.bindValue(":fpHash", orphan.fileFingerprint);
            cand.bindValue(":fs", orphan.fileSize);
            cand.bindValue(":fm", orphan.fileMtime);
            cand.bindValue(":fn", orphan.filename);
            if (cand.exec()) {
                while (cand.next()) {
                    if (QFileInfo::exists(cand.value(1).toString())) {
                        freshId = cand.value(0).toLongLong();
                        freshPath = cand.value(1).toString();
                        break;
                    }
                }
            }
        }
        if (freshId <= 0) continue;

        // The disk was probed unlocked: lock per record and re-check in SQL that neither record changed
        QMutexLocker lock(&m_writeMutex);
        QSqlDatabase db = openConnection("write");
        if (!db.transaction()) continue;

        QVariantList fresh;
        {
            QSqlQuery sel(db);
            sel.prepare(QStringLiteral(R"(
                SELECT f.id, f.folder_collection_id, f.filename, f.full_path, f.file_mtime, f.media_type, f.width,
                       f.height, f.date_taken, f.has_gps, f.gps_lat, f.gps_lon, f.metadata_json
                FROM media_items f
                WHERE f.id = :fid AND f.full_path = :fpath AND )") + untouchedDuplicate + QStringLiteral(R"(
                  AND EXISTS (SELECT 1 FROM media_items m
                              WHERE m.id = :mid AND m.is_missing = 1 AND m.full_path = :mpath)
            )"));
            sel.bindValue(":fid", freshId);
            sel.bindValue(":fpath", freshPath);
            sel.bindValue(":fpHash", orphan.fileFingerprint);
            sel.bindValue(":fs", orphan.fileSize);
            sel.bindValue(":fm", orphan.fileMtime);
            sel.bindValue(":mid", orphan.id);
            sel.bindValue(":mpath", orphan.fullPath);
            if (sel.exec() && sel.next()) {
                for (int i = 0; i < 13; ++i) fresh.push_back(sel.value(i));
            }
        }
        if (fresh.isEmpty()) {
            db.rollback();
            continue;
        }

        QSqlQuery del(db);
        del.prepare("DELETE FROM media_items WHERE id = :id");
        del.bindValue(":id", fresh[0]);
        QSqlQuery upd(db);
        upd.prepare(R"(
            UPDATE media_items SET
                folder_collection_id = :fc,
                filename = :fn,
                full_path = :fp,
                file_mtime = :fm,
                media_type = :mt,
                width = :w,
                height = :h,
                date_taken = :dt,
                has_gps = :gps,
                gps_lat = :glat,
                gps_lon = :glon,
                metadata_json = :mj,
                is_missing = 0,
                missing_since = 0
            WHERE id = :id
        )");
        upd.bindValue(":fc", fresh[1]);
        upd.bindValue(":fn", fresh[2]);
        upd.bindValue(":fp", fresh[3]);
        upd.bindValue(":fm", fresh[4]);
        upd.bindValue(":mt", fresh[5]);
        upd.bindValue(":w", fresh[6]);
        upd.bindValue(":h", fresh[7]);
        upd.bindValue(":dt", fresh[8]);
        upd.bindValue(":gps", fresh[9]);
        upd.bindValue(":glat", fresh[10]);
        upd.bindValue(":glon", fresh[11]);
        upd.bindValue(":mj", fresh[12]);
        upd.bindValue(":id", orphan.id);
        if (del.exec() && del.numRowsAffected() == 1 && upd.exec() && upd.numRowsAffected() == 1 && db.commit()) {
            ++reattached;
        } else {
            qWarning() << "reattachMissingMediaToFreshCopies failed:" << del.lastError().text() << upd.lastError().text();
            db.rollback();
        }
    }
    return reattached;
}

QVector<MediaRecord> DatabaseManager::getMediaForCollection(qint64 collectionId, const QString& collectionType,
                                                            const QString& searchFilter, bool starredOnly,
                                                            bool showHidden, int sortMode, bool sortDesc,
                                                            bool videosOnly, bool geotaggedOnly) {
    QVector<MediaRecord> res;
    QSqlDatabase db = openConnection("read");
    QSqlQuery q(db);

    QString sql;
    if (collectionType == "folder") {
        sql = "SELECT id, folder_collection_id, full_path, filename, file_size, file_mtime, media_type, "
              "width, height, date_taken, avg_color, rotation, is_starred, is_hidden, edit_stack_json, has_gps, gps_lat, gps_lon, file_fingerprint "
              "FROM media_items WHERE folder_collection_id = :cid ";
    } else {
        sql = "SELECT m.id, m.folder_collection_id, m.full_path, m.filename, m.file_size, m.file_mtime, m.media_type, "
              "m.width, m.height, m.date_taken, m.avg_color, m.rotation, m.is_starred, m.is_hidden, m.edit_stack_json, m.has_gps, m.gps_lat, m.gps_lon, m.file_fingerprint "
              "FROM media_items m JOIN collection_members cm ON m.id = cm.media_id WHERE cm.collection_id = :cid ";
    }

    sql += " AND is_missing = 0 ";
    if (!showHidden) sql += " AND is_hidden = 0 ";
    if (starredOnly) sql += " AND is_starred = 1 ";
    if (videosOnly) sql += " AND media_type = 1 ";
    if (geotaggedOnly) sql += " AND has_gps = 1 ";
    if (!searchFilter.trimmed().isEmpty()) {
        sql += " AND filename LIKE :search ";
    }

    QString orderCol = "date_taken";
    QString defaultDir = sortDesc ? "DESC" : "ASC";
    if (sortMode == 1) { // Recent Changes
        orderCol = "file_mtime";
        defaultDir = sortDesc ? "ASC" : "DESC";
    } else if (sortMode == 2) { // Size
        orderCol = "file_size";
        defaultDir = sortDesc ? "ASC" : "DESC";
    } else if (sortMode == 3) { // Name
        orderCol = "filename COLLATE NOCASE";
        defaultDir = sortDesc ? "DESC" : "ASC";
    }
    sql += QString(" ORDER BY %1 %2, filename COLLATE NOCASE ASC, id ASC").arg(orderCol, defaultDir);

    q.prepare(sql);
    q.bindValue(":cid", collectionId);
    if (!searchFilter.trimmed().isEmpty()) {
        q.bindValue(":search", "%" + searchFilter.trimmed() + "%");
    }

    if (q.exec()) {
        while (q.next()) {
            MediaRecord m;
            m.id = q.value(0).toLongLong();
            m.folderCollectionId = q.value(1).toLongLong();
            m.fullPath = q.value(2).toString();
            m.filename = q.value(3).toString();
            m.fileSize = q.value(4).toLongLong();
            m.fileMtime = q.value(5).toLongLong();
            m.mediaType = q.value(6).toInt();
            m.width = q.value(7).toInt();
            m.height = q.value(8).toInt();
            m.dateTaken = q.value(9).toLongLong();
            m.avgColor = static_cast<quint32>(q.value(10).toLongLong());
            m.rotation = q.value(11).toInt();
            m.isStarred = q.value(12).toInt() != 0;
            m.isHidden = q.value(13).toInt() != 0;
            m.editStackJson = q.value(14).toString();
            m.hasGps = q.value(15).toInt() != 0;
            m.gpsLat = q.value(16).toDouble();
            m.gpsLon = q.value(17).toDouble();
            m.fileFingerprint = q.value(18).toString();
            res.push_back(m);
        }
    }
    return res;
}

QVector<GeotaggedMediaPoint> DatabaseManager::getGeotaggedMedia(qint64 collectionId, const QString& collectionType,
                                                                const QString& searchFilter, bool starredOnly,
                                                                bool showHidden, bool videosOnly) {
    QVector<GeotaggedMediaPoint> res;
    QSqlDatabase db = openConnection("read");
    QSqlQuery q(db);

    QString sql;
    if (collectionId > 0 && collectionType == "folder") {
        sql = "SELECT m.id, m.folder_collection_id, COALESCE(c.name, ''), m.full_path, m.filename, "
              "m.media_type, m.width, m.height, m.file_size, m.date_taken, m.file_mtime, m.rotation, "
              "m.is_starred, m.is_hidden, m.edit_stack_json, m.gps_lat, m.gps_lon, m.file_fingerprint "
              "FROM media_items m "
              "LEFT JOIN collections c ON c.id = m.folder_collection_id "
              "WHERE m.folder_collection_id = :cid ";
    } else if (collectionId > 0) {
        sql = "SELECT m.id, m.folder_collection_id, COALESCE(c.name, ''), m.full_path, m.filename, "
              "m.media_type, m.width, m.height, m.file_size, m.date_taken, m.file_mtime, m.rotation, "
              "m.is_starred, m.is_hidden, m.edit_stack_json, m.gps_lat, m.gps_lon, m.file_fingerprint "
              "FROM media_items m "
              "JOIN collection_members cm ON cm.media_id = m.id "
              "LEFT JOIN collections c ON c.id = m.folder_collection_id "
              "WHERE cm.collection_id = :cid ";
    } else {
        sql = "SELECT m.id, m.folder_collection_id, COALESCE(c.name, ''), m.full_path, m.filename, "
              "m.media_type, m.width, m.height, m.file_size, m.date_taken, m.file_mtime, m.rotation, "
              "m.is_starred, m.is_hidden, m.edit_stack_json, m.gps_lat, m.gps_lon, m.file_fingerprint "
              "FROM media_items m "
              "LEFT JOIN collections c ON c.id = m.folder_collection_id "
              "WHERE 1=1 ";
    }

    sql += " AND m.is_missing = 0 AND m.has_gps = 1 AND (m.gps_lat != 0.0 OR m.gps_lon != 0.0) ";
    if (!showHidden) {
        sql += " AND m.is_hidden = 0 AND COALESCE(c.is_hidden, 0) = 0 ";
    }
    if (starredOnly) sql += " AND m.is_starred = 1 ";
    if (videosOnly) sql += " AND m.media_type = 1 ";
    const QString trimmed = searchFilter.trimmed();
    if (!trimmed.isEmpty()) {
        sql += " AND (m.filename LIKE :search OR COALESCE(c.name, '') LIKE :search) ";
    }
    sql += " ORDER BY m.date_taken DESC, m.id DESC;";

    q.prepare(sql);
    if (collectionId > 0) {
        q.bindValue(":cid", collectionId);
    }
    if (!trimmed.isEmpty()) {
        q.bindValue(":search", "%" + trimmed + "%");
    }

    if (q.exec()) {
        while (q.next()) {
            GeotaggedMediaPoint p;
            p.id = q.value(0).toLongLong();
            p.folderCollectionId = q.value(1).toLongLong();
            p.collectionName = q.value(2).toString();
            p.fullPath = q.value(3).toString();
            p.filename = q.value(4).toString();
            p.mediaType = q.value(5).toInt();
            p.width = q.value(6).toInt();
            p.height = q.value(7).toInt();
            p.fileSize = q.value(8).toLongLong();
            const qint64 dt = q.value(9).toLongLong();
            const qint64 mt = q.value(10).toLongLong();
            p.dateTaken = dt > 0 ? dt : mt;
            p.rotation = q.value(11).toInt();
            p.isStarred = q.value(12).toInt() != 0;
            p.isHidden = q.value(13).toInt() != 0;
            p.editStackJson = q.value(14).toString();
            p.gpsLat = q.value(15).toDouble();
            p.gpsLon = q.value(16).toDouble();
            p.fileFingerprint = q.value(17).toString();
            if (p.gpsLat >= -90.0 && p.gpsLat <= 90.0 && p.gpsLon >= -180.0 && p.gpsLon <= 180.0) {
                res.push_back(std::move(p));
            }
        }
    }
    return res;
}

MediaRecord DatabaseManager::getMediaById(qint64 mediaId) {
    MediaRecord m;
    QSqlDatabase db = openConnection("read");
    QSqlQuery q(db);
    q.prepare("SELECT id, folder_collection_id, full_path, filename, file_size, file_mtime, media_type, "
              "width, height, date_taken, avg_color, rotation, is_starred, is_hidden, edit_stack_json, has_gps, gps_lat, gps_lon, metadata_json, file_fingerprint "
              "FROM media_items WHERE id = :id");
    q.bindValue(":id", mediaId);
    if (q.exec() && q.next()) {
        m.id = q.value(0).toLongLong();
        m.folderCollectionId = q.value(1).toLongLong();
        m.fullPath = q.value(2).toString();
        m.filename = q.value(3).toString();
        m.fileSize = q.value(4).toLongLong();
        m.fileMtime = q.value(5).toLongLong();
        m.mediaType = q.value(6).toInt();
        m.width = q.value(7).toInt();
        m.height = q.value(8).toInt();
        m.dateTaken = q.value(9).toLongLong();
        m.avgColor = static_cast<quint32>(q.value(10).toLongLong());
        m.rotation = q.value(11).toInt();
        m.isStarred = q.value(12).toInt() != 0;
        m.isHidden = q.value(13).toInt() != 0;
        m.editStackJson = q.value(14).toString();
        m.hasGps = q.value(15).toInt() != 0;
        m.gpsLat = q.value(16).toDouble();
        m.gpsLon = q.value(17).toDouble();
        m.metadataJson = q.value(18).toString();
        m.fileFingerprint = q.value(19).toString();
    }
    return m;
}

MediaRecord DatabaseManager::getMediaByPath(const QString& fullPath) {
    MediaRecord m;
    if (fullPath.isEmpty()) return m;
    QSqlDatabase db = openConnection("read");
    QSqlQuery q(db);
    q.prepare("SELECT id, folder_collection_id, full_path, filename, file_size, file_mtime, media_type, "
              "width, height, date_taken, avg_color, rotation, is_starred, is_hidden, edit_stack_json, has_gps, gps_lat, gps_lon, metadata_json, file_fingerprint "
              "FROM media_items WHERE full_path = :fp LIMIT 1");
    q.bindValue(":fp", QDir::cleanPath(fullPath));
    if (q.exec() && q.next()) {
        m.id = q.value(0).toLongLong();
        m.folderCollectionId = q.value(1).toLongLong();
        m.fullPath = q.value(2).toString();
        m.filename = q.value(3).toString();
        m.fileSize = q.value(4).toLongLong();
        m.fileMtime = q.value(5).toLongLong();
        m.mediaType = q.value(6).toInt();
        m.width = q.value(7).toInt();
        m.height = q.value(8).toInt();
        m.dateTaken = q.value(9).toLongLong();
        m.avgColor = static_cast<quint32>(q.value(10).toLongLong());
        m.rotation = q.value(11).toInt();
        m.isStarred = q.value(12).toInt() != 0;
        m.isHidden = q.value(13).toInt() != 0;
        m.editStackJson = q.value(14).toString();
        m.hasGps = q.value(15).toInt() != 0;
        m.gpsLat = q.value(16).toDouble();
        m.gpsLon = q.value(17).toDouble();
        m.metadataJson = q.value(18).toString();
        m.fileFingerprint = q.value(19).toString();
    }
    return m;
}

int DatabaseManager::getTotalIndexedMediaCount() {
    QSqlDatabase db = openConnection("read");
    QSqlQuery q(db);
    if (q.exec("SELECT COUNT(*) FROM media_items WHERE is_missing = 0") && q.next()) {
        return q.value(0).toInt();
    }
    return 0;
}

QStringList DatabaseManager::getAllActiveMediaPaths() {
    QStringList paths;
    QSqlDatabase db = openConnection("read");
    QSqlQuery q(db);
    if (q.exec("SELECT full_path FROM media_items WHERE is_missing = 0 ORDER BY date_taken DESC")) {
        while (q.next()) {
            paths.push_back(q.value(0).toString());
        }
    }
    return paths;
}

QVector<ThumbnailTarget> DatabaseManager::getAllActiveMediaThumbTargets() {
    QVector<ThumbnailTarget> targets;
    QSqlDatabase db = openConnection("read");
    QSqlQuery q(db);
    if (q.exec("SELECT full_path, file_fingerprint FROM media_items WHERE is_missing = 0 ORDER BY date_taken DESC")) {
        while (q.next()) {
            targets.push_back({q.value(0).toString(), q.value(1).toString()});
        }
    }
    return targets;
}

bool DatabaseManager::addMediaToCollection(qint64 collectionId, qint64 mediaId) {
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    QSqlQuery q(db);
    q.prepare("INSERT OR IGNORE INTO collection_members (collection_id, media_id) VALUES (:c, :m)");
    q.bindValue(":c", collectionId);
    q.bindValue(":m", mediaId);
    return q.exec();
}

int DatabaseManager::addMediaListToCollection(qint64 collectionId, const QVector<qint64>& mediaIds) {
    if (collectionId <= 0 || mediaIds.isEmpty()) return 0;
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    if (!db.transaction()) return -1;
    int added = 0;
    {
        QSqlQuery q(db);
        q.prepare("INSERT OR IGNORE INTO collection_members (collection_id, media_id) VALUES (:c, :m)");
        for (qint64 mediaId : mediaIds) {
            if (mediaId <= 0) continue;
            q.bindValue(":c", collectionId);
            q.bindValue(":m", mediaId);
            if (!q.exec()) {
                db.rollback();
                return -1;
            }
            ++added;
        }
    }
    if (!db.commit()) {
        db.rollback();
        return -1;
    }
    return added;
}

bool DatabaseManager::removeMediaFromCollection(qint64 collectionId, qint64 mediaId) {
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    QSqlQuery q(db);
    q.prepare("DELETE FROM collection_members WHERE collection_id = :c AND media_id = :m");
    q.bindValue(":c", collectionId);
    q.bindValue(":m", mediaId);
    return q.exec();
}

int DatabaseManager::removeMediaListFromCollection(qint64 collectionId, const QVector<qint64>& mediaIds) {
    if (collectionId <= 0 || mediaIds.isEmpty()) return 0;
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    if (!db.transaction()) return -1;
    int removed = 0;
    {
        QSqlQuery q(db);
        q.prepare("DELETE FROM collection_members WHERE collection_id = :c AND media_id = :m");
        for (qint64 mediaId : mediaIds) {
            if (mediaId <= 0) continue;
            q.bindValue(":c", collectionId);
            q.bindValue(":m", mediaId);
            if (!q.exec()) {
                db.rollback();
                return -1;
            }
            ++removed;
        }
    }
    if (!db.commit()) {
        db.rollback();
        return -1;
    }
    return removed;
}

bool DatabaseManager::setMediaRotation(qint64 mediaId, int rotation) {
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    QSqlQuery q(db);
    q.prepare("UPDATE media_items SET rotation = :r WHERE id = :id");
    q.bindValue(":r", ((rotation % 360) + 360) % 360);
    q.bindValue(":id", mediaId);
    return q.exec();
}

QHash<qint64, int> DatabaseManager::rotateMediaBatch(const QVector<qint64>& mediaIds, int deltaDegrees) {
    QHash<qint64, int> updated;
    if (mediaIds.isEmpty()) return updated;
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    if (!db.transaction()) return {};
    {
        QSqlQuery sel(db);
        sel.prepare("SELECT rotation FROM media_items WHERE id = :id");
        QSqlQuery upd(db);
        upd.prepare("UPDATE media_items SET rotation = :r WHERE id = :id");
        for (qint64 mediaId : mediaIds) {
            if (mediaId <= 0) continue;
            sel.bindValue(":id", mediaId);
            if (!sel.exec()) {
                sel.finish();
                db.rollback();
                return {};
            }
            int currentRot = 0;
            bool found = false;
            if (sel.next()) {
                currentRot = sel.value(0).toInt();
                found = true;
            }
            sel.finish();
            if (!found) continue;
            const int nextRot = (((currentRot + deltaDegrees) % 360) + 360) % 360;
            upd.bindValue(":r", nextRot);
            upd.bindValue(":id", mediaId);
            if (!upd.exec()) {
                db.rollback();
                return {};
            }
            updated.insert(mediaId, nextRot);
        }
    }
    if (!db.commit()) {
        db.rollback();
        return {};
    }
    return updated;
}

bool DatabaseManager::setMediaStarred(qint64 mediaId, bool starred) {
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    QSqlQuery q(db);
    q.prepare("UPDATE media_items SET is_starred = :s WHERE id = :id");
    q.bindValue(":s", starred ? 1 : 0);
    q.bindValue(":id", mediaId);
    return q.exec();
}

bool DatabaseManager::setMediaStarredBatch(const QVector<QPair<qint64, bool>>& updates) {
    if (updates.isEmpty()) return true;
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    if (!db.transaction()) return false;
    {
        QSqlQuery q(db);
        q.prepare("UPDATE media_items SET is_starred = :s WHERE id = :id");
        for (const auto& entry : updates) {
            if (entry.first <= 0) continue;
            q.bindValue(":s", entry.second ? 1 : 0);
            q.bindValue(":id", entry.first);
            if (!q.exec()) {
                db.rollback();
                return false;
            }
        }
    }
    if (!db.commit()) {
        db.rollback();
        return false;
    }
    return true;
}

bool DatabaseManager::setMediaHidden(qint64 mediaId, bool hidden) {
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    QSqlQuery q(db);
    q.prepare("UPDATE media_items SET is_hidden = :h WHERE id = :id");
    q.bindValue(":h", hidden ? 1 : 0);
    q.bindValue(":id", mediaId);
    return q.exec();
}

bool DatabaseManager::setMediaHiddenBatch(const QVector<qint64>& mediaIds, bool hidden) {
    if (mediaIds.isEmpty()) return true;
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    if (!db.transaction()) return false;
    {
        QSqlQuery q(db);
        q.prepare("UPDATE media_items SET is_hidden = :h WHERE id = :id");
        const int hiddenInt = hidden ? 1 : 0;
        for (qint64 mediaId : mediaIds) {
            if (mediaId <= 0) continue;
            q.bindValue(":h", hiddenInt);
            q.bindValue(":id", mediaId);
            if (!q.exec()) {
                db.rollback();
                return false;
            }
        }
    }
    if (!db.commit()) {
        db.rollback();
        return false;
    }
    return true;
}

bool DatabaseManager::setMediaEditStack(qint64 mediaId, const QString& editStackJson) {
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    QSqlQuery q(db);
    q.prepare("UPDATE media_items SET edit_stack_json = :e WHERE id = :id");
    q.bindValue(":e", editStackJson);
    q.bindValue(":id", mediaId);
    return q.exec();
}

bool DatabaseManager::setMediaMetadataJson(qint64 mediaId, const QString& metadataJson) {
    if (mediaId <= 0) return false;
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    QSqlQuery q(db);
    q.prepare("UPDATE media_items SET metadata_json = :mj WHERE id = :id");
    q.bindValue(":mj", metadataJson);
    q.bindValue(":id", mediaId);
    return q.exec();
}

bool DatabaseManager::setMediaMetadataAndGps(qint64 mediaId, const QString& metadataJson,
                                             bool hasGps, double gpsLat, double gpsLon) {
    if (mediaId <= 0) return false;
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    QSqlQuery q(db);
    q.prepare("UPDATE media_items SET metadata_json = :mj, has_gps = :gps, gps_lat = :glat, gps_lon = :glon WHERE id = :id");
    q.bindValue(":mj", metadataJson);
    q.bindValue(":gps", hasGps ? 1 : 0);
    q.bindValue(":glat", hasGps ? gpsLat : 0.0);
    q.bindValue(":glon", hasGps ? gpsLon : 0.0);
    q.bindValue(":id", mediaId);
    return q.exec();
}

bool DatabaseManager::deleteMediaRecord(qint64 mediaId) {
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    QSqlQuery q(db);
    q.prepare("DELETE FROM media_items WHERE id = :id");
    q.bindValue(":id", mediaId);
    return q.exec();
}

bool DatabaseManager::moveMediaItem(qint64 mediaId, qint64 destFolderCollectionId, const QString& newFullPath, const QString& newFilename) {
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    QSqlQuery q(db);
    q.prepare("UPDATE media_items SET folder_collection_id = :colId, full_path = :fp, filename = :fn, is_missing = 0, missing_since = 0 WHERE id = :id");
    q.bindValue(":colId", destFolderCollectionId);
    q.bindValue(":fp", QDir::cleanPath(newFullPath));
    q.bindValue(":fn", newFilename);
    q.bindValue(":id", mediaId);
    if (!q.exec()) {
        qWarning() << "moveMediaItem failed:" << q.lastError().text();
        return false;
    }
    return true;
}

bool DatabaseManager::deleteFolderCollection(qint64 collectionId) {
    if (collectionId <= 0) return false;
    QMutexLocker lock(&m_writeMutex);
    QSqlDatabase db = openConnection("write");
    if (!db.transaction()) return false;

    QString sourcePath;
    {
        QSqlQuery sel(db);
        sel.prepare("SELECT source_path FROM collections WHERE id = :id AND type = 'folder'");
        sel.bindValue(":id", collectionId);
        if (sel.exec() && sel.next()) {
            sourcePath = sel.value(0).toString();
        }
    }

    QVector<qint64> targetIds;
    targetIds.push_back(collectionId);
    if (!sourcePath.isEmpty()) {
        const QString prefix = sourcePath.endsWith('/') ? sourcePath : (sourcePath + '/');
        QSqlQuery subSel(db);
        subSel.prepare("SELECT id FROM collections WHERE type = 'folder' AND " + pathPrefixMatchSql("source_path", ":pref"));
        subSel.bindValue(":pref", prefix);
        if (subSel.exec()) {
            while (subSel.next()) {
                const qint64 subId = subSel.value(0).toLongLong();
                if (subId > 0 && !targetIds.contains(subId)) {
                    targetIds.push_back(subId);
                }
            }
        }
    }

    for (qint64 id : targetIds) {
        QSqlQuery q1(db);
        q1.prepare("DELETE FROM media_items WHERE folder_collection_id = :id");
        q1.bindValue(":id", id);
        if (!q1.exec()) {
            db.rollback();
            return false;
        }

        QSqlQuery q2(db);
        q2.prepare("DELETE FROM collections WHERE id = :id AND type = 'folder'");
        q2.bindValue(":id", id);
        if (!q2.exec()) {
            db.rollback();
            return false;
        }
    }

    return db.commit();
}
