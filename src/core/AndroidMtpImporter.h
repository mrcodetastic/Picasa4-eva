#pragma once

#include <QObject>
#include <QString>
#include <QThreadPool>
#include <QVariantList>
#include <atomic>

class DatabaseManager;

class AndroidMtpImporter : public QObject {
    Q_OBJECT
public:
    explicit AndroidMtpImporter(QObject* parent = nullptr);
    ~AndroidMtpImporter() override;

    static QVariantList detectDevices();
    static bool isDirectoryWritable(const QString& dirPath);

    void startImportAsync(const QString& deviceId,
                          const QString& targetRootDir,
                          const QString& albumFolderName,
                          bool excludeDuplicates,
                          bool deleteAfterImport,
                          DatabaseManager* db);
    void cancelImport();
    void waitForFinished();

signals:
    void importProgress(int current, int total, int imported, int skipped, const QString& currentFile);
    void importFinished(int imported, int skipped, const QString& destFolder, const QString& errorMessage);

private:
    std::atomic<bool> m_cancel{false};
    // Not the global pool, so that the destructor can join the worker.
    QThreadPool m_pool;
};
