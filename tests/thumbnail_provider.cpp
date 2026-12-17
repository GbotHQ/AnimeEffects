// Windows Explorer .anie thumbnail provider: the shipped COM DLL.
//
// This gate loads the built AnieThumbnail.dll (not a recompiled copy) and drives
// the same entry points Explorer uses: DllGetClassObject -> IClassFactory ->
// IThumbnailProvider, through both IInitializeWithFile and IInitializeWithStream.
// It pins:
//   * the embedded THMB PNG path (WIC decode, premultiplied BGRA, top-down
//     bitmap, alpha type, scale-to-fit) from a file and from an IStream;
//   * the legacy fallback on a pre-0.30 project fixture (no THMB), again through
//     a file and a stream, with identical rendered pixels;
//   * corrupt THMB data failing cleanly instead of crashing;
//   * the COM contract: wrong CLSID/interface, aggregation refusal, null/invalid
//     inputs, and DllCanUnloadNow tracking live objects.
//
// No registry writes and no shell registration: the installer owns those, and a
// test must not mutate the developer's Explorer configuration.
//
// harness: Qt Test (QApplication + offscreen platform; no window, no GL). The
// provider DLL is built by the same CMake graph (add_dependencies) and its path
// comes from AE_THUMBNAIL_DLL.
#include <QApplication>
#include <QBuffer>
#include <QByteArray>
#include <QColor>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QString>
#include <QTemporaryDir>
#include <QTest>
#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#define INITGUID
#include <windows.h>
#include <objbase.h>
#include <shlguid.h>
#include <shlobj.h>
#include <shlwapi.h>
#include <shobjidl.h>
#include <thumbcache.h>

namespace {

// {D9D580C7-BAE4-47F2-85CC-FFC3DF900F84}
const CLSID kThumbnailClsid = {
    0xD9D580C7, 0xBAE4, 0x47F2, {0x85, 0xCC, 0xFF, 0xC3, 0xDF, 0x90, 0x0F, 0x84}
};
const CLSID kUnknownClsid = {
    0x00000000, 0x0000, 0x0000, {0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x00, 0x01}
};

using GetClassObjectFn = HRESULT(STDAPICALLTYPE*)(REFCLSID, REFIID, void**);
using CanUnloadNowFn = HRESULT(STDAPICALLTYPE*)();

template <typename T>
class ComPtr {
    T* mPtr = nullptr;

public:
    ComPtr() = default;
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    ~ComPtr() { reset(); }

    void reset() {
        if (mPtr) {
            mPtr->Release();
            mPtr = nullptr;
        }
    }
    T** out() {
        reset();
        return &mPtr;
    }
    T* get() const { return mPtr; }
    T* operator->() const { return mPtr; }
};

class BitmapHandle {
    HBITMAP mBitmap = nullptr;

public:
    BitmapHandle() = default;
    BitmapHandle(const BitmapHandle&) = delete;
    BitmapHandle& operator=(const BitmapHandle&) = delete;
    ~BitmapHandle() { reset(); }

