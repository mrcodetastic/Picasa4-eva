#include "AndroidMtpImporter.h"
#include "db/DatabaseManager.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QSet>
#include <QUuid>
#include <QtConcurrent>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <PortableDeviceApi.h>
#include <PortableDevice.h>
#include <string>
#include <vector>
#endif

namespace {

bool isImportableMediaName(const QString& filename) {
    static const QSet<QString> exts = {
        "jpg", "jpeg", "png", "webp", "bmp", "gif", "tif", "tiff", "heic", "heif",
        "mp4", "mov", "avi", "mkv", "wmv", "m4v", "webm", "flv", "3gp", "3g2",
        "mpg", "mpeg", "mts", "m2ts", "ts", "ogv", "hevc", "h264", "h265"
    };
    QString suffix = QFileInfo(filename).suffix().toLower();
    if (exts.contains(suffix)) return true;
    QMimeDatabase mimeDb;
    QMimeType mt = mimeDb.mimeTypeForFile(filename, QMimeDatabase::MatchExtension);
    return mt.isValid() && (mt.name().startsWith("image/") || mt.name().startsWith("video/"));
}

QString computeFingerprint(const QString& fullPath, qint64 fileSize) {
    QFile f(fullPath);
    if (!f.open(QIODevice::ReadOnly)) return {};
    QCryptographicHash hash(QCryptographicHash::Sha256);
    hash.addData(QByteArray::number(fileSize));
    constexpr qint64 chunkSize = 65536;
    hash.addData(f.read(chunkSize));
    if (fileSize > chunkSize) {
        f.seek(qMax<qint64>(chunkSize, fileSize - chunkSize));
        hash.addData(f.read(chunkSize));
    }
    return QString::fromLatin1(hash.result().toHex());
}

QString uniqueDestinationPath(const QDir& destDir, const QString& filename) {
    QString candidate = destDir.absoluteFilePath(filename);
    if (!QFileInfo::exists(candidate)) return candidate;
    QFileInfo fi(filename);
    QString base = fi.completeBaseName();
    QString ext = fi.suffix();
    for (int n = 1; n < 10000; ++n) {
        QString name = ext.isEmpty() ? QString("%1_%2").arg(base).arg(n)
                                     : QString("%1_%2.%3").arg(base).arg(n).arg(ext);
        candidate = destDir.absoluteFilePath(name);
        if (!QFileInfo::exists(candidate)) return candidate;
    }
    return destDir.absoluteFilePath(QUuid::createUuid().toString(QUuid::Id128) + "_" + filename);
}

#ifdef Q_OS_WIN

struct ScopedComMtp {
    bool initialized = false;
    ScopedComMtp() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        if (hr == RPC_E_CHANGED_MODE) {
            hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        }
        initialized = SUCCEEDED(hr);
    }
    ~ScopedComMtp() {
        if (initialized) CoUninitialize();
    }
};

struct MtpMediaItem {
    std::wstring objectId;
    QString filename;
    qint64 fileSize = 0;
};

