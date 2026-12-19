/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-3.0-or-later
 */

// Explorer thumbnail provider for .procreate files. Procreate stores a PNG
// thumbnail at QuickLook/Thumbnail.png inside the document; this COM server
// hands that image to Explorer and renders nothing itself. The installer
// registers it under the extension's shellex key only, so the default
// program of .procreate stays as it is.

#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <objbase.h>
#include <propsys.h>
#include <thumbcache.h>
#include <wincodec.h>

#include <new>

#include "StoredThumbnailArchive.h"

namespace
{
// {C5328C2E-C31D-494F-AD54-DD66DBA207EC}
const CLSID CLSID_LibrePaintProcreateThumbnail =
    {0xc5328c2e, 0xc31d, 0x494f, {0xad, 0x54, 0xdd, 0x66, 0xdb, 0xa2, 0x07, 0xec}};

// IID_IThumbnailProvider, which the MinGW-w64 import libraries lack.
const IID thumbnailProviderIid = {0xe357fccd, 0xa995, 0x4576, {0xb0, 0x1f, 0x23, 0x46, 0x30, 0x15, 0x4e, 0x96}};

const char *const thumbnailEntry = "QuickLook/Thumbnail.png";

LONG objectCount = 0;
LONG lockCount = 0;

// Reads from the stream Explorer passes in, without changing what the
// stream holds.
librepaint::ArchiveReader streamReader(IStream *stream)
{
    return [stream](uint64_t offset, void *buffer, size_t size) {
        LARGE_INTEGER position;
        position.QuadPart = LONGLONG(offset);
        if (FAILED(stream->Seek(position, STREAM_SEEK_SET, nullptr))) {
            return false;
        }
        char *target = static_cast<char *>(buffer);
        while (size > 0) {
            const ULONG chunk = size > 0x10000000 ? 0x10000000 : ULONG(size);
            ULONG done = 0;
            if (FAILED(stream->Read(target, chunk, &done)) || done == 0) {
                return false;
            }
            target += done;
            size -= done;
        }
        return true;
    };
}

// Decodes the PNG, fits it into a square of cx pixels and returns a
// top-down 32-bit BGRA bitmap with straight alpha.
HRESULT bitmapFromPng(const std::vector<unsigned char> &png, UINT cx, HBITMAP *bitmap)
{
    IWICImagingFactory *factory = nullptr;
    HRESULT hr = CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
                                  IID_IWICImagingFactory, reinterpret_cast<void **>(&factory));
    if (FAILED(hr)) {
        return hr;
    }
    IWICStream *stream = nullptr;
    IWICBitmapDecoder *decoder = nullptr;
    IWICBitmapFrameDecode *frame = nullptr;
    IWICBitmapScaler *scaler = nullptr;
    IWICFormatConverter *converter = nullptr;

    hr = factory->CreateStream(&stream);
    if (SUCCEEDED(hr)) {
        hr = stream->InitializeFromMemory(const_cast<BYTE *>(png.data()), DWORD(png.size()));
    }
    if (SUCCEEDED(hr)) {
        hr = factory->CreateDecoderFromStream(stream, nullptr, WICDecodeMetadataCacheOnDemand, &decoder);
    }
    if (SUCCEEDED(hr)) {
        hr = decoder->GetFrame(0, &frame);
    }
    UINT width = 0;
    UINT height = 0;
    if (SUCCEEDED(hr)) {
        hr = frame->GetSize(&width, &height);
    }
    if (SUCCEEDED(hr) && (width == 0 || height == 0)) {
        hr = E_FAIL;
    }
    IWICBitmapSource *source = frame;
    if (SUCCEEDED(hr) && (width > cx || height > cx)) {
        const UINT scaledWidth = width >= height ? cx : UINT((UINT64(width) * cx + height / 2) / height);
        const UINT scaledHeight = width >= height ? UINT((UINT64(height) * cx + width / 2) / width) : cx;
        hr = factory->CreateBitmapScaler(&scaler);
        if (SUCCEEDED(hr)) {
            hr = scaler->Initialize(frame, scaledWidth ? scaledWidth : 1, scaledHeight ? scaledHeight : 1,
                                    WICBitmapInterpolationModeFant);
        }
        if (SUCCEEDED(hr)) {
            source = scaler;
            width = scaledWidth ? scaledWidth : 1;
            height = scaledHeight ? scaledHeight : 1;
        }
    }
    if (SUCCEEDED(hr)) {
        hr = factory->CreateFormatConverter(&converter);
    }
    if (SUCCEEDED(hr)) {
        hr = converter->Initialize(source, GUID_WICPixelFormat32bppBGRA, WICBitmapDitherTypeNone, nullptr, 0.0,
                                   WICBitmapPaletteTypeCustom);
    }
    if (SUCCEEDED(hr)) {
        BITMAPINFO info = {};
        info.bmiHeader.biSize = sizeof(info.bmiHeader);
        info.bmiHeader.biWidth = LONG(width);
        info.bmiHeader.biHeight = -LONG(height);
        info.bmiHeader.biPlanes = 1;
        info.bmiHeader.biBitCount = 32;
        info.bmiHeader.biCompression = BI_RGB;
        void *pixels = nullptr;
        HBITMAP created = CreateDIBSection(nullptr, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
        if (!created) {
            hr = E_OUTOFMEMORY;
        } else {
            hr = converter->CopyPixels(nullptr, width * 4, width * 4 * height, static_cast<BYTE *>(pixels));
            if (SUCCEEDED(hr)) {
                *bitmap = created;
            } else {
                DeleteObject(created);
            }
        }
    }

    if (converter) converter->Release();
    if (scaler) scaler->Release();
    if (frame) frame->Release();
    if (decoder) decoder->Release();
    if (stream) stream->Release();
    factory->Release();
    return hr;
}

class ProcreateThumbnailProvider : public IThumbnailProvider, public IInitializeWithStream
{
public:
    ProcreateThumbnailProvider()
    {
        InterlockedIncrement(&objectCount);
    }

