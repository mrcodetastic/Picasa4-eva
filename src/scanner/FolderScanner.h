#pragma once

#include <QObject>
#include <QFileSystemWatcher>
#include <QTimer>
#include <QSet>
#include <QFileInfo>
#include "db/DatabaseManager.h"

class FolderScanner : public QObject {
    Q_OBJECT
public:
    explicit FolderScanner(DatabaseManager* db, QObject* parent = nullptr);

    void scanAllWatchedFolders();
    void scanFolderAsync(const QString& rootPath, bool watchAlways);
    void refreshWatchers();

signals:
    void scanStarted(const QString& path);
    void scanFinished(int filesProcessed);

private slots:
    void onDirectoryChanged(const QString& path);
    void processPendingWatchEvents();

private:
    void scanDirectoryTree(const QString& rootPath);
    bool isSupportedMedia(const QFileInfo& fi, int& mediaTypeOut) const;

    DatabaseManager* m_db;
    QFileSystemWatcher m_watcher;
    QTimer m_debounceTimer;
    QSet<QString> m_pendingDirs;
};