void collectMtpMediaRecursive(IPortableDeviceContent* content,
                              IPortableDeviceProperties* props,
                              IPortableDeviceKeyCollection* keys,
                              LPCWSTR parentId,
                              std::vector<MtpMediaItem>& outItems,
                              const std::atomic<bool>& cancelFlag,
                              int depth = 0,
                              bool inDcim = false) {
    if (cancelFlag.load(std::memory_order_relaxed) || depth > 8) return;

    IEnumPortableDeviceObjectIDs* enumIds = nullptr;
    if (FAILED(content->EnumObjects(0, parentId, nullptr, &enumIds)) || !enumIds) return;

    constexpr ULONG batchSize = 32;
    LPWSTR objectIds[batchSize];
    ULONG fetched = 0;

    while (!cancelFlag.load(std::memory_order_relaxed) &&
           SUCCEEDED(enumIds->Next(batchSize, objectIds, &fetched)) && fetched > 0) {
        for (ULONG i = 0; i < fetched; ++i) {
            LPWSTR objId = objectIds[i];
            IPortableDeviceValues* vals = nullptr;
            if (SUCCEEDED(props->GetValues(objId, keys, &vals)) && vals) {
                GUID contentType{};
                vals->GetGuidValue(WPD_OBJECT_CONTENT_TYPE, &contentType);

                LPWSTR namePtr = nullptr;
                QString name;
                if (SUCCEEDED(vals->GetStringValue(WPD_OBJECT_ORIGINAL_FILE_NAME, &namePtr)) && namePtr) {
                    name = QString::fromWCharArray(namePtr);
                    CoTaskMemFree(namePtr);
                } else if (SUCCEEDED(vals->GetStringValue(WPD_OBJECT_NAME, &namePtr)) && namePtr) {
                    name = QString::fromWCharArray(namePtr);
                    CoTaskMemFree(namePtr);
                }

                if (contentType == WPD_CONTENT_TYPE_FOLDER || contentType == WPD_CONTENT_TYPE_FUNCTIONAL_OBJECT) {
                    if (inDcim) {
                        if (!name.startsWith('.')) {
                            collectMtpMediaRecursive(content, props, keys, objId, outItems, cancelFlag, depth + 1, true);
                        }
                    } else if (name.compare("DCIM", Qt::CaseInsensitive) == 0) {
                        collectMtpMediaRecursive(content, props, keys, objId, outItems, cancelFlag, depth + 1, true);
                    } else if (contentType == WPD_CONTENT_TYPE_FUNCTIONAL_OBJECT || depth == 0) {
                        // Recurse into storage roots (e.g. Internal shared storage / SD card) to find DCIM
                        collectMtpMediaRecursive(content, props, keys, objId, outItems, cancelFlag, depth + 1, false);
                    }
                } else if (inDcim && !name.isEmpty() && isImportableMediaName(name)) {
                    ULONGLONG sz = 0;
                    vals->GetUnsignedLargeIntegerValue(WPD_OBJECT_SIZE, &sz);
                    outItems.push_back({std::wstring(objId), name, static_cast<qint64>(sz)});
                }
                vals->Release();
            }
            CoTaskMemFree(objId);
        }
    }
    enumIds->Release();
}

bool transferMtpObjectToFile(IPortableDeviceResources* resources, LPCWSTR objectId, const QString& destTempPath) {
    IStream* stream = nullptr;
    DWORD optimalBuf = 0;
    HRESULT hr = resources->GetStream(objectId, WPD_RESOURCE_DEFAULT, STGM_READ, &optimalBuf, &stream);
    if (FAILED(hr) || !stream) return false;

    QFile out(destTempPath);
    if (!out.open(QIODevice::WriteOnly)) {
        stream->Release();
        return false;
    }

    const DWORD bufSize = qBound<DWORD>(65536, optimalBuf, 1024 * 1024);
    std::vector<char> buffer(bufSize);
    ULONG bytesRead = 0;
    bool ok = true;
    while (SUCCEEDED(stream->Read(buffer.data(), bufSize, &bytesRead)) && bytesRead > 0) {
        if (out.write(buffer.data(), static_cast<qint64>(bytesRead)) != static_cast<qint64>(bytesRead)) {
            ok = false;
            break;
        }
    }
    out.close();
    stream->Release();
    return ok;
}

#endif

} // namespace

AndroidMtpImporter::AndroidMtpImporter(QObject* parent) : QObject(parent) {}

bool AndroidMtpImporter::isDirectoryWritable(const QString& dirPath) {
    if (dirPath.trimmed().isEmpty()) return false;
    QDir dir(dirPath);
    if (!dir.exists()) return false;
    QString probe = dir.absoluteFilePath(".picasa4eva_write_test_" + QUuid::createUuid().toString(QUuid::Id128));
    QFile f(probe);
    if (!f.open(QIODevice::WriteOnly)) return false;
    f.close();
    f.remove();
    return true;
}

