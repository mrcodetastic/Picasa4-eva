#include "WinImageDecoder.h"

#ifdef Q_OS_WIN

#include <QDir>
#include <QTransform>
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shobjidl.h>
#include <wincodec.h>
#include <string>

namespace {

struct ScopedCom {
    bool initialized = false;
    ScopedCom() {
        HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
        initialized = SUCCEEDED(hr);
    }
    ~ScopedCom() {
        if (initialized) CoUninitialize();
    }
};

QImage hbitmapToQImage(HBITMAP hbmp) {
    if (!hbmp) return {};
    BITMAP bm{};
    if (!GetObject(hbmp, sizeof(BITMAP), &bm) || bm.bmWidth <= 0 || bm.bmHeight <= 0) {
        return {};
    }

    QImage img(bm.bmWidth, bm.bmHeight, QImage::Format_ARGB32);
    BITMAPINFO bi{};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = bm.bmWidth;
    bi.bmiHeader.biHeight = -bm.bmHeight; // top-down DIB
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    HDC hdc = GetDC(nullptr);
    int res = GetDIBits(hdc, hbmp, 0, static_cast<UINT>(bm.bmHeight), img.bits(), &bi, DIB_RGB_COLORS);
    ReleaseDC(nullptr, hdc);

    if (res == 0) return {};

    // Ensure opaque alpha if the shell returned 0 alpha in RGB32 pixels
    bool allAlphaZero = true;
    const int totalPixels = img.width() * img.height();
    const QRgb* scan = reinterpret_cast<const QRgb*>(img.constBits());
    for (int i = 0; i < totalPixels; i += qMax(1, totalPixels / 256)) {
        if (qAlpha(scan[i]) != 0) {
            allAlphaZero = false;
            break;
        }
    }
    if (allAlphaZero) {
        QRgb* dst = reinterpret_cast<QRgb*>(img.bits());
        for (int i = 0; i < totalPixels; ++i) {
            dst[i] |= 0xFF000000u;
        }
    }
    return img;
}

} // namespace

#include <QMutex>
#include <QMutexLocker>

QImage WinImageDecoder::loadShellThumbnail(const QString& filePath, int targetSize) {
    static QMutex shellThumbMutex;
    QMutexLocker lock(&shellThumbMutex);
    ScopedCom com;
    std::wstring wpath = QDir::toNativeSeparators(filePath).toStdWString();

    IShellItemImageFactory* factory = nullptr;
    HRESULT hr = SHCreateItemFromParsingName(wpath.c_str(), nullptr, IID_PPV_ARGS(&factory));
    if (FAILED(hr) || !factory) return {};

    SIZE sz{targetSize, targetSize};
    HBITMAP hbmp = nullptr;
    hr = factory->GetImage(sz, SIIGBF_THUMBNAILONLY | SIIGBF_BIGGERSIZEOK, &hbmp);
    factory->Release();

    if (FAILED(hr) || !hbmp) return {};
    QImage img = hbitmapToQImage(hbmp);
    DeleteObject(hbmp);
    return img;
}

QImage WinImageDecoder::loadWicImage(const QString& filePath) {
    ScopedCom com;
    std::wstring wpath = QDir::toNativeSeparators(filePath).toStdWString();

    IWICImagingFactory* wic = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&wic));
    if (FAILED(hr) || !wic) return {};

    IWICBitmapDecoder* decoder = nullptr;
    hr = wic->CreateDecoderFromFilename(wpath.c_str(), nullptr, GENERIC_READ, WICDecodeMetadataCacheOnDemand, &decoder);
    if (FAILED(hr) || !decoder) {
        wic->Release();
        return {};
    }

    IWICBitmapFrameDecode* frame = nullptr;
    hr = decoder->GetFrame(0, &frame);
    if (FAILED(hr) || !frame) {
        decoder->Release();
        wic->Release();
        return {};
    }

    // Read EXIF orientation if present via WIC metadata query reader
    int exifOrientation = 1;
    IWICMetadataQueryReader* meta = nullptr;
    if (SUCCEEDED(frame->GetMetadataQueryReader(&meta)) && meta) {
        PROPVARIANT prop;
        PropVariantInit(&prop);
        if (SUCCEEDED(meta->GetMetadataByName(L"/app1/ifd/{ushort=274}", &prop)) ||
            SUCCEEDED(meta->GetMetadataByName(L"System.Photo.Orientation", &prop))) {
            if (prop.vt == VT_UI2) exifOrientation = prop.uiVal;
            else if (prop.vt == VT_UI4) exifOrientation = static_cast<int>(prop.ulVal);
        }
        PropVariantClear(&prop);
        meta->Release();
    }

    IWICFormatConverter* converter = nullptr;
    hr = wic->CreateFormatConverter(&converter);
    QImage result;
    if (SUCCEEDED(hr) && converter) {
        hr = converter->Initialize(frame, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0, WICBitmapPaletteTypeCustom);
        if (SUCCEEDED(hr)) {
            UINT w = 0, h = 0;
            if (SUCCEEDED(converter->GetSize(&w, &h)) && w > 0 && h > 0) {
                QImage img(static_cast<int>(w), static_cast<int>(h), QImage::Format_ARGB32);
                const UINT stride = static_cast<UINT>(img.bytesPerLine());
                const UINT bufSize = stride * h;
                if (SUCCEEDED(converter->CopyPixels(nullptr, stride, bufSize, img.bits()))) {
                    result = img;
                }
            }
        }
        converter->Release();
    }

    frame->Release();
    decoder->Release();
    wic->Release();

    if (!result.isNull()) {
        switch (exifOrientation) {
            case 2: result = result.mirrored(true, false); break;
            case 3: result = result.transformed(QTransform().rotate(180)); break;
            case 4: result = result.mirrored(false, true); break;
            case 5: result = result.transformed(QTransform().rotate(90)).mirrored(true, false); break;
            case 6: result = result.transformed(QTransform().rotate(90)); break;
            case 7: result = result.transformed(QTransform().rotate(270)).mirrored(true, false); break;
            case 8: result = result.transformed(QTransform().rotate(270)); break;
            default: break;
        }
    }
    return result;
}

#else

QImage WinImageDecoder::loadShellThumbnail(const QString&, int) { return {}; }
QImage WinImageDecoder::loadWicImage(const QString&) { return {}; }

#endif
