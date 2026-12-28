#include "AndroidMtpImporter.h"
#include "db/DatabaseManager.h"

#include <QCryptographicHash>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QMimeDatabase>
#include <QSaveFile>
#include <QSet>
#include <QUuid>
#include <QtConcurrent>

#ifdef Q_OS_WIN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#ifdef __MINGW32__
// MinGW-w64's portabledeviceguids lacks many WPD GUIDs and property keys; define them here.
#include <initguid.h>
#endif
#include <portabledeviceapi.h>
#include <portabledevice.h>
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

QString uniquePathForFileName(const QDir& destDir, const QString& filename) {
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

// Empty if the sanitised name would still escape destDir; the caller's copy/rename then fails.
QString uniqueDestinationPath(const QDir& destDir, const QString& deviceFileName) {
    const QString path = uniquePathForFileName(destDir, AndroidMtpImporter::sanitizeDeviceFileName(deviceFileName));
    return AndroidMtpImporter::isDirectChildPath(destDir.absolutePath(), path) ? path : QString();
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
                } else if (inDcim && !name.isEmpty()) {
                    const QString safeName = AndroidMtpImporter::sanitizeDeviceFileName(name);
                    if (isImportableMediaName(safeName)) {
                        ULONGLONG sz = 0;
                        vals->GetUnsignedLargeIntegerValue(WPD_OBJECT_SIZE, &sz);
                        outItems.push_back({std::wstring(objId), safeName, static_cast<qint64>(sz)});
                    }
                }
                vals->Release();
            }
            CoTaskMemFree(objId);
        }
    }
    enumIds->Release();
}