QVariantList AndroidMtpImporter::detectDevices() {
    QVariantList devices;

#ifdef Q_OS_WIN
    ScopedComMtp com;
    IPortableDeviceManager* manager = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_PortableDeviceManager, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&manager));
    if (FAILED(hr) || !manager) return devices;

    DWORD count = 0;
    if (SUCCEEDED(manager->GetDevices(nullptr, &count)) && count > 0) {
        std::vector<LPWSTR> devIds(count, nullptr);
        if (SUCCEEDED(manager->GetDevices(devIds.data(), &count))) {
            for (DWORD i = 0; i < count; ++i) {
                if (!devIds[i]) continue;
                QString idStr = QString::fromWCharArray(devIds[i]);
                QString friendly;

                DWORD nameLen = 0;
                if (SUCCEEDED(manager->GetDeviceFriendlyName(devIds[i], nullptr, &nameLen)) && nameLen > 0) {
                    std::vector<WCHAR> nameBuf(nameLen + 1, 0);
                    if (SUCCEEDED(manager->GetDeviceFriendlyName(devIds[i], nameBuf.data(), &nameLen))) {
                        friendly = QString::fromWCharArray(nameBuf.data()).trimmed();
                    }
                }

                // Filter out hard disks, SSDs, optical/network drives, and WPD file-system volume wrappers (e.g. "E:\")
                const QString idLower = idStr.toLower();
                bool isDiskOrVolume =
                    idLower.contains("storage#volume") ||
                    idLower.contains("wpdbusenumroot") ||
                    idLower.contains("usbstor#disk") ||
                    idLower.contains("scsi#disk") ||
                    idLower.contains("ide#disk") ||
                    idLower.contains("nvme");

                if (!isDiskOrVolume && friendly.size() >= 2 && friendly[1] == QChar(':') &&
                    friendly[0].isLetter() && (friendly.size() == 2 || (friendly.size() == 3 && (friendly[2] == QChar('\\') || friendly[2] == QChar('/'))))) {
                    QString rootPath = friendly.left(2) + "\\";
                    UINT driveType = GetDriveTypeW(reinterpret_cast<LPCWSTR>(rootPath.utf16()));
                    if (driveType == DRIVE_FIXED || driveType == DRIVE_CDROM ||
                        driveType == DRIVE_REMOTE || driveType == DRIVE_RAMDISK ||
                        driveType == DRIVE_REMOVABLE) {
                        isDiskOrVolume = true;
                    }
                }

                if (!isDiskOrVolume) {
                    if (friendly.isEmpty()) friendly = "Android Device (MTP)";
                    QVariantMap entry;
                    entry["deviceId"] = idStr;
                    entry["friendlyName"] = friendly;
                    devices.push_back(entry);
                }
                CoTaskMemFree(devIds[i]);
            }
        }
    }
    manager->Release();
#else
    // On Linux, detect GVFS-mounted MTP devices (/run/user/<uid>/gvfs/mtp:*)
    QString runtimeDir = qEnvironmentVariable("XDG_RUNTIME_DIR");
    if (!runtimeDir.isEmpty()) {
        QDir gvfsDir(runtimeDir + "/gvfs");
        if (gvfsDir.exists()) {
            for (const QFileInfo& fi : gvfsDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
                if (fi.fileName().startsWith("mtp:")) {
                    QVariantMap entry;
                    entry["deviceId"] = fi.absoluteFilePath();
                    entry["friendlyName"] = fi.fileName();
                    devices.push_back(entry);
                }
            }
        }
    }
#endif

    return devices;
}

void AndroidMtpImporter::cancelImport() {
    m_cancel.store(true, std::memory_order_relaxed);
}

AndroidMtpImporter::~AndroidMtpImporter() {
    cancelImport();
    waitForFinished();
}

void AndroidMtpImporter::waitForFinished() {
    m_pool.waitForDone();
}