    virtual ~ProcreateThumbnailProvider()
    {
        if (m_stream) {
            m_stream->Release();
        }
        InterlockedDecrement(&objectCount);
    }

    IFACEMETHODIMP QueryInterface(REFIID riid, void **object) override
    {
        if (!object) {
            return E_POINTER;
        }
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, thumbnailProviderIid)) {
            *object = static_cast<IThumbnailProvider *>(this);
        } else if (IsEqualIID(riid, IID_IInitializeWithStream)) {
            *object = static_cast<IInitializeWithStream *>(this);
        } else {
            *object = nullptr;
            return E_NOINTERFACE;
        }
        AddRef();
        return S_OK;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override
    {
        return ULONG(InterlockedIncrement(&m_references));
    }

    IFACEMETHODIMP_(ULONG) Release() override
    {
        const LONG references = InterlockedDecrement(&m_references);
        if (references == 0) {
            delete this;
        }
        return ULONG(references);
    }

    IFACEMETHODIMP Initialize(IStream *stream, DWORD) override
    {
        if (m_stream) {
            return HRESULT_FROM_WIN32(ERROR_ALREADY_INITIALIZED);
        }
        if (!stream) {
            return E_INVALIDARG;
        }
        stream->AddRef();
        m_stream = stream;
        return S_OK;
    }

    IFACEMETHODIMP GetThumbnail(UINT cx, HBITMAP *bitmap, WTS_ALPHATYPE *alpha) override
    {
        if (!bitmap || !alpha || cx == 0) {
            return E_INVALIDARG;
        }
        *bitmap = nullptr;
        *alpha = WTSAT_ARGB;
        if (!m_stream) {
            return E_UNEXPECTED;
        }
        STATSTG status = {};
        if (FAILED(m_stream->Stat(&status, STATFLAG_NONAME))) {
            return E_FAIL;
        }
        const std::vector<unsigned char> png =
            librepaint::readArchiveEntry(streamReader(m_stream), status.cbSize.QuadPart, thumbnailEntry);
        if (png.empty()) {
            return E_FAIL;
        }
        return bitmapFromPng(png, cx, bitmap);
    }

private:
    LONG m_references = 1;
    IStream *m_stream = nullptr;
};

class ClassFactory : public IClassFactory
{
public:
    IFACEMETHODIMP QueryInterface(REFIID riid, void **object) override
    {
        if (!object) {
            return E_POINTER;
        }
        if (IsEqualIID(riid, IID_IUnknown) || IsEqualIID(riid, IID_IClassFactory)) {
            *object = static_cast<IClassFactory *>(this);
            AddRef();
            return S_OK;
        }
        *object = nullptr;
        return E_NOINTERFACE;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override
    {
        return ULONG(InterlockedIncrement(&m_references));
    }

    IFACEMETHODIMP_(ULONG) Release() override
    {
        const LONG references = InterlockedDecrement(&m_references);
        if (references == 0) {
            delete this;
        }
        return ULONG(references);
    }

    IFACEMETHODIMP CreateInstance(IUnknown *outer, REFIID riid, void **object) override
    {
        if (!object) {
            return E_POINTER;
        }
        *object = nullptr;
        if (outer) {
            return CLASS_E_NOAGGREGATION;
        }
        ProcreateThumbnailProvider *provider = new (std::nothrow) ProcreateThumbnailProvider();
        if (!provider) {
            return E_OUTOFMEMORY;
        }
        const HRESULT hr = provider->QueryInterface(riid, object);
        provider->Release();
        return hr;
    }

    IFACEMETHODIMP LockServer(BOOL lock) override
    {
        if (lock) {
            InterlockedIncrement(&lockCount);
        } else {
            InterlockedDecrement(&lockCount);
        }
        return S_OK;
    }

    ClassFactory()
    {
        InterlockedIncrement(&objectCount);
    }

    virtual ~ClassFactory()
    {
        InterlockedDecrement(&objectCount);
    }

private:
    LONG m_references = 1;
};
} // namespace

extern "C" BOOL WINAPI DllMain(HINSTANCE instance, DWORD reason, LPVOID)
{
    if (reason == DLL_PROCESS_ATTACH) {
        DisableThreadLibraryCalls(instance);
    }
    return TRUE;
}

extern "C" HRESULT __stdcall DllGetClassObject(REFCLSID clsid, REFIID riid, void **object)
{
    if (!object) {
        return E_POINTER;
    }
    *object = nullptr;
    if (!IsEqualCLSID(clsid, CLSID_LibrePaintProcreateThumbnail)) {
        return CLASS_E_CLASSNOTAVAILABLE;
    }
    ClassFactory *factory = new (std::nothrow) ClassFactory();
    if (!factory) {
        return E_OUTOFMEMORY;
    }
    const HRESULT hr = factory->QueryInterface(riid, object);
    factory->Release();
    return hr;
}

extern "C" HRESULT __stdcall DllCanUnloadNow()
{
    return objectCount == 0 && lockCount == 0 ? S_OK : S_FALSE;
}
