#include <QtTest>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QSignalSpy>
#include <QSqlDatabase>
#include <QSqlQuery>
#include <QTemporaryDir>
#include <QThread>
#include <memory>

#include "cache/MediaImageProvider.h"
#include "cache/ThumbnailProvider.h"
#include "core/AppController.h"
#include "db/DatabaseManager.h"
#include "scanner/FolderScanner.h"

namespace {
QString makeImage(const QString& path, int w = 64, int h = 48) {
    QDir().mkpath(QFileInfo(path).absolutePath());
    QImage img(w, h, QImage::Format_RGB32);
    img.fill(Qt::darkBlue);
    img.save(path, "JPEG", 85);
    return path;
}
} // namespace

class TestPerfAndAsyncFixes : public QObject {
    Q_OBJECT

private slots:
    void cleanup() {
        const QStringList names = QSqlDatabase::connectionNames();
        for (const QString& name : names) {
            QSqlDatabase::removeDatabase(name);
        }
    }

    void workerThreadConnectionsAreReapedOnExit() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        DatabaseManager db;
        QVERIFY(db.initialize(tmp.filePath(QStringLiteral("lib.db"))));
        ThumbnailProvider thumbs(tmp.filePath(QStringLiteral("thumbs")));

        QString workerThreadIdStr;
        QThread* worker = QThread::create([&]() {
            workerThreadIdStr = QString::number(reinterpret_cast<quintptr>(QThread::currentThreadId()));
            (void)db.getTotalIndexedMediaCount();
            // Trigger blob DB read + write connections on this worker thread
            const QString imgPath = makeImage(tmp.filePath(QStringLiteral("w.jpg")));
            thumbs.loadOrGenerateThumbnail(imgPath, 160, QStringLiteral("fp_worker"));
        });
        worker->start();
        QVERIFY(worker->wait(10000));
        delete worker;

