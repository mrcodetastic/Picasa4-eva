#pragma once

#include <QObject>
#include <QString>
#include <QVariantList>
#include <atomic>

class DatabaseManager;

class AndroidMtpImporter : public QObject {
    Q_OBJECT
public:
    explicit AndroidMtpImporter(QObject* parent = nullptr);

    static QVariantList detectDevices();
    static bool isDirectoryWritable(const QString& dirPath);

    void startImportAsync(const QString& deviceId,
                          const QString& targetRootDir,
                          const QString& albumFolderName,
                          bool excludeDuplicates,
                          bool deleteAfterImport,
                          DatabaseManager* db);
    void cancelImport();

signals:
    void importProgress(int current, int total, int imported, int skipped, const QString& currentFile);
    void importFinished(int imported, int skipped, const QString& destFolder, const QString& errorMessage);

private:
    std::atomic<bool> m_cancel{false};
};
