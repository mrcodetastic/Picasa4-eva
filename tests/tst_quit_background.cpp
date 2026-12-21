#include <QtTest>

#include <QImage>
#include <QSemaphore>
#include <QSignalSpy>
#include <QStandardPaths>
#include <QTemporaryDir>
#include <QThread>
#include <QThreadPool>
#include <QUrl>
#include <atomic>
#include <memory>

#include "cache/MediaImageProvider.h"
#include "cache/ThumbnailProvider.h"
#include "core/AndroidMtpImporter.h"
#include "core/AppController.h"
#include "core/HtmlGalleryExporter.h"
#include "db/DatabaseManager.h"
#include "scanner/FolderScanner.h"

namespace {

// Parks the worker in its first progress report until open(), then slows down the next ones.
class WorkerGate {
public:
    void onProgress() {
        if (m_calls.fetch_add(1) == 0) {
            m_parked.release();
            m_open.acquire();
        } else {
            QThread::msleep(2);
        }
    }
    bool waitUntilWorkerIsParked() { return m_parked.tryAcquire(1, 20000); }
    void open() { m_open.release(); }

private:
    std::atomic<int> m_calls{0};
    QSemaphore m_parked;
    QSemaphore m_open;
};

// No-op unless a job was left on the global pool instead of being joined by its owner.
void drainGlobalPool() {
    QThreadPool::globalInstance()->waitForDone();
}

// Also compiles against sources without shutdownBackgroundJobs(), where the tests then fail.
template <typename Controller>
void shutdownBackgroundJobsLikeMain(Controller& controller) {
    if constexpr (requires { controller.shutdownBackgroundJobs(); }) {
        controller.shutdownBackgroundJobs();
    }
}

void writeFakeMediaFiles(const QString& dirPath, int count) {
    QVERIFY(QDir().mkpath(dirPath));
    for (int i = 0; i < count; ++i) {
        QFile f(dirPath + QStringLiteral("/IMG_%1.jpg").arg(i, 4, 10, QLatin1Char('0')));
        QVERIFY(f.open(QIODevice::WriteOnly));
        // Unique content, or the duplicate check would skip files.
        f.write(QByteArray("not really a jpeg #") + QByteArray::number(i));
    }
}

QVector<MediaRecord> writePhotos(const QString& dirPath, int count, qint64 folderCollectionId = 0) {
    QVector<MediaRecord> records;
    if (!QDir().mkpath(dirPath)) return records;
    for (int i = 0; i < count; ++i) {
        MediaRecord rec;
        rec.folderCollectionId = folderCollectionId;
        rec.filename = QStringLiteral("photo_%1.png").arg(i, 4, 10, QLatin1Char('0'));
        rec.fullPath = dirPath + QLatin1Char('/') + rec.filename;
        QImage img(48, 32, QImage::Format_RGB32);
        img.fill(QColor::fromHsv((i * 37) % 360, 200, 200));
        if (!img.save(rec.fullPath, "PNG")) return {};
        rec.fileSize = QFileInfo(rec.fullPath).size();
        rec.fileMtime = 1700000000 + i;
        rec.width = img.width();
        rec.height = img.height();
        records.push_back(rec);
    }
    return records;
}

int importedFileCount(const QString& albumDir) {
    return QDir(albumDir).entryList({QStringLiteral("IMG_*")}, QDir::Files).size();
}

} // namespace

class TstQuitBackground : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();

    void importerRunsToCompletion();
    void importerDestroyedWhileImporting();

    void exporterRunsToCompletion();
    void exporterDestroyedWhileExporting();

    void controllerDestroyedWhileDeleting();
    void controllerShutdownBeforeImageProvidersAreDestroyed();
};

void TstQuitBackground::initTestCase() {
    QStandardPaths::setTestModeEnabled(true);
}

