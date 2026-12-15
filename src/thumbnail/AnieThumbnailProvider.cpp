// Windows Explorer thumbnail provider for .anie projects.
//
// Built with AnimeEffects and registered by its installer (not shipped as a
// separate application). New project files carry a THMB block containing a
// normal PNG thumbnail; GetThumbnail reads only the small leading part of the
// file and decodes that PNG through WIC. Older projects without a usable THMB
// block fall back to anie::RenderThumbnail, the dependency-free compositor in
// anie_format.cpp, which reads the embedded artwork and object tree.
#include "anie_format.h"
#include "anie_thumbnail.h"
#include "anie_thumbnail_wic.h"

#include <algorithm>
#include <cstring>
#include <cwchar>
#include <new>
#include <string>
#include <vector>

// MinGW's headers declare shell interface IIDs with DEFINE_GUID but do not put
// them in uuid.lib; instantiating them in this single TU resolves every IID
// reference in the provider. (MSVC resolves the same symbols through its SDK.)
#define INITGUID
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <objbase.h>
#include <shlguid.h>
#include <shlobj.h>
#include <shobjidl.h>
#include <thumbcache.h>

namespace {

// {D9D580C7-BAE4-47F2-85CC-FFC3DF900F84}
const CLSID kClsid = {0xD9D580C7, 0xBAE4, 0x47F2, {0x85, 0xCC, 0xFF, 0xC3, 0xDF, 0x90, 0x0F, 0x84}};
constexpr wchar_t kPartA[] = L"{D9D580C7-BAE4-47F2-85CC-FFC3DF900F84}";
constexpr wchar_t kExtension[] = L".anie";
constexpr wchar_t kThumbnailHandler[] = L"{e357fccd-a995-4576-b01f-234630154e96}";
constexpr wchar_t kProviderName[] = L"AnimeEffects .anie Thumbnail Provider";
constexpr std::size_t kMaxStreamBytes = 512ull * 1024ull * 1024ull;


HMODULE g_module = nullptr;
LONG g_objectCount = 0;

std::wstring GuidString() { return kPartA; }

std::wstring ModulePath() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD length = GetModuleFileNameW(g_module, path.data(), static_cast<DWORD>(path.size()));
        if (length == 0)
            return std::wstring();
        if (length < path.size()) {
            path.resize(length);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

HRESULT WriteValue(HKEY aRoot, const std::wstring& aSubKey, const wchar_t* aName, const wchar_t* aValue) {
    HKEY key = nullptr;
    if (RegCreateKeyExW(
            aRoot,
            aSubKey.c_str(),
            0,
            nullptr,
            REG_OPTION_NON_VOLATILE,
            KEY_WRITE,
            nullptr,
            &key,
            nullptr
        ) != ERROR_SUCCESS)
        return E_FAIL;

    const DWORD byteCount = static_cast<DWORD>((std::wcslen(aValue) + 1) * sizeof(wchar_t));
    const LONG result = RegSetValueExW(
        key,
        aName,
        0,
        REG_SZ,
        reinterpret_cast<const BYTE*>(aValue),
        byteCount
    );
    RegCloseKey(key);
    return result == ERROR_SUCCESS ? S_OK : E_FAIL;
}

HRESULT RegisterUnder(HKEY aRoot, const std::wstring& aClassesPrefix) {
    if (!g_module)
        return E_FAIL;

    const std::wstring module = ModulePath();
    if (module.empty())
        return E_FAIL;

    const std::wstring clsid = GuidString();
    const std::wstring clsidKey = aClassesPrefix + L"CLSID\\" + clsid;

    HRESULT hr = WriteValue(aRoot, clsidKey, nullptr, kProviderName);
    if (FAILED(hr))
        return hr;
    hr = WriteValue(aRoot, clsidKey + L"\\InprocServer32", nullptr, module.c_str());
    if (FAILED(hr))
        return hr;
    hr = WriteValue(aRoot, clsidKey + L"\\InprocServer32", L"ThreadingModel", L"Apartment");
    if (FAILED(hr))
        return hr;

    const std::wstring handlerKey =
        aClassesPrefix + std::wstring(kExtension) + L"\\ShellEx\\" + kThumbnailHandler;
    return WriteValue(aRoot, handlerKey, nullptr, clsid.c_str());
}

void DeleteKeyTree(HKEY aRoot, const std::wstring& aSubKey) {
    RegDeleteTreeW(aRoot, aSubKey.c_str());
    RegDeleteKeyW(aRoot, aSubKey.c_str());
}

HRESULT UnregisterUnder(HKEY aRoot, const std::wstring& aClassesPrefix) {
    const std::wstring clsid = GuidString();
    const std::wstring clsidKey = aClassesPrefix + L"CLSID\\" + clsid;
    const std::wstring handlerKey =
        aClassesPrefix + std::wstring(kExtension) + L"\\ShellEx\\" + kThumbnailHandler;

    DeleteKeyTree(aRoot, clsidKey);
    DeleteKeyTree(aRoot, handlerKey);
    return S_OK;
}

class FileHandle {
    HANDLE mHandle = INVALID_HANDLE_VALUE;

public:
    FileHandle() = default;
    FileHandle(const FileHandle&) = delete;
    FileHandle& operator=(const FileHandle&) = delete;
    ~FileHandle() {
        if (mHandle != INVALID_HANDLE_VALUE)
            CloseHandle(mHandle);
    }

    bool open(const std::wstring& aPath) {
        mHandle = CreateFileW(
            aPath.c_str(),
            GENERIC_READ,
            FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
            nullptr,
            OPEN_EXISTING,
            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN,
            nullptr
        );
        return mHandle != INVALID_HANDLE_VALUE;
    }

    bool size(std::uint64_t& aOut) const {
        LARGE_INTEGER value = {};
        if (!GetFileSizeEx(mHandle, &value) || value.QuadPart <= 0)
            return false;
        aOut = static_cast<std::uint64_t>(value.QuadPart);
        return true;
    }

    bool readAt(std::uint64_t aOffset, std::uint8_t* aDst, std::size_t aCount) const {
        LARGE_INTEGER position = {};
        position.QuadPart = static_cast<LONGLONG>(aOffset);
        if (!SetFilePointerEx(mHandle, position, nullptr, FILE_BEGIN))
            return false;
        std::size_t done = 0;
        while (done < aCount) {
            const DWORD chunk = static_cast<DWORD>(
                std::min<std::size_t>(aCount - done, 1u << 20)
            );
            DWORD got = 0;
            if (!ReadFile(mHandle, aDst + done, chunk, &got, nullptr) || got == 0)
                return false;
            done += got;
        }
        return true;
    }
};

bool StreamSeek(IStream* aStream, std::uint64_t aOffset) {
    LARGE_INTEGER position = {};
    position.QuadPart = static_cast<LONGLONG>(aOffset);
    return SUCCEEDED(aStream->Seek(position, STREAM_SEEK_SET, nullptr));
}

bool StreamReadExact(IStream* aStream, std::uint8_t* aDst, std::size_t aCount) {
    std::size_t done = 0;
    while (done < aCount) {
        const ULONG chunk = static_cast<ULONG>(
            std::min<std::size_t>(aCount - done, 1u << 20)
        );
        ULONG got = 0;
        const HRESULT hr = aStream->Read(aDst + done, chunk, &got);
        if (FAILED(hr) || got == 0)
            return false;
        done += got;
    }
    return true;
}

bool StreamReadAt(
    IStream* aStream, std::uint64_t aOffset, std::uint8_t* aDst, std::size_t aCount
) {
    return StreamSeek(aStream, aOffset) && StreamReadExact(aStream, aDst, aCount);
}

bool ReadWholeStream(
    IStream* aStream, bool aHaveSize, std::uint64_t aSize, std::vector<std::uint8_t>& aOut
) {
    aOut.clear();
    if (aHaveSize) {
        if (aSize == 0 || aSize > kMaxStreamBytes)
            return false;
        if (!StreamSeek(aStream, 0))
            return false;
        aOut.resize(static_cast<std::size_t>(aSize));
        if (!StreamReadExact(aStream, aOut.data(), aOut.size())) {
            aOut.clear();
            return false;
        }
        return true;
    }

    // A stat-less stream is usually not seekable; seek only as a best-effort
    // rewind, then read to EOF with the same file-size cap as ReadFileBytes.
    (void)StreamSeek(aStream, 0);
    std::vector<std::uint8_t> chunk(64 * 1024);
    for (;;) {
        ULONG got = 0;
        const HRESULT hr = aStream->Read(chunk.data(), static_cast<ULONG>(chunk.size()), &got);
        if (FAILED(hr)) {
            aOut.clear();
            return false;
        }
        if (got == 0)
            break;
        if (got > kMaxStreamBytes - aOut.size()) {
            aOut.clear();
            return false;
        }
        aOut.insert(aOut.end(), chunk.begin(), chunk.begin() + got);
    }
    return !aOut.empty();
}

class Provider final : public IThumbnailProvider,
                       public IInitializeWithStream,
                       public IInitializeWithFile,
                       public IInitializeWithItem {
public:
    Provider() { InterlockedIncrement(&g_objectCount); }

    Provider(const Provider&) = delete;
    Provider& operator=(const Provider&) = delete;

    // IUnknown
    IFACEMETHODIMP QueryInterface(REFIID aRiid, void** aPpv) override {
        if (!aPpv)
            return E_POINTER;
        *aPpv = nullptr;

        if (IsEqualIID(aRiid, IID_IUnknown) || IsEqualIID(aRiid, IID_IThumbnailProvider))
            *aPpv = static_cast<IThumbnailProvider*>(this);
        else if (IsEqualIID(aRiid, IID_IInitializeWithStream))
            *aPpv = static_cast<IInitializeWithStream*>(this);
        else if (IsEqualIID(aRiid, IID_IInitializeWithFile))
            *aPpv = static_cast<IInitializeWithFile*>(this);
        else if (IsEqualIID(aRiid, IID_IInitializeWithItem))
            *aPpv = static_cast<IInitializeWithItem*>(this);
        else
            return E_NOINTERFACE;

        AddRef();
        return S_OK;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }

    IFACEMETHODIMP_(ULONG) Release() override {
        const ULONG remaining = static_cast<ULONG>(InterlockedDecrement(&m_ref));
        if (remaining == 0)
            delete this;
        return remaining;
    }

    // IInitializeWithStream: keep the stream, defer reading to GetThumbnail.
    IFACEMETHODIMP Initialize(IStream* aStream, DWORD /*aMode*/) override {
        if (!aStream)
            return E_INVALIDARG;
        m_path.clear();
        ReleaseStream();
        m_stream = aStream;
        m_stream->AddRef();
        return S_OK;
    }

    // IInitializeWithFile
    IFACEMETHODIMP Initialize(LPCWSTR aFilePath, DWORD /*aMode*/) override {
        if (!aFilePath || !*aFilePath)
            return E_INVALIDARG;
        const DWORD attributes = GetFileAttributesW(aFilePath);
        if (attributes == INVALID_FILE_ATTRIBUTES || (attributes & FILE_ATTRIBUTE_DIRECTORY))
            return E_FAIL;
        try {
            m_path.assign(aFilePath);
        } catch (...) {
            return E_OUTOFMEMORY;
        }
        ReleaseStream();
        return S_OK;
    }

    // IInitializeWithItem
    IFACEMETHODIMP Initialize(IShellItem* aItem, DWORD /*aMode*/) override {
        if (!aItem)
            return E_INVALIDARG;

        PWSTR filesystemPath = nullptr;
        if (SUCCEEDED(aItem->GetDisplayName(SIGDN_FILESYSPATH, &filesystemPath)) && filesystemPath) {
            const HRESULT hr = Initialize(filesystemPath, STGM_READ);
            CoTaskMemFree(filesystemPath);
            if (SUCCEEDED(hr))
                return hr;
        }

        IStream* stream = nullptr;
        if (SUCCEEDED(aItem->BindToHandler(
                nullptr,
                BHID_Stream,
                IID_IStream,
                reinterpret_cast<void**>(&stream)
            )) &&
            stream) {
            const HRESULT hr = Initialize(stream, STGM_READ);
            stream->Release();
            return hr;
        }
        return E_FAIL;
    }

    // IThumbnailProvider
    IFACEMETHODIMP GetThumbnail(UINT aCx, HBITMAP* aBitmap, WTS_ALPHATYPE* aAlphaType) override {
        if (!aBitmap || !aAlphaType)
            return E_POINTER;
        *aBitmap = nullptr;
        *aAlphaType = WTSAT_UNKNOWN;
        if (aCx == 0)
            return E_INVALIDARG;

        try {
            std::vector<std::uint8_t> pixels;
            int width = 0;
            int height = 0;
            const int maxSize = static_cast<int>(std::min<UINT>(aCx, 4096u));
            if (!ProduceThumbnail(maxSize, pixels, width, height))
                return E_FAIL;

            HBITMAP bitmap = CreateBitmapFromBgra(pixels, width, height);
            if (!bitmap)
                return E_OUTOFMEMORY;

            *aBitmap = bitmap;
            *aAlphaType = WTSAT_ARGB;
            return S_OK;
        } catch (...) {
            return E_OUTOFMEMORY;
        }
    }

private:
    ~Provider() {
        ReleaseStream();
        InterlockedDecrement(&g_objectCount);
    }

    void ReleaseStream() {
        if (m_stream) {
            m_stream->Release();
            m_stream = nullptr;
        }
    }

    bool ProduceThumbnail(
        int aMaxSize,
        std::vector<std::uint8_t>& aPixels,
        int& aWidth,
        int& aHeight
    ) {
        if (!m_path.empty())
            return ProduceFromFile(aMaxSize, aPixels, aWidth, aHeight);
        if (m_stream)
            return ProduceFromStream(aMaxSize, aPixels, aWidth, aHeight);
        return false;
    }

    bool ProduceFromFile(
        int aMaxSize,
        std::vector<std::uint8_t>& aPixels,
        int& aWidth,
        int& aHeight
    ) {
        FileHandle file;
        std::uint64_t fileSize = 0;
        if (!file.open(m_path) || !file.size(fileSize))
            return false;

        anie::EmbeddedThumbnail embedded;
        const anie::ThumbnailReadAt readAt =
            [&file](std::uint64_t aOffset, std::uint8_t* aDst, std::size_t aCount) {
                return file.readAt(aOffset, aDst, aCount);
            };
        const bool parsed = anie::ReadEmbeddedThumbnail(readAt, fileSize, embedded);
        if (parsed &&
            anie::DecodeThumbnailPngToBgra(embedded, aMaxSize, aPixels, aWidth, aHeight)) {
            return true;
        }

        std::vector<std::uint8_t> data;
        if (!anie::ReadFileBytes(m_path.c_str(), data))
            return false;
        if (!parsed && anie::ExtractEmbeddedThumbnail(data.data(), data.size(), embedded) &&
            anie::DecodeThumbnailPngToBgra(embedded, aMaxSize, aPixels, aWidth, aHeight)) {
            return true;
        }
        return anie::RenderThumbnail(data.data(), data.size(), aMaxSize, aPixels, aWidth, aHeight);
    }

    bool ProduceFromStream(
        int aMaxSize,
        std::vector<std::uint8_t>& aPixels,
        int& aWidth,
        int& aHeight
    ) {
        STATSTG stat = {};
        bool haveSize = false;
        std::uint64_t fileSize = 0;
        if (SUCCEEDED(m_stream->Stat(&stat, STATFLAG_NONAME)) && stat.cbSize.QuadPart > 0) {
            haveSize = true;
            fileSize = static_cast<std::uint64_t>(stat.cbSize.QuadPart);
        }

        anie::EmbeddedThumbnail embedded;
        bool parsed = false;
        if (haveSize) {
            const anie::ThumbnailReadAt readAt =
                [this](std::uint64_t aOffset, std::uint8_t* aDst, std::size_t aCount) {
                    return StreamReadAt(m_stream, aOffset, aDst, aCount);
                };
            parsed = anie::ReadEmbeddedThumbnail(readAt, fileSize, embedded);
            if (parsed &&
                anie::DecodeThumbnailPngToBgra(embedded, aMaxSize, aPixels, aWidth, aHeight)) {
                return true;
            }
        }

        std::vector<std::uint8_t> data;
        if (!ReadWholeStream(m_stream, haveSize, fileSize, data))
            return false;
        if (!parsed && anie::ExtractEmbeddedThumbnail(data.data(), data.size(), embedded) &&
            anie::DecodeThumbnailPngToBgra(embedded, aMaxSize, aPixels, aWidth, aHeight)) {
            return true;
        }
        return anie::RenderThumbnail(data.data(), data.size(), aMaxSize, aPixels, aWidth, aHeight);
    }

    static HBITMAP CreateBitmapFromBgra(const std::vector<std::uint8_t>& aPixels, int aWidth, int aHeight) {
        if (aWidth <= 0 || aHeight <= 0 ||
            aPixels.size() != static_cast<std::size_t>(aWidth) * static_cast<std::size_t>(aHeight) * 4u)
            return nullptr;

        BITMAPV5HEADER header = {};
        header.bV5Size = sizeof(header);
        header.bV5Width = aWidth;
        header.bV5Height = -aHeight;
        header.bV5Planes = 1;
        header.bV5BitCount = 32;
        header.bV5Compression = BI_BITFIELDS;
        header.bV5RedMask = 0x00FF0000;
        header.bV5GreenMask = 0x0000FF00;
        header.bV5BlueMask = 0x000000FF;
        header.bV5AlphaMask = 0xFF000000;

        void* bits = nullptr;
        HBITMAP bitmap = CreateDIBSection(
            nullptr,
            reinterpret_cast<BITMAPINFO*>(&header),
            DIB_RGB_COLORS,
            &bits,
            nullptr,
            0
        );
        if (!bitmap)
            return nullptr;
        if (!bits) {
            DeleteObject(bitmap);
            return nullptr;
        }
        std::memcpy(bits, aPixels.data(), aPixels.size());
        return bitmap;
    }

    LONG m_ref = 1;
    std::wstring m_path;
    IStream* m_stream = nullptr;
};

class Factory final : public IClassFactory {
public:
    Factory() { InterlockedIncrement(&g_objectCount); }
    Factory(const Factory&) = delete;
    Factory& operator=(const Factory&) = delete;

    IFACEMETHODIMP QueryInterface(REFIID aRiid, void** aPpv) override {
        if (!aPpv)
            return E_POINTER;
        *aPpv = nullptr;
        if (!IsEqualIID(aRiid, IID_IUnknown) && !IsEqualIID(aRiid, IID_IClassFactory))
            return E_NOINTERFACE;
        *aPpv = static_cast<IClassFactory*>(this);
        AddRef();
        return S_OK;
    }

    IFACEMETHODIMP_(ULONG) AddRef() override { return static_cast<ULONG>(InterlockedIncrement(&m_ref)); }

    IFACEMETHODIMP_(ULONG) Release() override {
        const ULONG remaining = static_cast<ULONG>(InterlockedDecrement(&m_ref));
        if (remaining == 0)
            delete this;
        return remaining;
    }

    IFACEMETHODIMP CreateInstance(IUnknown* aOuter, REFIID aRiid, void** aPpv) override {
        if (!aPpv)
            return E_POINTER;
        *aPpv = nullptr;
        if (aOuter)
            return CLASS_E_NOAGGREGATION;

        Provider* provider = new (std::nothrow) Provider();
        if (!provider)
            return E_OUTOFMEMORY;
        const HRESULT hr = provider->QueryInterface(aRiid, aPpv);
        provider->Release();
        return hr;
    }

    IFACEMETHODIMP LockServer(BOOL aLock) override {
        if (aLock)
            InterlockedIncrement(&g_objectCount);
        else
            InterlockedDecrement(&g_objectCount);
        return S_OK;
    }

private:
    ~Factory() { InterlockedDecrement(&g_objectCount); }
    LONG m_ref = 1;
};

} // namespace

BOOL APIENTRY DllMain(HMODULE aModule, DWORD aReason, LPVOID /*aReserved*/) {
    if (aReason == DLL_PROCESS_ATTACH) {
        g_module = aModule;
        DisableThreadLibraryCalls(aModule);
    }
    return TRUE;
}

STDAPI DllCanUnloadNow() {
    return InterlockedCompareExchange(&g_objectCount, 0, 0) == 0 ? S_OK : S_FALSE;
}

STDAPI DllGetClassObject(REFCLSID aClsid, REFIID aRiid, void** aPpv) {
    if (!aPpv)
        return E_POINTER;
    *aPpv = nullptr;
    if (!IsEqualCLSID(aClsid, kClsid))
        return CLASS_E_CLASSNOTAVAILABLE;
    if (!IsEqualIID(aRiid, IID_IUnknown) && !IsEqualIID(aRiid, IID_IClassFactory))
        return E_NOINTERFACE;

    Factory* factory = new (std::nothrow) Factory();
    if (!factory)
        return E_OUTOFMEMORY;
    *aPpv = factory;
    return S_OK;
}

STDAPI DllRegisterServer() { return RegisterUnder(HKEY_CLASSES_ROOT, L""); }

STDAPI DllUnregisterServer() { return UnregisterUnder(HKEY_CLASSES_ROOT, L""); }

STDAPI DllInstall(BOOL aInstall, PCWSTR aCommandLine) {
    const bool perUser = aCommandLine && (_wcsicmp(aCommandLine, L"user") == 0);
    if (perUser) {
        return aInstall ? RegisterUnder(HKEY_CURRENT_USER, L"Software\\Classes\\")
                        : UnregisterUnder(HKEY_CURRENT_USER, L"Software\\Classes\\");
    }
    return aInstall ? DllRegisterServer() : DllUnregisterServer();
}