bool transferMtpObjectToFile(IPortableDeviceResources* resources, LPCWSTR objectId, const QString& destTempPath,
                             qint64 expectedSize) {
    IStream* stream = nullptr;
    DWORD optimalBuf = 0;
    HRESULT hr = resources->GetStream(objectId, WPD_RESOURCE_DEFAULT, STGM_READ, &optimalBuf, &stream);
    if (FAILED(hr) || !stream) return false;

    const DWORD bufSize = qBound<DWORD>(65536, optimalBuf, 1024 * 1024);
    const bool ok = AndroidMtpImporter::copyStreamToFile(
        [stream](char* data, qint64 maxLen) -> qint64 {
            ULONG bytesRead = 0;
            const HRESULT readHr = stream->Read(data, static_cast<ULONG>(maxLen), &bytesRead);
            return FAILED(readHr) ? qint64(-1) : static_cast<qint64>(bytesRead);
        },
        destTempPath, expectedSize, static_cast<qint64>(bufSize));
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

bool AndroidMtpImporter::copyStreamToFile(const ReadChunkFn& readChunk, const QString& destPath,
                                          qint64 expectedSize, qint64 bufferSize) {
    if (!readChunk || bufferSize <= 0) return false;

    QSaveFile out(destPath);
    if (!out.open(QIODevice::WriteOnly)) return false;

    QByteArray buffer(bufferSize, Qt::Uninitialized);
    qint64 total = 0;
    for (;;) {
        const qint64 n = readChunk(buffer.data(), bufferSize);
        if (n == 0) break;
        if (n < 0) {
            // Some streams report end of stream as an error: accept it only once all announced bytes arrived.
            if (expectedSize > 0 && total == expectedSize) break;
            return false;
        }
        if (n > bufferSize) return false;
        total += n;
        if (expectedSize > 0 && total > expectedSize) return false;
        if (out.write(buffer.constData(), n) != n) return false;
    }
    if (expectedSize > 0 && total != expectedSize) return false;
    if (!out.commit()) return false;
    if (QFileInfo(destPath).size() != total) {
        QFile::remove(destPath);
        return false;
    }
    return true;
}

bool AndroidMtpImporter::isCompleteCopy(qint64 deviceSize, qint64 localSize) {
    return deviceSize > 0 && localSize == deviceSize;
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

QString AndroidMtpImporter::sanitizeDeviceFileName(const QString& deviceFileName) {
    constexpr qsizetype maxNameBytes = 200; // leaves room for a "_<n>" suffix below the usual 255 limit
    constexpr qsizetype maxExtChars = 16;

    const auto stripTrailingDotsAndSpaces = [](QString& s) {
        while (s.endsWith('.') || s.endsWith(' ')) s.chop(1);
    };
    // Reserved also with an extension ("NUL.jpg"); superscript 1-3 count as COM/LPT digits.
    const auto isReservedDosName = [](const QString& s) {
        QString stem = s.section('.', 0, 0).toUpper();
        while (stem.endsWith(' ')) stem.chop(1);
        if (stem == "CON" || stem == "PRN" || stem == "AUX" || stem == "NUL" ||
            stem == "CONIN$" || stem == "CONOUT$") {
            return true;
        }
        if (stem.size() != 4 || !(stem.startsWith("COM") || stem.startsWith("LPT"))) return false;
        const char16_t digit = stem[3].unicode();
        return (digit >= u'0' && digit <= u'9') || digit == 0x00B9 || digit == 0x00B2 || digit == 0x00B3;
    };

    QString name = deviceFileName.mid(qMax(deviceFileName.lastIndexOf('/'), deviceFileName.lastIndexOf('\\')) + 1);
    for (qsizetype i = 0; i < name.size(); ++i) {
        const QChar c = name[i];
        if (c.isHighSurrogate() && i + 1 < name.size() && name[i + 1].isLowSurrogate()) {
            ++i;
            continue;
        }
        // An unpaired surrogate has no UTF-8 form, so the byte limit below would not count it.
        if (c.isSurrogate() || c.category() == QChar::Other_Control || QStringLiteral("<>:\"|?*").contains(c)) {
            name[i] = '_';
        }
    }
    // Also empties "." and "..".
    stripTrailingDotsAndSpaces(name);
    if (isReservedDosName(name)) name.prepend('_');

    if (name.toUtf8().size() > maxNameBytes) {
        const qsizetype dot = name.lastIndexOf('.');
        const QString ext = (dot > 0 && name.size() - dot - 1 <= maxExtChars) ? name.mid(dot) : QString();
        const qsizetype budget = maxNameBytes - ext.toUtf8().size();
        QString base = name.left(name.size() - ext.size());
        base.truncate(budget); // a UTF-16 code unit takes at least one UTF-8 byte
        if (!base.isEmpty() && base.back().isHighSurrogate()) base.chop(1);
        while (base.toUtf8().size() > budget) {
            base.chop(base.size() > 1 && base.back().isLowSurrogate() ? 2 : 1);
        }
        stripTrailingDotsAndSpaces(base);
        name = base + ext;
        if (isReservedDosName(name)) name.prepend('_');
    }
    return name.isEmpty() ? QStringLiteral("unnamed") : name;
}

bool AndroidMtpImporter::isDirectChildPath(const QString& dirPath, const QString& filePath) {
    if (dirPath.isEmpty() || filePath.isEmpty()) return false;
    QString dir = QDir::cleanPath(QDir(dirPath).absolutePath());
    if (!dir.endsWith('/')) dir += '/';
    const QString file = QDir::cleanPath(QFileInfo(filePath).absoluteFilePath());
    if (!file.startsWith(dir)) return false;
    const QString leaf = file.mid(dir.size());
    return !leaf.isEmpty() && leaf != "." && leaf != ".." && !leaf.contains('/') && !leaf.contains('\\');
}

QString AndroidMtpImporter::safeDestinationPath(const QString& destDirPath, const QString& deviceFileName) {
    return uniqueDestinationPath(QDir(destDirPath), deviceFileName);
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
        int failed = 0;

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

                // 0xFFFFFFFF is the 32-bit MTP marker for "4 GiB or more", not a size: treat it as unknown.
                const qint64 deviceSize = (item.fileSize == Q_INT64_C(0xFFFFFFFF)) ? 0 : item.fileSize;

                QString tempPath = destDir.absoluteFilePath(".tmp_" + QUuid::createUuid().toString(QUuid::Id128));
                if (!transferMtpObjectToFile(resources, item.objectId.c_str(), tempPath, deviceSize)) {
                    QFile::remove(tempPath);
                    ++failed;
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
                    if (deleteAfterImport && isCompleteCopy(deviceSize, QFileInfo(finalPath).size())) {
                        importedObjectIds.push_back(item.objectId);
                    }
                } else {
                    QFile::remove(tempPath);
                    ++failed;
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
            const qint64 sourceSize = fi.size();
            if (QFile::copy(fi.absoluteFilePath(), finalPath)) {
                const qint64 copiedSize = QFileInfo(finalPath).size();
                if (copiedSize != sourceSize) {
                    QFile::remove(finalPath);
                    ++failed;
                    continue;
                }
                ++imported;
                if (deleteAfterImport && isCompleteCopy(sourceSize, copiedSize)) {
                    importedSourcePaths.push_back(fi.absoluteFilePath());
                }
            } else {
                ++failed;
            }
        }
        if (deleteAfterImport && !m_cancel.load(std::memory_order_relaxed) && !importedSourcePaths.isEmpty()) {
            emit importProgress(total, total, imported, skipped, "Deleting imported files from Android device...");
            for (const QString& srcPath : importedSourcePaths) {
                QFile::remove(srcPath);
            }
        }
#endif

        emit importFinished(imported, skipped, destPath, QString(), failed);
    });
}