        QVERIFY(!workerThreadIdStr.isEmpty());
        for (const QString& conn : QSqlDatabase::connectionNames()) {
            QVERIFY2(!conn.endsWith("_" + workerThreadIdStr),
                     qPrintable(QStringLiteral("Leaked worker SQLite connection: ") + conn));
        }
    }

    void batchUpsertReusesPreparedStatementsWithoutLeakage() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        DatabaseManager db;
        QVERIFY(db.initialize(tmp.filePath(QStringLiteral("lib.db"))));
        const qint64 colId = db.upsertFolderCollection(tmp.path(), QStringLiteral("root"), 1000);
        QVERIFY(colId > 0);

        QVector<MediaRecord> batch;
        for (int i = 0; i < 10; ++i) {
            MediaRecord r;
            r.folderCollectionId = colId;
            r.filename = QStringLiteral("f_%1.jpg").arg(i);
            r.fullPath = tmp.filePath(r.filename);
            r.fileSize = 1000 + i;
            r.fileMtime = 2000 + i;
            r.dateTaken = 3000 + i;
            r.hasGps = (i % 2 == 0);
            r.gpsLat = r.hasGps ? (10.0 + i) : 0.0;
            r.gpsLon = r.hasGps ? (20.0 + i) : 0.0;
            r.fileFingerprint = QStringLiteral("fp_%1").arg(i);
            batch.push_back(r);
        }
        QCOMPARE(db.upsertMediaItemsBatch(batch), 10);

        // Second batch updates existing rows with different sizes/GPS flags
        for (int i = 0; i < 10; ++i) {
            batch[i].fileSize = 5000 + i;
            batch[i].hasGps = (i % 2 == 1);
            batch[i].gpsLat = batch[i].hasGps ? (30.0 + i) : 0.0;
            batch[i].gpsLon = batch[i].hasGps ? (40.0 + i) : 0.0;
        }
        QCOMPARE(db.upsertMediaItemsBatch(batch), 10);

        for (int i = 0; i < 10; ++i) {
            const MediaRecord got = db.getMediaByPath(batch[i].fullPath);
            QCOMPARE(got.fileSize, 5000 + i);
            QCOMPARE(got.hasGps, (i % 2 == 1));
            QCOMPARE(got.fileFingerprint, QStringLiteral("fp_%1").arg(i));
        }
    }

    void incrementalScanPreservesUnchangedFolderDate() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString folder = tmp.filePath(QStringLiteral("trip"));
        makeImage(folder + QStringLiteral("/a.jpg"));

        DatabaseManager db;
        QVERIFY(db.initialize(tmp.filePath(QStringLiteral("lib.db"))));
        FolderScanner scanner(&db);

        auto runScan = [&]() -> int {
            bool started = false;
            int finished = 0;
            int lastChanged = -1;
            const auto c1 = connect(&scanner, &FolderScanner::scanStarted, this, [&](const QString&) { started = true; });
            const auto c2 = connect(&scanner, &FolderScanner::scanFinished, this, [&](int ch, bool) {
                lastChanged = ch;
                ++finished;
            });
            QElapsedTimer t;
            t.start();
            while (!started && t.elapsed() < 10000) {
                scanner.scanFolderAsync(folder, false, false);
                if (!started) QTest::qWait(5);
            }
            const bool ok = started && QTest::qWaitFor([&] { return finished > 0; }, 10000);
            disconnect(c1);
            disconnect(c2);
            return ok ? lastChanged : -1;
        };

        QVERIFY(runScan() > 0);

        QString colName;
        const qint64 colId = db.findFolderCollection(folder, &colName);
        QVERIFY(colId > 0);
        QCOMPARE(colName, QStringLiteral("trip"));

        // Pin a distinct display_date to verify an unchanged rescan does not overwrite it with newestMtime
        QVERIFY(db.upsertFolderCollection(folder, QStringLiteral("trip"), 123456789) == colId);

        QCOMPARE(runScan(), 0); // changedCount == 0

        const auto cols = db.getCollections(true);
        QCOMPARE(cols.size(), 1);
        QCOMPARE(cols.first().id, colId);
        // Check raw collections.display_date directly in SQLite
        {
            QSqlDatabase raw = QSqlDatabase::addDatabase(QStringLiteral("QSQLITE"), QStringLiteral("verify_date"));
            raw.setDatabaseName(tmp.filePath(QStringLiteral("lib.db")));
            QVERIFY(raw.open());
            QSqlQuery q(raw);
            QVERIFY(q.exec(QStringLiteral("SELECT display_date FROM collections WHERE id = %1").arg(colId)));
            QVERIFY(q.next());
            QCOMPARE(q.value(0).toLongLong(), qint64(123456789));
        }
        QSqlDatabase::removeDatabase(QStringLiteral("verify_date"));
    }

    void batchMediaFlagsAndAlbumsWorkInSingleTransaction() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());

        DatabaseManager db;
        QVERIFY(db.initialize(tmp.filePath(QStringLiteral("lib.db"))));
        const qint64 folderId = db.upsertFolderCollection(tmp.path(), QStringLiteral("pics"), 1000);
        const qint64 albumId = db.createAlbum(QStringLiteral("Favs"));
        QVERIFY(folderId > 0 && albumId > 0);

        QVector<qint64> ids;
        for (int i = 0; i < 4; ++i) {
            MediaRecord r;
            r.folderCollectionId = folderId;
            r.filename = QStringLiteral("img_%1.jpg").arg(i);
            r.fullPath = tmp.filePath(r.filename);
            r.fileSize = 100;
            r.fileMtime = 1000;
            r.dateTaken = 1000 + i;
            ids.push_back(db.upsertMediaItem(r));
        }

        QCOMPARE(db.addMediaListToCollection(albumId, ids), 4);
        QCOMPARE(db.getMediaForCollection(albumId, QStringLiteral("album")).size(), 4);

        const auto rots = db.rotateMediaBatch(ids, 90);
        QCOMPARE(rots.size(), 4);
        for (qint64 id : ids) {
            QCOMPARE(rots.value(id), 90);
            QCOMPARE(db.getMediaById(id).rotation, 90);
        }

        QVector<QPair<qint64, bool>> starUpdates = {{ids[0], true}, {ids[1], true}, {ids[2], false}};
        QVERIFY(db.setMediaStarredBatch(starUpdates));
        QVERIFY(db.getMediaById(ids[0]).isStarred);
        QVERIFY(db.getMediaById(ids[1]).isStarred);
        QVERIFY(!db.getMediaById(ids[2]).isStarred);

        QVERIFY(db.setMediaHiddenBatch({ids[0], ids[3]}, true));
        QVERIFY(db.getMediaById(ids[0]).isHidden);
        QVERIFY(!db.getMediaById(ids[1]).isHidden);
        QVERIFY(db.getMediaById(ids[3]).isHidden);

        QCOMPARE(db.removeMediaListFromCollection(albumId, {ids[0], ids[1]}), 2);
        QCOMPARE(db.getMediaForCollection(albumId, QStringLiteral("album"), {}, false, true).size(), 2);
    }

    void mediaImageResponseCanBeCanceled() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString imgPath = makeImage(tmp.filePath(QStringLiteral("big.jpg")), 320, 240);

        MediaImageProvider provider;
        const QString id = QString::fromUtf8(QUrl::toPercentEncoding(imgPath)) + QStringLiteral("?b=0.2&c=1.2&rot=90");
        std::unique_ptr<QQuickImageResponse> resp(provider.requestImageResponse(id, QSize()));
        QVERIFY(resp != nullptr);

        QSignalSpy finishedSpy(resp.get(), &QQuickImageResponse::finished);
        resp->cancel();
        QVERIFY(finishedSpy.count() > 0 || finishedSpy.wait(5000));
    }

    void asyncMoveUndoMergeAndReloadCompleteCleanly() {
        QTemporaryDir tmp;
        QVERIFY(tmp.isValid());
        const QString srcDir = tmp.filePath(QStringLiteral("src"));
        const QString dstDir = tmp.filePath(QStringLiteral("dst"));
        QVERIFY(QDir().mkpath(srcDir));
        QVERIFY(QDir().mkpath(dstDir));

        const QString p1 = makeImage(srcDir + QStringLiteral("/p1.jpg"));
        const QString p2 = makeImage(srcDir + QStringLiteral("/p2.jpg"));

        DatabaseManager db;
        QVERIFY(db.initialize(tmp.filePath(QStringLiteral("lib.db"))));
        const qint64 srcCol = db.upsertFolderCollection(srcDir, QStringLiteral("src"), 1000);
        MediaRecord r1;
        r1.folderCollectionId = srcCol;
        r1.filename = QStringLiteral("p1.jpg");
        r1.fullPath = p1;
        r1.fileSize = QFileInfo(p1).size();
        r1.fileMtime = 1000;
        r1.dateTaken = 1000;
        const qint64 id1 = db.upsertMediaItem(r1);

        MediaRecord r2 = r1;
        r2.filename = QStringLiteral("p2.jpg");
        r2.fullPath = p2;
        r2.fileSize = QFileInfo(p2).size();
        const qint64 id2 = db.upsertMediaItem(r2);

        FolderScanner scanner(&db);
        ThumbnailProvider thumbs(tmp.filePath(QStringLiteral("thumbs")));
        MediaImageProvider mediaProv;
        AppController controller(&db, &scanner, &thumbs, &mediaProv);
        controller.reloadLibrarySync();

        // Async move of p1
        QSignalSpy moveSpy(&controller, &AppController::moveFinished);
        const QVariantMap qres = controller.moveMediaToFolder({id1}, dstDir, false);
        QCOMPARE(qres.value(QStringLiteral("queued")).toInt(), 1);
        QVERIFY(moveSpy.wait(10000));
        QCOMPARE(moveSpy.first().first().toMap().value(QStringLiteral("moved")).toInt(), 1);
        QVERIFY(QFileInfo::exists(dstDir + QStringLiteral("/p1.jpg")));
        QVERIFY(!QFileInfo::exists(p1));
        QCOMPARE(db.getMediaById(id1).fullPath, QDir::cleanPath(dstDir + QStringLiteral("/p1.jpg")));

        // Async undo
        QVERIFY(controller.canUndoMove());
        controller.undoLastMove();
        QTRY_VERIFY_WITH_TIMEOUT(QFileInfo::exists(p1), 10000);
        QCOMPARE(db.getMediaById(id1).fullPath, QDir::cleanPath(p1));

        // Async merge src -> dst (trashEmptySource = true)
        moveSpy.clear();
        const QVariantMap mres = controller.mergeFolderInto(srcCol, srcDir, dstDir, true);
        QCOMPARE(mres.value(QStringLiteral("queued")).toInt(), 1);
        QVERIFY(moveSpy.wait(10000));
        const QVariantMap mergeFinal = moveSpy.first().first().toMap();
        QCOMPARE(mergeFinal.value(QStringLiteral("moved")).toInt(), 2);
        QVERIFY(mergeFinal.value(QStringLiteral("sourceRemoved")).toBool());
        QVERIFY(QFileInfo::exists(dstDir + QStringLiteral("/p1.jpg")));
        QVERIFY(QFileInfo::exists(dstDir + QStringLiteral("/p2.jpg")));

        // Async reloadLibrary completes cleanly
        QSignalSpy albumsSpy(&controller, &AppController::albumsChanged);
        controller.reloadLibrary();
        QVERIFY(albumsSpy.wait(10000));
        QCOMPARE(db.getMediaById(id2).fullPath, QDir::cleanPath(dstDir + QStringLiteral("/p2.jpg")));

        controller.shutdownBackgroundJobs();
    }
};

QTEST_GUILESS_MAIN(TestPerfAndAsyncFixes)
#include "tst_perf_and_async_fixes.moc"