void AndroidMtpImporter::startImportAsync(const QString& deviceId,
                                          const QString& targetRootDir,
                                          const QString& albumFolderName,
                                          bool excludeDuplicates,
                                          bool deleteAfterImport,
                                          DatabaseManager* db) {
    m_cancel.store(false, std::memory_order_relaxed);

    (void)QtConcurrent::run(&m_pool, [this, deviceId, targetRootDir, albumFolderName, excludeDuplicates, deleteAfterImport, db]() {
        if (!isDirectoryWritable(targetRootDir)) {
            emit importFinished(0, 0, QString(), "Default Import Target folder is not writable.");
            return;
        }

        QString cleanAlbum = albumFolderName.trimmed();
        cleanAlbum.replace('/', '_').replace('\\', '_').replace(':', '_');
        if (cleanAlbum.isEmpty()) {
            emit importFinished(0, 0, QString(), "Please enter a valid album/folder name.");
            return;
        }

        QDir rootDir(targetRootDir);
        if (!rootDir.mkpath(cleanAlbum)) {
            emit importFinished(0, 0, QString(), "Could not create destination folder: " + cleanAlbum);
            return;
        }
        QDir destDir(rootDir.absoluteFilePath(cleanAlbum));
        QString destPath = QDir::cleanPath(destDir.absolutePath());

        int imported = 0;
        int skipped = 0;

#ifdef Q_OS_WIN
        ScopedComMtp com;
        IPortableDeviceValues* clientInfo = nullptr;
        CoCreateInstance(CLSID_PortableDeviceValues, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&clientInfo));
        if (clientInfo) {
            clientInfo->SetStringValue(WPD_CLIENT_NAME, L"Picasa 4 (ever)");
            clientInfo->SetUnsignedIntegerValue(WPD_CLIENT_MAJOR_VERSION, 1);
            clientInfo->SetUnsignedIntegerValue(WPD_CLIENT_MINOR_VERSION, 0);
            clientInfo->SetUnsignedIntegerValue(WPD_CLIENT_REVISION, 0);
        }

        IPortableDevice* device = nullptr;
        HRESULT hr = CoCreateInstance(CLSID_PortableDeviceFTM, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&device));
        if (FAILED(hr) || !device) {
            if (clientInfo) clientInfo->Release();
            emit importFinished(0, 0, destPath, "Could not initialize Windows Portable Device interface.");
            return;
        }

        std::wstring wDevId = deviceId.toStdWString();
        hr = device->Open(wDevId.c_str(), clientInfo);
        if (clientInfo) clientInfo->Release();
        if (FAILED(hr)) {
            device->Release();
            emit importFinished(0, 0, destPath, "Could not open Android device. Make sure the phone is unlocked and in File Transfer (MTP) mode.");
            return;
        }

        IPortableDeviceContent* content = nullptr;
        IPortableDeviceProperties* props = nullptr;
        IPortableDeviceResources* resources = nullptr;
        IPortableDeviceKeyCollection* keys = nullptr;

        if (SUCCEEDED(device->Content(&content)) && content &&
            SUCCEEDED(content->Properties(&props)) && props &&
            SUCCEEDED(content->Transfer(&resources)) && resources &&
            SUCCEEDED(CoCreateInstance(CLSID_PortableDeviceKeyCollection, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&keys))) && keys) {

            keys->Add(WPD_OBJECT_NAME);
            keys->Add(WPD_OBJECT_ORIGINAL_FILE_NAME);
            keys->Add(WPD_OBJECT_CONTENT_TYPE);
            keys->Add(WPD_OBJECT_SIZE);

            emit importProgress(0, 0, 0, 0, "Scanning Android device for photos & videos...");
            std::vector<MtpMediaItem> found;
            collectMtpMediaRecursive(content, props, keys, WPD_DEVICE_OBJECT_ID, found, m_cancel);

            std::vector<std::wstring> importedObjectIds;
            const int total = static_cast<int>(found.size());
            for (int i = 0; i < total; ++i) {
                if (m_cancel.load(std::memory_order_relaxed)) break;
                const auto& item = found[i];
                emit importProgress(i + 1, total, imported, skipped, item.filename);

                QString tempPath = destDir.absoluteFilePath(".tmp_" + QUuid::createUuid().toString(QUuid::Id128));
                if (!transferMtpObjectToFile(resources, item.objectId.c_str(), tempPath)) {
                    QFile::remove(tempPath);
                    continue;
                }

                QFileInfo tfi(tempPath);
                qint64 actualSize = tfi.size();
                if (excludeDuplicates && db) {
                    QString fp = computeFingerprint(tempPath, actualSize);
                    if (!fp.isEmpty() && db->hasFingerprint(fp, actualSize)) {
                        QFile::remove(tempPath);
                        ++skipped;
                        continue;
                    }
                }

                QString finalPath = uniqueDestinationPath(destDir, item.filename);
                if (QFile::rename(tempPath, finalPath)) {
                    ++imported;
                    if (deleteAfterImport) {
                        importedObjectIds.push_back(item.objectId);
                    }
                } else {
                    QFile::remove(tempPath);
                }
            }

            if (deleteAfterImport && !m_cancel.load(std::memory_order_relaxed) && !importedObjectIds.empty()) {
                emit importProgress(total, total, imported, skipped, "Deleting imported files from Android device...");
                IPortableDevicePropVariantCollection* toDelete = nullptr;
                if (SUCCEEDED(CoCreateInstance(CLSID_PortableDevicePropVariantCollection, nullptr,
                                               CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&toDelete))) && toDelete) {
                    for (const auto& objId : importedObjectIds) {
                        PROPVARIANT pv;
                        PropVariantInit(&pv);
                        pv.vt = VT_LPWSTR;
                        pv.pwszVal = const_cast<LPWSTR>(objId.c_str());
                        toDelete->Add(&pv);
                    }
                    content->Delete(PORTABLE_DEVICE_DELETE_NO_RECURSION, toDelete, nullptr);
                    toDelete->Release();
                }
            }
        }

        if (keys) keys->Release();
        if (resources) resources->Release();
        if (props) props->Release();
        if (content) content->Release();
        device->Close();
        device->Release();