    void reset(HBITMAP aBitmap = nullptr) {
        if (mBitmap)
            DeleteObject(mBitmap);
        mBitmap = aBitmap;
    }
    HBITMAP get() const { return mBitmap; }
};

void appendLe32(QByteArray& aBytes, std::uint32_t aValue) {
    aBytes.append(char(aValue & 0xff));
    aBytes.append(char((aValue >> 8) & 0xff));
    aBytes.append(char((aValue >> 16) & 0xff));
    aBytes.append(char((aValue >> 24) & 0xff));
}

QByteArray encodePng(const QImage& aImage) {
    QByteArray bytes;
    QBuffer buffer(&bytes);
    if (buffer.open(QIODevice::WriteOnly))
        aImage.save(&buffer, "PNG");
    return bytes;
}

QByteArray makeEmbeddedProject(const QByteArray& aPng, std::uint32_t aWidth,
                               std::uint32_t aHeight, bool aCorruptPng = false) {
    // The provider reads only the header and extension blocks: ANIMFX 0.30,
    // empty GLBL, then THMB. No resource tree is needed for the THMB fast path.
    QByteArray bytes;
    bytes.append("ANIMFX", 6);
    bytes.append(char(0xff));
    bytes.append(char(0x00));
    appendLe32(bytes, 0);   // major
    appendLe32(bytes, 30);  // minor: THMB arrived in 0.30
    bytes.append(QByteArray(16, '\0'));
    bytes.append("GLBL", 4);
    appendLe32(bytes, 0);
    bytes.append("THMB", 4);
    appendLe32(bytes, std::uint32_t(12 + aPng.size()));
    appendLe32(bytes, 1);  // PNG
    appendLe32(bytes, aWidth);
    appendLe32(bytes, aHeight);
    bytes.append(aPng);
    if (aCorruptPng && bytes.size() > 20) {
        // Break the PNG signature inside the THMB payload.
        bytes[bytes.size() - aPng.size()] = 'X';
    }
    return bytes;
}

QImage patternImage() {
    QImage image(32, 16, QImage::Format_ARGB32);
    for (int y = 1; y < image.height(); ++y) {
        for (int x = 1; x < image.width(); ++x) {
            QColor c;
            if (x < 16 && y < 8)
                c = QColor(200, 100, 50, 255);  // opaque
            else if (x >= 16 && y < 8)
                c = QColor(0, 0, 255, 128);     // semi-transparent blue
            else if (x < 16)
                c = QColor(0, 200, 0, 64);      // semi-transparent green
            else
                c = QColor(255, 255, 255, 0);   // transparent white
            image.setPixelColor(x, y, c);
        }
    }
    image.setPixelColor(0, 0, QColor(0, 0, 0, 0));
    return image;
}

bool writeFile(const QString& aPath, const QByteArray& aBytes) {
    QFile file(aPath);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate))
        return false;
    return file.write(aBytes) == aBytes.size();
}

QString nativeWidePath(const QString& aPath) {
    return QDir::toNativeSeparators(aPath);
}

HRESULT createProvider(GetClassObjectFn aGetClassObject, ComPtr<IClassFactory>& aFactory,
                       ComPtr<IThumbnailProvider>& aProvider) {
    HRESULT hr = aGetClassObject(kThumbnailClsid, IID_IClassFactory,
                                 reinterpret_cast<void**>(aFactory.out()));
    if (FAILED(hr))
        return hr;
    return aFactory->CreateInstance(nullptr, IID_IThumbnailProvider,
                                     reinterpret_cast<void**>(aProvider.out()));
}

struct ThumbnailResult {
    HBITMAP bitmap = nullptr;
    WTS_ALPHATYPE alphaType = WTSAT_UNKNOWN;
    int width = 0;
    int height = 0;
    int bitCount = 0;
    QByteArray pixels;  // top-down BGRA rows, only when the DIB is readable

    ThumbnailResult() = default;
    ThumbnailResult(const ThumbnailResult&) = delete;
    ThumbnailResult& operator=(const ThumbnailResult&) = delete;
    ~ThumbnailResult() {
        if (bitmap)
            DeleteObject(bitmap);
    }
};

HRESULT getThumbnail(IThumbnailProvider* aProvider, UINT aMaxSize, ThumbnailResult& aOut) {
    HBITMAP bitmap = nullptr;
    WTS_ALPHATYPE alpha = WTSAT_UNKNOWN;
    const HRESULT hr = aProvider->GetThumbnail(aMaxSize, &bitmap, &alpha);
    aOut.bitmap = bitmap;
    aOut.alphaType = alpha;
    if (FAILED(hr)) {
        if (bitmap)
            DeleteObject(bitmap);
        aOut.bitmap = nullptr;
        return hr;
    }
    if (!bitmap)
        return E_FAIL;

    DIBSECTION section = {};
    if (GetObjectW(bitmap, sizeof(section), &section) != int(sizeof(section))) {
        DeleteObject(bitmap);
        aOut.bitmap = nullptr;
        return E_FAIL;
    }
    aOut.width = section.dsBm.bmWidth;
    aOut.height = std::abs(section.dsBm.bmHeight);
    aOut.bitCount = section.dsBm.bmBitsPixel;
    if (section.dsBm.bmBits && section.dsBm.bmWidth > 0 && section.dsBm.bmHeight != 0) {
        const int rowBytes = std::abs(section.dsBm.bmWidthBytes);
        aOut.pixels = QByteArray(reinterpret_cast<const char*>(section.dsBm.bmBits),
                                 rowBytes * aOut.height);
    }
    return S_OK;
}