void TstQuitBackground::importerRunsToCompletion() {
#ifdef Q_OS_WIN
    QSKIP("needs the directory-based (GVFS) import path; the Windows build talks to WPD devices");
#endif
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const int total = 25;
    writeFakeMediaFiles(tmp.path() + "/phone/DCIM/Camera", total);
    QVERIFY(QDir().mkpath(tmp.path() + "/library"));

    DatabaseManager db;
    QVERIFY(db.initialize(tmp.path() + "/db/library.db"));
    AndroidMtpImporter importer;
    QSignalSpy finished(&importer, &AndroidMtpImporter::importFinished);

    importer.startImportAsync(tmp.path() + "/phone", tmp.path() + "/library", "Album", true, false, &db);
    QVERIFY(finished.wait(30000));

    QCOMPARE(finished.first().at(0).toInt(), total);          // imported
    QCOMPARE(finished.first().at(3).toString(), QString());   // no error
    QCOMPARE(importedFileCount(tmp.path() + "/library/Album"), total);
}

void TstQuitBackground::importerDestroyedWhileImporting() {
#ifdef Q_OS_WIN
    QSKIP("needs the directory-based (GVFS) import path; the Windows build talks to WPD devices");
#endif
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const int total = 300;
    writeFakeMediaFiles(tmp.path() + "/phone/DCIM/Camera", total);
    QVERIFY(QDir().mkpath(tmp.path() + "/library"));
    const QString albumDir = tmp.path() + "/library/Album";

    WorkerGate gate;
    const auto cleanup = qScopeGuard([&gate]() { gate.open(); drainGlobalPool(); });

    auto db = std::make_unique<DatabaseManager>();
    QVERIFY(db->initialize(tmp.path() + "/db/library.db"));
    auto importer = std::make_unique<AndroidMtpImporter>();
    connect(importer.get(), &AndroidMtpImporter::importProgress, importer.get(),
            [&gate]() { gate.onProgress(); }, Qt::DirectConnection);

    importer->startImportAsync(tmp.path() + "/phone", tmp.path() + "/library", "Album", true, false, db.get());
    QVERIFY2(gate.waitUntilWorkerIsParked(), "import job never reported progress");

    gate.open();
    importer.reset();
    const int copiedWhenDestructorReturned = importedFileCount(albumDir);
    db.reset();

    drainGlobalPool();
    QCOMPARE(importedFileCount(albumDir), copiedWhenDestructorReturned);
    QVERIFY2(copiedWhenDestructorReturned < total,
             "the destructor waited for the whole import instead of cancelling it");
    QCOMPARE(QDir(albumDir).entryList(QDir::Files | QDir::Hidden).size(), copiedWhenDestructorReturned);
}

void TstQuitBackground::exporterRunsToCompletion() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const QVector<MediaRecord> photos = writePhotos(tmp.path() + "/photos", 4);
    QCOMPARE(photos.size(), 4);
    const QString outPath = tmp.path() + "/gallery.html";

    MediaImageProvider mediaProvider;
    HtmlGalleryExporter exporter;
    QSignalSpy finished(&exporter, &HtmlGalleryExporter::exportFinished);

    exporter.exportCollectionAsync("Gallery", photos, outPath, 1600, 85, &mediaProvider);
    QVERIFY(finished.wait(30000));

    QVERIFY2(finished.first().at(0).toBool(), qPrintable(finished.first().at(2).toString()));
    QFile out(outPath);
    QVERIFY(out.open(QIODevice::ReadOnly));
    const QByteArray html = out.readAll();
    QVERIFY(html.contains("photo_0003.png"));
    QVERIFY(html.trimmed().endsWith("</html>"));
}

void TstQuitBackground::exporterDestroyedWhileExporting() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const int total = 150;
    const QVector<MediaRecord> photos = writePhotos(tmp.path() + "/photos", total);
    QCOMPARE(photos.size(), total);
    const QString outPath = tmp.path() + "/gallery.html";

    WorkerGate gate;
    const auto cleanup = qScopeGuard([&gate]() { gate.open(); drainGlobalPool(); });

    auto mediaProvider = std::make_unique<MediaImageProvider>();
    auto exporter = std::make_unique<HtmlGalleryExporter>();
    connect(exporter.get(), &HtmlGalleryExporter::exportProgress, exporter.get(),
            [&gate]() { gate.onProgress(); }, Qt::DirectConnection);

    exporter->exportCollectionAsync("Gallery", photos, outPath, 1600, 85, mediaProvider.get());
    QVERIFY2(gate.waitUntilWorkerIsParked(), "export job never reported progress");

    gate.open();
    exporter.reset();
    mediaProvider.reset();

    drainGlobalPool();
    QVERIFY2(!QFileInfo::exists(outPath), "the export kept running after its owner was destroyed");
    QCOMPARE(QDir(tmp.path()).entryList(QDir::Files | QDir::Hidden), QStringList());
}

