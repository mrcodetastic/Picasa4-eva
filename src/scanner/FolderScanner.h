#pragma once

#include <QObject>
#include <QFileSystemWatcher>
#include <QTimer>
#include <QSet>
#include <QFileInfo>
#include <QMutex>
#include <QThreadPool>
#include <atomic>
#include <cstdint>
#include "db/DatabaseManager.h"

class FolderScanner : public QObject {
    Q_OBJECT
public:
    explicit FolderScanner(DatabaseManager* db, QObject* parent = nullptr);
    ~FolderScanner() override;

    void scanAllWatchedFolders(bool deepScan = false);
    void scanFolderAsync(const QString& rootPath, bool watchAlways, bool deepScan = false);
    void refreshWatchers();
    void watchDirectory(const QString& dirPath);
    void unwatchTree(const QString& rootPath);
    void setWatchSuppressed(bool suppressed);

signals:
    void scanStarted(const QString& path);
    void scanProgress(const QString& rootPath, int processedItems, int currentFolder, int totalFolders);
    void scanFinished(int changedCount, bool deepScan);

private slots:
    void onDirectoryChanged(const QString& path);
    void processPendingWatchEvents();

private:
    void scanDirectoryTree(const QString& rootPath, bool deepScan);
    bool isSupportedMedia(const QFileInfo& fi, int& mediaTypeOut) const;

    DatabaseManager* m_db;
    QFileSystemWatcher m_watcher;
    QTimer m_debounceTimer;
    QSet<QString> m_pendingDirs;
    QThreadPool m_scanPool;
    QThreadPool m_workerPool;
    QThreadPool m_watcherPool;
    QMutex m_queueMutex;
    QSet<QString> m_queuedRoots;
    std::atomic<bool> m_cancelRequested{false};
    std::atomic<bool> m_watchSuppressed{false};
    std::atomic<uint64_t> m_watcherRefreshGen{0};
};