bool hasInk(const ThumbnailResult& aThumb) {
    for (int i = 3; i < aThumb.pixels.size(); i += 4) {
        const auto alpha = static_cast<unsigned char>(aThumb.pixels.at(i));
        if (alpha != 0)
            return true;
    }
    for (int i = 0; i < aThumb.pixels.size(); ++i) {
        if (static_cast<unsigned char>(aThumb.pixels.at(i)) != 0)
            return true;
    }
    return false;
}

bool bgraAt(const ThumbnailResult& aThumb, int aX, int aY, unsigned char aB,
            unsigned char aG, unsigned char aR, unsigned char aA, int aTolerance = 1) {
    if (aX < 0 || aY < 0 || aX >= aThumb.width || aY >= aThumb.height)
        return false;
    const int rowBytes = aThumb.width * 4;
    const int at = aY * rowBytes + aX * 4;
    if (at + 3 >= aThumb.pixels.size())
        return false;
    const unsigned char* p = reinterpret_cast<const unsigned char*>(aThumb.pixels.constData() + at);
    return std::abs(int(p[0]) - int(aB)) <= aTolerance &&
           std::abs(int(p[1]) - int(aG)) <= aTolerance &&
           std::abs(int(p[2]) - int(aR)) <= aTolerance &&
           std::abs(int(p[3]) - int(aA)) <= aTolerance;
}

} // namespace

class TestThumbnailProvider : public QObject {
    Q_OBJECT

    QTemporaryDir mDir;
    HMODULE mModule = nullptr;
    GetClassObjectFn mGetClassObject = nullptr;
    CanUnloadNowFn mCanUnloadNow = nullptr;
    bool mComInitialized = false;

private slots:
    void initTestCase() {
        QVERIFY2(mDir.isValid(), "a temporary directory exists");
        const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
        mComInitialized = (com == S_OK || com == S_FALSE);
        QVERIFY2(mComInitialized || com == RPC_E_CHANGED_MODE,
                 qPrintable(QStringLiteral("COM initialization failed: 0x%1").arg(quint32(com), 0, 16)));

        const QString dllPath = nativeWidePath(QStringLiteral(AE_THUMBNAIL_DLL));
        const std::wstring wide = dllPath.toStdWString();
        mModule = LoadLibraryW(wide.c_str());
        QVERIFY2(mModule != nullptr,
                 qPrintable(QStringLiteral("LoadLibraryW(%1) failed: %2")
                                .arg(dllPath)
                                .arg(GetLastError())));
        mGetClassObject = reinterpret_cast<GetClassObjectFn>(
            reinterpret_cast<void*>(GetProcAddress(mModule, "DllGetClassObject")));
        mCanUnloadNow = reinterpret_cast<CanUnloadNowFn>(
            reinterpret_cast<void*>(GetProcAddress(mModule, "DllCanUnloadNow")));
        QVERIFY2(mGetClassObject != nullptr, "the DLL exports DllGetClassObject");
        QVERIFY2(mCanUnloadNow != nullptr, "the DLL exports DllCanUnloadNow");
    }

    void cleanupTestCase() {
        if (mModule) {
            FreeLibrary(mModule);
            mModule = nullptr;
        }
        if (mComInitialized)
            CoUninitialize();
    }