// The files do not exist, so the job trashes nothing and only removes database rows.
void TstQuitBackground::controllerDestroyedWhileDeleting() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const int total = 1000;
    const auto cleanup = qScopeGuard([]() { drainGlobalPool(); });

    auto db = std::make_unique<DatabaseManager>();
    QVERIFY(db->initialize(tmp.path() + "/db/library.db"));
    const QString goneDir = tmp.path() + "/gone";
    const qint64 folderId = db->upsertFolderCollection(goneDir, "gone", 0);
    QVERIFY(folderId > 0);
    QVector<MediaRecord> records;
    for (int i = 0; i < total; ++i) {
        MediaRecord rec;
        rec.folderCollectionId = folderId;
        rec.filename = QStringLiteral("gone_%1.jpg").arg(i);
        rec.fullPath = goneDir + QLatin1Char('/') + rec.filename;
        rec.fileSize = 1000 + i;
        rec.fileMtime = 1700000000 + i;
        records.push_back(rec);
    }
    QCOMPARE(db->upsertMediaItemsBatch(records), total);
    QVariantList items;
    for (const MediaRecord& rec : db->getMediaForCollection(folderId, "folder")) {
        items.push_back(QVariantMap{{"id", rec.id}, {"fullPath", rec.fullPath}});
    }
    QCOMPARE(items.size(), total);
    QCOMPARE(db->getTotalIndexedMediaCount(), total);

    auto thumbs = std::make_unique<ThumbnailProvider>(tmp.path() + "/thumbcache");
    auto mediaProvider = std::make_unique<MediaImageProvider>();
    auto scanner = std::make_unique<FolderScanner>(db.get());
    auto controller = std::make_unique<AppController>(db.get(), scanner.get(), thumbs.get(), mediaProvider.get());

    controller->deleteItemsFromDisk(items);
    controller.reset();
    const int rowsLeftWhenDestructorReturned = db->getTotalIndexedMediaCount();
    scanner.reset();
    db.reset();

    drainGlobalPool();
    QCOMPARE(rowsLeftWhenDestructorReturned, 0);
}

void TstQuitBackground::controllerShutdownBeforeImageProvidersAreDestroyed() {
    QTemporaryDir tmp;
    QVERIFY(tmp.isValid());
    const int total = 150;
    const QString outPath = tmp.path() + "/gallery.html";
    const auto cleanup = qScopeGuard([]() { drainGlobalPool(); });

    auto db = std::make_unique<DatabaseManager>();
    QVERIFY(db->initialize(tmp.path() + "/db/library.db"));
    const QString photoDir = tmp.path() + "/photos";
    const qint64 folderId = db->upsertFolderCollection(photoDir, "photos", 0);
    QVERIFY(folderId > 0);
    QCOMPARE(db->upsertMediaItemsBatch(writePhotos(photoDir, total, folderId)), total);

    auto thumbs = std::make_unique<ThumbnailProvider>(tmp.path() + "/thumbcache");
    auto mediaProvider = std::make_unique<MediaImageProvider>();
    auto scanner = std::make_unique<FolderScanner>(db.get());
    auto controller = std::make_unique<AppController>(db.get(), scanner.get(), thumbs.get(), mediaProvider.get());

    controller->startHtmlGalleryExport(folderId, "folder", "Gallery", QUrl::fromLocalFile(outPath), 1600, 85);
    QVERIFY(controller->htmlExportRunning());

    shutdownBackgroundJobsLikeMain(*controller);
    mediaProvider.reset();
    thumbs.reset();
    controller.reset();
    scanner.reset();
    db.reset();

    drainGlobalPool();
    QVERIFY2(!QFileInfo::exists(outPath), "the export kept running after the controller was shut down");
}

QTEST_GUILESS_MAIN(TstQuitBackground)
#include "tst_quit_background.moc"
