#ifdef _MSC_VER // MinGW-w64 lacks C++/WinRT

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <unknwn.h>
#include <shobjidl_core.h>

#include <winrt/base.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.ApplicationModel.DataTransfer.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Streams.h>

#include <algorithm>
#include <cwctype>
#include <string>
#include <vector>

namespace {

struct ShareSessionState {
    HWND hwnd = nullptr;
    winrt::Windows::ApplicationModel::DataTransfer::DataTransferManager dtm{ nullptr };
    winrt::event_token token{};
    bool registered = false;
    std::vector<std::wstring> pendingPaths;
    std::wstring pendingTitle;
};

ShareSessionState& shareState() {
    static ShareSessionState state;
    return state;
}

bool isJpegPath(const std::wstring& path) {
    const auto dot = path.find_last_of(L'.');
    if (dot == std::wstring::npos) return false;
    std::wstring ext = path.substr(dot);
    std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) {
        return static_cast<wchar_t>(std::towlower(c));
    });
    return ext == L".jpg" || ext == L".jpeg";
}

winrt::fire_and_forget handleDataRequested(
    winrt::Windows::ApplicationModel::DataTransfer::DataTransferManager const&,
    winrt::Windows::ApplicationModel::DataTransfer::DataRequestedEventArgs const& args) {
    using namespace winrt::Windows::ApplicationModel::DataTransfer;
    using namespace winrt::Windows::Storage;
    using namespace winrt::Windows::Storage::Streams;

    auto request = args.Request();
    auto deferral = request.GetDeferral();

    // Snapshot pending share payload before any co_await suspension point.
    const auto paths = shareState().pendingPaths;
    const auto title = shareState().pendingTitle;

    try {
        auto data = request.Data();
        data.Properties().Title(title.empty() ? L"Share Photo" : title);
        data.RequestedOperation(DataPackageOperation::Copy);

        std::vector<IStorageItem> storageItems;
        storageItems.reserve(paths.size());
        StorageFile firstJpegFile{ nullptr };

        for (const auto& path : paths) {
            auto file = co_await StorageFile::GetFileFromPathAsync(path);
            if (file) {
                if (!firstJpegFile && isJpegPath(path)) {
                    firstJpegFile = file;
                }
                storageItems.push_back(file);
            }
        }

        if (!storageItems.empty()) {
            data.SetStorageItems(storageItems);
            if (firstJpegFile) {
                auto thumbRef = RandomAccessStreamReference::CreateFromFile(firstJpegFile);
                data.Properties().Thumbnail(thumbRef);
            }
        } else {
            request.FailWithDisplayText(L"No files available to share.");
        }
    } catch (winrt::hresult_error const& ex) {
        request.FailWithDisplayText(ex.message());
    } catch (...) {
        request.FailWithDisplayText(L"Failed to prepare files for sharing.");
    }

    deferral.Complete();
}

bool showWindowsShareNative(HWND hwnd,
                            const std::vector<std::wstring>& nativePaths,
                            const std::wstring& title,
                            std::wstring& errorOut) {
    using namespace winrt::Windows::ApplicationModel::DataTransfer;

    if (!hwnd) {
        errorOut = L"No active window available for Windows Share.";
        return false;
    }
    if (nativePaths.empty()) {
        errorOut = L"No files to share.";
        return false;
    }

    try {
        auto interop = winrt::get_activation_factory<DataTransferManager, IDataTransferManagerInterop>();
        auto& state = shareState();

        if (!state.registered || state.hwnd != hwnd || !state.dtm) {
            if (state.registered && state.dtm) {
                state.dtm.DataRequested(state.token);
            }
            state.dtm = nullptr;
            state.registered = false;
            state.hwnd = hwnd;

            winrt::check_hresult(interop->GetForWindow(
                hwnd,
                winrt::guid_of<IDataTransferManager>(),
                winrt::put_abi(state.dtm)));

            state.token = state.dtm.DataRequested(
                [](DataTransferManager const& sender, DataRequestedEventArgs const& args) {
                    handleDataRequested(sender, args);
                });
            state.registered = true;
        }

        state.pendingPaths = nativePaths;
        state.pendingTitle = title;

        winrt::check_hresult(interop->ShowShareUIForWindow(hwnd));
        return true;
    } catch (winrt::hresult_error const& ex) {
        errorOut = std::wstring(ex.message().c_str());
        return false;
    } catch (...) {
        errorOut = L"Failed to open Windows Share dialog.";
        return false;
    }
}

} // namespace

#endif // _MSC_VER

#include "WinShareHelper.h"
#include <QDir>

bool WinShareHelper::showShareUi(quintptr hwnd,
                                 const QStringList& filePaths,
                                 const QString& title,
                                 QString* errorOut) {
#ifdef _MSC_VER
    std::vector<std::wstring> nativePaths;
    nativePaths.reserve(static_cast<size_t>(filePaths.size()));
    for (const QString& p : filePaths) {
        if (!p.isEmpty()) {
            nativePaths.push_back(QDir::toNativeSeparators(p).toStdWString());
        }
    }

    std::wstring err;
    const bool ok = showWindowsShareNative(
        reinterpret_cast<HWND>(hwnd),
        nativePaths,
        title.toStdWString(),
        err);
    if (!ok && errorOut) {
        *errorOut = QString::fromStdWString(err);
    }
    return ok;
#else
    Q_UNUSED(hwnd);
    Q_UNUSED(filePaths);
    Q_UNUSED(title);
    if (errorOut) {
        *errorOut = QStringLiteral("Native Share UI is not available in this build.");
    }
    return false;
#endif
}