    void comContract() {
        QCOMPARE(mCanUnloadNow(), S_OK);

        ComPtr<IClassFactory> factory;
        QCOMPARE(mGetClassObject(kThumbnailClsid, IID_IClassFactory,
                                 reinterpret_cast<void**>(factory.out())),
                 S_OK);
        QVERIFY(factory.get() != nullptr);
        QCOMPARE(mCanUnloadNow(), S_FALSE);

        ComPtr<IThumbnailProvider> provider;
        QCOMPARE(factory->CreateInstance(nullptr, IID_IThumbnailProvider,
                                          reinterpret_cast<void**>(provider.out())),
                 S_OK);
        QVERIFY(provider.get() != nullptr);

        ComPtr<IUnknown> unknown;
        QCOMPARE(provider->QueryInterface(IID_IUnknown, reinterpret_cast<void**>(unknown.out())),
                 S_OK);
        QVERIFY(unknown.get() != nullptr);

        ComPtr<IInitializeWithFile> initFile;
        QCOMPARE(provider->QueryInterface(IID_IInitializeWithFile,
                                          reinterpret_cast<void**>(initFile.out())),
                 S_OK);
        ComPtr<IInitializeWithStream> initStream;
        QCOMPARE(provider->QueryInterface(IID_IInitializeWithStream,
                                          reinterpret_cast<void**>(initStream.out())),
                 S_OK);
        ComPtr<IInitializeWithItem> initItem;
        QCOMPARE(provider->QueryInterface(IID_IInitializeWithItem,
                                          reinterpret_cast<void**>(initItem.out())),
                 S_OK);

        ComPtr<IClassFactory> wrongFactory;
        QCOMPARE(mGetClassObject(kUnknownClsid, IID_IClassFactory,
                                 reinterpret_cast<void**>(wrongFactory.out())),
                 CLASS_E_CLASSNOTAVAILABLE);
        ComPtr<IUnknown> wrongInterface;
        QCOMPARE(mGetClassObject(kThumbnailClsid, IID_IThumbnailProvider,
                                 reinterpret_cast<void**>(wrongInterface.out())),
                 E_NOINTERFACE);

        ComPtr<IUnknown> nonAggregated;
        QCOMPARE(factory->CreateInstance(unknown.get(), IID_IThumbnailProvider,
                                         reinterpret_cast<void**>(nonAggregated.out())),
                 CLASS_E_NOAGGREGATION);

        unknown.reset();
        initFile.reset();
        initStream.reset();
        initItem.reset();
        wrongFactory.reset();
        wrongInterface.reset();
        nonAggregated.reset();
        provider.reset();
        QCOMPARE(mCanUnloadNow(), S_FALSE);  // factory still holds a reference
        factory.reset();
        QCOMPARE(mCanUnloadNow(), S_OK);
    }