#else
        // Linux GVFS MTP mount copy (DCIM folders only)
        QVector<QFileInfo> found;
        QDirIterator it(deviceId, QDir::Files | QDir::Readable, QDirIterator::Subdirectories);
        while (it.hasNext() && !m_cancel.load(std::memory_order_relaxed)) {
            QFileInfo fi(it.next());
            if (fi.absoluteFilePath().contains("/DCIM/", Qt::CaseInsensitive) && isImportableMediaName(fi.fileName())) {
                found.push_back(fi);
            }
        }
        QStringList importedSourcePaths;
        const int total = found.size();
        for (int i = 0; i < total; ++i) {
            if (m_cancel.load(std::memory_order_relaxed)) break;
            const QFileInfo& fi = found[i];
            emit importProgress(i + 1, total, imported, skipped, fi.fileName());

            if (excludeDuplicates && db) {
                QString fp = computeFingerprint(fi.absoluteFilePath(), fi.size());
                if (!fp.isEmpty() && db->hasFingerprint(fp, fi.size())) {
                    ++skipped;
                    continue;
                }
            }
            QString finalPath = uniqueDestinationPath(destDir, fi.fileName());
            if (QFile::copy(fi.absoluteFilePath(), finalPath)) {
                ++imported;
                if (deleteAfterImport) {
                    importedSourcePaths.push_back(fi.absoluteFilePath());
                }
            }
        }
        if (deleteAfterImport && !m_cancel.load(std::memory_order_relaxed) && !importedSourcePaths.isEmpty()) {
            emit importProgress(total, total, imported, skipped, "Deleting imported files from Android device...");
            for (const QString& srcPath : importedSourcePaths) {
                QFile::remove(srcPath);
            }
        }
#endif

        emit importFinished(imported, skipped, destPath, QString());
    });
}