    void embeddedThumbnailFileAndStream() {
        const QImage source = patternImage();
        const QByteArray png = encodePng(source);
        QVERIFY(!png.isEmpty());
        const QString path = mDir.filePath(QStringLiteral("embedded.anie"));
        QVERIFY(writeFile(path, makeEmbeddedProject(png, 32, 16)));

        ComPtr<IClassFactory> factory;
        ComPtr<IThumbnailProvider> provider;
        QCOMPARE(createProvider(mGetClassObject, factory, provider), S_OK);
        ComPtr<IInitializeWithFile> initFile;
        QCOMPARE(provider->QueryInterface(IID_IInitializeWithFile,
                                          reinterpret_cast<void**>(initFile.out())),
                 S_OK);
        const std::wstring wide = nativeWidePath(path).toStdWString();
        QCOMPARE(initFile->Initialize(wide.c_str(), STGM_READ), S_OK);

        ThumbnailResult full;
        QCOMPARE(getThumbnail(provider.get(), 32, full), S_OK);
        QVERIFY(full.bitmap != nullptr);
        QCOMPARE(full.alphaType, WTSAT_ARGB);
        QCOMPARE(full.width, 32);
        QCOMPARE(full.height, 16);
        QCOMPARE(full.bitCount, 32);
        QVERIFY(full.pixels.size() >= 32 * 16 * 4);
        // Files are stored PNG unpremultiplied; WIC returns 32bpp PBGRA. The four
        // quadrants also pin row orientation (top-down) and red/blue channel order.
        QVERIFY2(bgraAt(full, 2, 2, 50, 100, 200, 255),
                 qPrintable(QStringLiteral("opaque quadrant read (%1,%2,%3,%4)")
                                .arg(quint8(full.pixels.at((2 * 32 + 2) * 4)))
                                .arg(quint8(full.pixels.at((2 * 32 + 2) * 4 + 1)))
                                .arg(quint8(full.pixels.at((2 * 32 + 2) * 4 + 2)))
                                .arg(quint8(full.pixels.at((2 * 32 + 2) * 4 + 3)))));
        QVERIFY(bgraAt(full, 20, 2, 128, 0, 0, 128));
        QVERIFY(bgraAt(full, 2, 12, 0, 50, 0, 64));
        QVERIFY(bgraAt(full, 20, 12, 0, 0, 0, 0));
        QVERIFY(hasInk(full));

        // A second request on the same provider scales the longest edge to 16.
        ThumbnailResult scaled;
        QCOMPARE(getThumbnail(provider.get(), 16, scaled), S_OK);
        QCOMPARE(scaled.alphaType, WTSAT_ARGB);
        QCOMPARE(scaled.width, 16);
        QCOMPARE(scaled.height, 8);
        QVERIFY(hasInk(scaled));

        // The same file through IInitializeWithStream must produce the same pixels.
        ComPtr<IThumbnailProvider> streamProvider;
        ComPtr<IClassFactory> streamFactory;
        QCOMPARE(createProvider(mGetClassObject, streamFactory, streamProvider), S_OK);
        ComPtr<IInitializeWithStream> initStream;
        QCOMPARE(streamProvider->QueryInterface(IID_IInitializeWithStream,
                                                reinterpret_cast<void**>(initStream.out())),
                 S_OK);
        ComPtr<IStream> stream;
        QCOMPARE(SHCreateStreamOnFileW(wide.c_str(), STGM_READ | STGM_SHARE_DENY_NONE,
                                       stream.out()),
                 S_OK);
        QCOMPARE(initStream->Initialize(stream.get(), STGM_READ), S_OK);
        ThumbnailResult fromStream;
        QCOMPARE(getThumbnail(streamProvider.get(), 32, fromStream), S_OK);
        QCOMPARE(fromStream.alphaType, WTSAT_ARGB);
        QCOMPARE(fromStream.width, 32);
        QCOMPARE(fromStream.height, 16);
        QCOMPARE(fromStream.pixels, full.pixels);
    }

    void legacyProjectFallbackFileAndStream() {
        const QString path = QDir::current().filePath(QStringLiteral("tests/fixtures/visual_select.anie"));
        QVERIFY2(QFileInfo::exists(path),
                 qPrintable(QStringLiteral("missing legacy fixture: %1").arg(path)));
        const std::wstring wide = nativeWidePath(path).toStdWString();

        ComPtr<IClassFactory> factory;
        ComPtr<IThumbnailProvider> provider;
        QCOMPARE(createProvider(mGetClassObject, factory, provider), S_OK);
        ComPtr<IInitializeWithFile> initFile;
        QCOMPARE(provider->QueryInterface(IID_IInitializeWithFile,
                                          reinterpret_cast<void**>(initFile.out())),
                 S_OK);
        QCOMPARE(initFile->Initialize(wide.c_str(), STGM_READ), S_OK);
        ThumbnailResult fileResult;
        QCOMPARE(getThumbnail(provider.get(), 128, fileResult), S_OK);
        QVERIFY(fileResult.bitmap != nullptr);
        QCOMPARE(fileResult.alphaType, WTSAT_ARGB);
        QVERIFY(fileResult.width > 0 && fileResult.height > 0);
        QVERIFY(std::max(fileResult.width, fileResult.height) <= 128);
        QVERIFY(hasInk(fileResult));

        ComPtr<IClassFactory> streamFactory;
        ComPtr<IThumbnailProvider> streamProvider;
        QCOMPARE(createProvider(mGetClassObject, streamFactory, streamProvider), S_OK);
        ComPtr<IInitializeWithStream> initStream;
        QCOMPARE(streamProvider->QueryInterface(IID_IInitializeWithStream,
                                                reinterpret_cast<void**>(initStream.out())),
                 S_OK);
        ComPtr<IStream> stream;
        QCOMPARE(SHCreateStreamOnFileW(wide.c_str(), STGM_READ | STGM_SHARE_DENY_NONE,
                                       stream.out()),
                 S_OK);
        QCOMPARE(initStream->Initialize(stream.get(), STGM_READ), S_OK);
        ThumbnailResult streamResult;
        QCOMPARE(getThumbnail(streamProvider.get(), 128, streamResult), S_OK);
        QCOMPARE(streamResult.alphaType, WTSAT_ARGB);
        QCOMPARE(streamResult.width, fileResult.width);
        QCOMPARE(streamResult.height, fileResult.height);
        QCOMPARE(streamResult.pixels, fileResult.pixels);
    }

    void corruptThumbnailAndInvalidInputs() {
        const QImage source = patternImage();
        const QByteArray png = encodePng(source);
        QVERIFY(!png.isEmpty());
        const QString badPath = mDir.filePath(QStringLiteral("corrupt.anie"));
        QVERIFY(writeFile(badPath, makeEmbeddedProject(png, 32, 16, true)));
        const std::wstring badWide = nativeWidePath(badPath).toStdWString();

        ComPtr<IClassFactory> factory;
        ComPtr<IThumbnailProvider> provider;
        QCOMPARE(createProvider(mGetClassObject, factory, provider), S_OK);
        ComPtr<IInitializeWithFile> initFile;
        QCOMPARE(provider->QueryInterface(IID_IInitializeWithFile,
                                          reinterpret_cast<void**>(initFile.out())),
                 S_OK);
        QCOMPARE(initFile->Initialize(badWide.c_str(), STGM_READ), S_OK);
        ThumbnailResult corruptResult;
        const HRESULT corruptHr = getThumbnail(provider.get(), 64, corruptResult);
        QVERIFY2(FAILED(corruptHr),
                 qPrintable(QStringLiteral("a corrupt THMB payload must fail cleanly (0x%1)")
                                .arg(quint32(corruptHr), 0, 16)));
        QVERIFY(corruptResult.bitmap == nullptr);

        // Null/invalid COM inputs are rejected with the documented HRESULTs.
        QCOMPARE(initFile->Initialize(nullptr, STGM_READ), E_INVALIDARG);
        QCOMPARE(initFile->Initialize(L"", STGM_READ), E_INVALIDARG);
        const QString missing = mDir.filePath(QStringLiteral("missing.anie"));
        const std::wstring missingWide = nativeWidePath(missing).toStdWString();
        QCOMPARE(initFile->Initialize(missingWide.c_str(), STGM_READ), E_FAIL);
        QCOMPARE(provider->GetThumbnail(64, nullptr, nullptr), E_POINTER);
        HBITMAP bitmap = nullptr;
        WTS_ALPHATYPE alpha = WTSAT_UNKNOWN;
        QCOMPARE(provider->GetThumbnail(0, &bitmap, &alpha), E_INVALIDARG);
        QVERIFY(bitmap == nullptr);
        QCOMPARE(alpha, WTSAT_UNKNOWN);

        // A stat-less stream is the other branch of the provider's stream reader.
        ComPtr<IThumbnailProvider> streamProvider;
        ComPtr<IClassFactory> streamFactory;
        QCOMPARE(createProvider(mGetClassObject, streamFactory, streamProvider), S_OK);
        ComPtr<IInitializeWithStream> initStream;
        QCOMPARE(streamProvider->QueryInterface(IID_IInitializeWithStream,
                                                reinterpret_cast<void**>(initStream.out())),
                 S_OK);
        ComPtr<IStream> stream;
        QCOMPARE(SHCreateStreamOnFileW(badWide.c_str(), STGM_READ | STGM_SHARE_DENY_NONE,
                                       stream.out()),
                 S_OK);
        QCOMPARE(initStream->Initialize(stream.get(), STGM_READ), S_OK);
        ThumbnailResult streamResult;
        QVERIFY(FAILED(getThumbnail(streamProvider.get(), 64, streamResult)));
        QVERIFY(streamResult.bitmap == nullptr);
    }
};

QTEST_MAIN(TestThumbnailProvider)
#include "thumbnail_provider.moc"
