// GIF colour quality, headless: a smooth RGB gradient through the real encoder,
// harness: Qt Test (QApplication; no window: the GIF encoder writes the file).
// decoded back, measured against the source. This is the gate the "colours are
// wrong" report was missing.
//
// It fixes three things that are easy to regress:
//   1. the palette is built from ALL frames (a red-then-blue animation keeps its
//      blue; see export_sink too);
//   2. the palette is a median-cut over the occupied colour volume, not the 256
//      most frequent exact colours (which are near-duplicates on a gradient);
//   3. dithering is real: error diffusion must beat nearest-colour on the mean
//      absolute error, and it must be reproducible byte for byte.
//
// Run: QT_QPA_PLATFORM=offscreen ./build/tests/Debug/gif_quality
#include <QApplication>
#include <QTest>
#include <QFile>
#include <QFileInfo>
#include <QImage>
#include <QMovie>
#include <QTextStream>

#include <cmath>
#include <cstdlib>

#include "media/GifEncoder.h"
#include "temp_util.h"

// Every check is a Qt Test assertion; qVerify is non-fatal, so a case reports
// every failed contract it finds, and the JUnit entry names the slot.
#define check(ok, what) \
    QTest::qVerify((ok), #ok, (what).toUtf8().constData(), __FILE__, __LINE__)

static QImage gradient(int aWidth, int aHeight) {
    QImage image(aWidth, aHeight, QImage::Format_RGBA8888);
    for (int y = 0; y < aHeight; ++y) {
        uchar* line = image.scanLine(y);
        for (int x = 0; x < aWidth; ++x) {
            line[4 * x + 0] = uchar(x * 255 / (aWidth - 1));
            line[4 * x + 1] = uchar(y * 255 / (aHeight - 1));
            line[4 * x + 2] = 128;
            line[4 * x + 3] = 255;
        }
    }
    return image;
}

static double meanError(const QImage& aSource, const QImage& aDecoded) {
    if (aSource.size() != aDecoded.size() || aSource.isNull() || aDecoded.isNull()) return 1e9;
    const QImage src = aSource.convertToFormat(QImage::Format_RGBA8888);
    const QImage dst = aDecoded.convertToFormat(QImage::Format_RGBA8888);
    quint64 sum = 0;
    quint64 count = 0;
    for (int y = 0; y < src.height(); ++y) {
        const uchar* a = src.constScanLine(y);
        const uchar* b = dst.constScanLine(y);
        for (int x = 0; x < src.width(); ++x) {
            for (int c = 0; c < 3; ++c) {
                sum += quint64(std::abs(int(a[4 * x + c]) - int(b[4 * x + c])));
                ++count;
            }
        }
    }
    return count ? double(sum) / double(count) : 1e9;
}

// Dithering deliberately trades per-pixel error for a closer LOCAL average: a
// band is a large low-frequency error, and a dithered mix of two palette colours
// has a small one. Measure 8x8 block means, which is what the eye integrates at a
// viewing distance.
static double blockMeanError(const QImage& aSource, const QImage& aDecoded, int aBlock) {
    if (aSource.size() != aDecoded.size() || aSource.isNull() || aDecoded.isNull()) return 1e9;
    const QImage src = aSource.convertToFormat(QImage::Format_RGBA8888);
    const QImage dst = aDecoded.convertToFormat(QImage::Format_RGBA8888);
    double sum = 0.0;
    qint64 count = 0;
    for (int by = 0; by < src.height(); by += aBlock) {
        for (int bx = 0; bx < src.width(); bx += aBlock) {
            quint64 sr = 0, sg = 0, sb = 0, dr = 0, dg = 0, db = 0, n = 0;
            for (int y = by; y < std::min(by + aBlock, src.height()); ++y) {
                const uchar* a = src.constScanLine(y);
                const uchar* b = dst.constScanLine(y);
                for (int x = bx; x < std::min(bx + aBlock, src.width()); ++x) {
                    sr += a[4 * x + 0]; sg += a[4 * x + 1]; sb += a[4 * x + 2];
                    dr += b[4 * x + 0]; dg += b[4 * x + 1]; db += b[4 * x + 2];
                    ++n;
                }
            }
            if (!n) continue;
            sum += std::abs(double(sr) / n - double(dr) / n)
                   + std::abs(double(sg) / n - double(dg) / n)
                   + std::abs(double(sb) / n - double(db) / n);
            count += 3;
        }
    }
    return count ? sum / double(count) : 1e9;
}

static bool encodeOne(const QImage& aImage, const QString& aPath,
                      media::GifEncoder::DitherMode aMode, QString* aError) {
    media::GifEncoder::Config config;
    config.outputPath = aPath;
    config.fps = 10;
    config.transparent = false;
    config.loop = 0;
    config.maxColours = 64;
    config.dither = aMode;
    media::GifEncoder encoder;
    return encoder.encode({aImage}, config, aError);
}

static QImage decodeFirst(const QString& aPath) {
    QMovie movie(aPath);
    if (!movie.isValid()) return QImage();
    movie.start();
    if (!movie.jumpToFrame(0)) return QImage();
    return movie.currentImage();
}

static QByteArray readAll(const QString& aPath) {
    QFile file(aPath);
    if (!file.open(QIODevice::ReadOnly)) return QByteArray();
    return file.readAll();
}

// How many image descriptors carry a Local Colour Table. This is the file-level
// proof that the Local option is real, not a label that still writes one table.
static int localTableCount(const QString& aPath) {
    const QByteArray d = readAll(aPath);
    if (d.size() < 13 || !d.startsWith("GIF8")) return -1;
    const uchar lsd = uchar(d.at(10));
    int pos = 13;
    if (lsd & 0x80) pos += 3 * (1 << ((lsd & 7) + 1));
    int count = 0;
    while (pos < d.size()) {
        const uchar b = uchar(d.at(pos));
        if (b == 0x21) {
            pos += 2;
            while (pos < d.size()) {
                const int len = uchar(d.at(pos++));
                if (len == 0) break;
                pos += len;
            }
        } else if (b == 0x2C) {
            if (pos + 10 > d.size()) return -1;
            const uchar packed = uchar(d.at(pos + 9));
            if (packed & 0x80) ++count;
            pos += 10;
            if (packed & 0x80) pos += 3 * (1 << ((packed & 7) + 1));
            pos += 1; // LZW minimum code size
            while (pos < d.size()) {
                const int len = uchar(d.at(pos++));
                if (len == 0) break;
                pos += len;
            }
        } else if (b == 0x3B) {
            break;
        } else {
            return -1;
        }
    }
    return count;
}

// Bytes of each image descriptor's Local Colour Table that are NOT the file's
// global table, so a frame that really carries its own palette is counted even
// when a table is present. Live-encoder fact this exists for: FFmpeg's GIF
// encoder always writes the FIRST frame's palette as a local table as well as
// the global one (libavcodec/gif.c keeps `palette` non-NULL for the first frame
// and writes an LCT whenever `palette || !use_global_palette`), and only the
// later frames compare against the palette it remembered. The mode's promise is
// therefore "no frame gets a palette of its own", which is what this counts.
static int localTablesDifferentFromGlobal(const QString& aPath) {
    const QByteArray d = readAll(aPath);
    if (d.size() < 13 || !d.startsWith("GIF8")) return -1;
    const uchar lsd = uchar(d.at(10));
    int pos = 13;
    QByteArray global;
    if (lsd & 0x80) {
        const int entries = 1 << ((lsd & 7) + 1);
        if (pos + 3 * entries > d.size()) return -1;
        global = d.mid(pos, 3 * entries);
        pos += 3 * entries;
    }
    int different = 0;
    while (pos < d.size()) {
        const uchar b = uchar(d.at(pos));
        if (b == 0x21) {
            pos += 2;
            while (pos < d.size()) {
                const int len = uchar(d.at(pos++));
                if (len == 0) break;
                pos += len;
            }
        } else if (b == 0x2C) {
            if (pos + 10 > d.size()) return -1;
            const uchar packed = uchar(d.at(pos + 9));
            pos += 10;
            if (packed & 0x80) {
                const int bytes = 3 * (1 << ((packed & 7) + 1));
                const QByteArray table = d.mid(pos, bytes);
                if (table != global) ++different;
                pos += bytes;
            }
            pos += 1; // LZW minimum code size
            while (pos < d.size()) {
                const int len = uchar(d.at(pos++));
                if (len == 0) break;
                pos += len;
            }
        } else if (b == 0x3B) {
            break;
        } else {
            return -1;
        }
    }
    return different;
}

static QList<QImage> twoScenes(int aPerScene, int aWidth, int aHeight) {
    QList<QImage> frames;
    for (int i = 0; i < aPerScene; ++i) {
        QImage red(aWidth, aHeight, QImage::Format_RGBA8888);
        for (int y = 0; y < aHeight; ++y) {
            uchar* line = red.scanLine(y);
            for (int x = 0; x < aWidth; ++x) {
                line[4 * x + 0] = uchar(128 + x * 127 / (aWidth - 1));
                line[4 * x + 1] = uchar(8 + i * 4 + y * 3 / aHeight);
                line[4 * x + 2] = uchar(y * 24 / aHeight);
                line[4 * x + 3] = 255;
            }
        }
        frames << red;
    }
    for (int i = 0; i < aPerScene; ++i) {
        QImage blue(aWidth, aHeight, QImage::Format_RGBA8888);
        for (int y = 0; y < aHeight; ++y) {
            uchar* line = blue.scanLine(y);
            for (int x = 0; x < aWidth; ++x) {
                line[4 * x + 0] = uchar(y * 24 / aHeight);
                line[4 * x + 1] = uchar(8 + i * 4 + y * 3 / aHeight);
                line[4 * x + 2] = uchar(128 + x * 127 / (aWidth - 1));
                line[4 * x + 3] = 255;
            }
        }
        frames << blue;
    }
    return frames;
}

static bool encodeFrames(const QList<QImage>& aFrames, const QString& aPath,
                         media::GifEncoder::PaletteMode aMode, QString* aError,
                         bool aLocalRects = true, int aMaxColours = 64) {
    media::GifEncoder::Config config;
    config.outputPath = aPath;
    config.fps = 10;
    config.transparent = false;
    config.loop = 0;
    config.maxColours = aMaxColours;
    config.dither = media::GifEncoder::DitherMode::None;
    config.paletteMode = aMode;
    config.localChangedRects = aLocalRects;
    media::GifEncoder encoder;
    return encoder.encode(aFrames, config, aError);
}

// A 16x16 sprite crossing a still gradient: most pixels never change, which is
// the case changed-rectangle tables exist for.
static QList<QImage> movingSprite(int aCount, int aWidth, int aHeight) {
    QList<QImage> frames;
    for (int i = 0; i < aCount; ++i) {
        QImage img(aWidth, aHeight, QImage::Format_RGBA8888);
        for (int y = 0; y < aHeight; ++y) {
            uchar* line = img.scanLine(y);
            for (int x = 0; x < aWidth; ++x) {
                line[4 * x + 0] = uchar(32 + x * 96 / aWidth);
                line[4 * x + 1] = uchar(24 + y * 96 / aHeight);
                line[4 * x + 2] = 64;
                line[4 * x + 3] = 255;
            }
        }
        const int sx = 8 + i * 4;
        for (int y = 24; y < 40; ++y) {
            uchar* line = img.scanLine(y);
            for (int x = sx; x < sx + 16; ++x) {
                line[4 * x + 0] = 235;
                line[4 * x + 1] = uchar(40 + (x - sx) * 4);
                line[4 * x + 2] = 30;
            }
        }
        frames << img;
    }
    return frames;
}

static bool decodeFrames(const QString& aPath, int aCount, QList<QImage>* aOut) {
    QMovie movie(aPath);
    if (!movie.isValid()) return false;
    movie.start();
    for (int i = 0; i < aCount; ++i) {
        if (!movie.jumpToFrame(i)) return false;
        const QImage image = movie.currentImage();
        if (image.isNull()) return false;
        aOut->append(image);
    }
    return true;
}

// Qt Test with a custom main (QApplication; no window is shown and the GIF
// encoder is the only renderer). One ctest entry runs all cases in one process:
// each case is an encode, and a per-case process would pay the app start.
class TestGifQuality: public QObject {
    Q_OBJECT

private slots:
    void dithering() {
    const QImage source = gradient(96, 64);
    const QString nonePath = aeTestTempPath(QStringLiteral("gif_quality_none.gif"));
    const QString diffusionPath = aeTestTempPath(QStringLiteral("gif_quality_diffusion.gif"));
    const QString diffusionAgain = aeTestTempPath(QStringLiteral("gif_quality_diffusion_again.gif"));
    const QString orderedPath = aeTestTempPath(QStringLiteral("gif_quality_ordered.gif"));

    QString error;
    const bool noneOk =
        encodeOne(source, nonePath, media::GifEncoder::DitherMode::None, &error);
    check(noneOk, QStringLiteral("the nearest-colour control encodes (%1)").arg(error));
    const bool diffusionOk =
        encodeOne(source, diffusionPath, media::GifEncoder::DitherMode::Diffusion, &error);
    check(diffusionOk, QStringLiteral("the diffusion encode succeeds (%1)").arg(error));
    const bool orderedOk =
        encodeOne(source, orderedPath, media::GifEncoder::DitherMode::Ordered, &error);
    check(orderedOk, QStringLiteral("the ordered encode succeeds (%1)").arg(error));

    const QImage none = decodeFirst(nonePath);
    const QImage diffusion = decodeFirst(diffusionPath);
    const QImage ordered = decodeFirst(orderedPath);
    check(!none.isNull(), QStringLiteral("the nearest-colour GIF decodes"));
    check(!diffusion.isNull(), QStringLiteral("the diffusion GIF decodes"));
    check(!ordered.isNull(), QStringLiteral("the ordered GIF decodes"));

    if (!none.isNull() && !diffusion.isNull()) {
        const double nonePixel = meanError(source, none);
        const double diffusionPixel = meanError(source, diffusion);
        const double noneBlock = blockMeanError(source, none, 8);
        const double diffusionBlock = blockMeanError(source, diffusion, 8);
        const double orderedBlock = blockMeanError(source, ordered, 8);
        QTextStream(stdout) << "    per-pixel |error|: none " << nonePixel << ", diffusion "
                            << diffusionPixel << ", ordered " << meanError(source, ordered)
                            << "\n";
        QTextStream(stdout) << "    8x8 block |error|: none " << noneBlock << ", diffusion "
                            << diffusionBlock << ", ordered " << orderedBlock << "\n";
        check(diffusionBlock < noneBlock - 1.0,
              QStringLiteral("diffusion lowers the BANDING error against nearest (%1 vs %2)")
                  .arg(diffusionBlock, 0, 'f', 2)
                  .arg(noneBlock, 0, 'f', 2));
        check(diffusionBlock < 6.0,
              QStringLiteral("a 64-colour gradient's local error stays under 6/255 (%1)")
                  .arg(diffusionBlock, 0, 'f', 2));
        check(orderedBlock < noneBlock,
              QStringLiteral("ordered dithering also beats nearest colour (%1 vs %2)")
                  .arg(orderedBlock, 0, 'f', 2)
                  .arg(noneBlock, 0, 'f', 2));
    }
    }

    void paletteMode() {
    // Two scenes with different colour clusters: a single 64-entry table has to
    // split its budget between them, while a local table per frame gets the whole
    // budget for each. The file-level check proves the local table is written.
    {
        const QList<QImage> scenes = twoScenes(6, 96, 64);
        const QString globalPath = aeTestTempPath(QStringLiteral("gif_palette_global.gif"));
        const QString localPath = aeTestTempPath(QStringLiteral("gif_palette_local.gif"));
        QString paletteError;
        check(encodeFrames(scenes, globalPath, media::GifEncoder::PaletteMode::Global,
                           &paletteError),
              QStringLiteral("the global-palette animation encodes (%1)").arg(paletteError));
        check(encodeFrames(scenes, localPath, media::GifEncoder::PaletteMode::Local,
                           &paletteError),
              QStringLiteral("the local-palette animation encodes (%1)").arg(paletteError));

        QList<QImage> globalFrames;
        QList<QImage> localFrames;
        check(decodeFrames(globalPath, scenes.size(), &globalFrames),
              QStringLiteral("the global-palette animation decodes every frame"));
        check(decodeFrames(localPath, scenes.size(), &localFrames),
              QStringLiteral("the local-palette animation decodes every frame"));
        if (globalFrames.size() == scenes.size() && localFrames.size() == scenes.size()) {
            double globalError = 0.0;
            double localError = 0.0;
            for (int i = 0; i < scenes.size(); ++i) {
                globalError += meanError(scenes.at(i), globalFrames.at(i));
                localError += meanError(scenes.at(i), localFrames.at(i));
            }
            globalError /= scenes.size();
            localError /= scenes.size();
            QTextStream(stdout) << "    two-scene per-frame |error|: global " << globalError
                                << ", local " << localError << "\n";
            check(localError < globalError - 1.0,
                  QStringLiteral("local tables lower the per-frame colour error (%1 vs %2)")
                      .arg(localError, 0, 'f', 2)
                      .arg(globalError, 0, 'f', 2));
        }
        const int globalTables = localTableCount(globalPath);
        const int localTables = localTableCount(localPath);
        const int globalOwn = localTablesDifferentFromGlobal(globalPath);
        const int localOwn = localTablesDifferentFromGlobal(localPath);
        // FFmpeg's GIF encoder emits the first frame's palette as an LCT even in
        // Global mode (the GCT and the first LCT are byte-identical; the later
        // frames reuse the GCT). The mode's real contract is that no frame gets a
        // palette OF ITS OWN: that is `globalOwn == 0`, and the single repeat is
        // allowed because it changes no pixel. Local mode must differ, which
        // `localOwn > 0` proves on the same file it is measured from.
        check(globalTables <= 1,
              QStringLiteral("the global mode repeats the global table at most once (%1)")
                  .arg(globalTables));
        check(globalOwn == 0,
              QStringLiteral("no frame in the global mode carries a table of its own (%1)")
                  .arg(globalOwn));
        check(localTables > 0,
              QStringLiteral("the local mode writes real local tables (%1)").arg(localTables));
        check(localOwn > 0,
              QStringLiteral("frames in the local mode carry tables of their own (%1)")
                  .arg(localOwn));
        QTextStream(stdout) << "    two-scene file size: global " << QFileInfo(globalPath).size()
                            << " bytes, local " << QFileInfo(localPath).size() << " bytes\n";
    }
    }

    void changedRectangle() {
    // A moving sprite on a still background: the rect mode must write the
    // sprite's box with its own table, not a full-frame table per frame. The
    // full-frame Local encode is the control; both must decode to the source
    // picture (the rectangle only limits where the pixels are rewritten).
    {
        const QList<QImage> sprite = movingSprite(12, 128, 96);
        const QString rectPath = aeTestTempPath(QStringLiteral("gif_rect_local.gif"));
        const QString fullPath = aeTestTempPath(QStringLiteral("gif_rect_full.gif"));
        const QString rectAgain = aeTestTempPath(QStringLiteral("gif_rect_local_again.gif"));
        QString spriteError;
        check(encodeFrames(sprite, rectPath, media::GifEncoder::PaletteMode::Local,
                           &spriteError, true),
              QStringLiteral("the changed-rectangle animation encodes (%1)").arg(spriteError));
        check(encodeFrames(sprite, fullPath, media::GifEncoder::PaletteMode::Local,
                           &spriteError, false),
              QStringLiteral("the full-frame control encodes (%1)").arg(spriteError));
        check(encodeFrames(sprite, rectAgain, media::GifEncoder::PaletteMode::Local,
                           &spriteError, true),
              QStringLiteral("the changed-rectangle repeat encodes (%1)").arg(spriteError));

        QList<QImage> rectFrames;
        QList<QImage> fullFrames;
        check(decodeFrames(rectPath, sprite.size(), &rectFrames),
              QStringLiteral("the changed-rectangle animation decodes every frame"));
        check(decodeFrames(fullPath, sprite.size(), &fullFrames),
              QStringLiteral("the full-frame control decodes every frame"));
        if (rectFrames.size() == sprite.size()) {
            double rectError = 0.0;
            for (int i = 0; i < sprite.size(); ++i)
                rectError += meanError(sprite.at(i), rectFrames.at(i));
            rectError /= sprite.size();
            QTextStream(stdout) << "    moving sprite mean |error|: " << rectError << "\n";
            check(rectError < 6.0,
                  QStringLiteral("the changed-rectangle frames stay close to the source (%1)")
                      .arg(rectError, 0, 'f', 2));
        }
        const qint64 rectBytes = QFileInfo(rectPath).size();
        const qint64 fullBytes = QFileInfo(fullPath).size();
        QTextStream(stdout) << "    moving sprite file size: rect " << rectBytes
                            << " bytes, full-frame " << fullBytes << " bytes\n";
        check(rectBytes > 0 && fullBytes > 0 && rectBytes * 4 < fullBytes * 3,
              QStringLiteral("the changed rectangle is well under the full-frame size "
                             "(%1 vs %2 bytes)")
                  .arg(rectBytes).arg(fullBytes));
        const int rectTables = localTableCount(rectPath);
        check(rectTables > 0,
              QStringLiteral("the changed-rectangle animation carries local tables (%1)")
                  .arg(rectTables));
        check(readAll(rectPath) == readAll(rectAgain),
              QStringLiteral("the changed-rectangle encode is byte-deterministic"));
    }
    }

    void stillHold() {
    // Identical frames must not each write a full frame (that is the size the
    // delta optimisation exists to avoid). Their delays fold into the last
    // drawn frame, so a 5-frame hold decodes as one image with a 50 cs delay.
    {
        const QImage still = gradient(48, 32);
        QList<QImage> holds;
        for (int i = 0; i < 5; ++i) holds << still;
        const QString holdPath = aeTestTempPath(QStringLiteral("gif_hold_local.gif"));
        QString holdError;
        check(encodeFrames(holds, holdPath, media::GifEncoder::PaletteMode::Local,
                           &holdError, true),
              QStringLiteral("the still hold encodes (%1)").arg(holdError));
        const QByteArray bytes = readAll(holdPath);
        int descriptors = 0;
        int firstDelay = -1;
        int pos = 13;
        const uchar lsd = uchar(bytes.at(10));
        if (lsd & 0x80) pos += 3 * (1 << ((lsd & 7) + 1));
        while (pos < bytes.size()) {
            const uchar b = uchar(bytes.at(pos));
            if (b == 0x21) {
                const uchar label = uchar(bytes.at(pos + 1));
                pos += 2;
                int len = uchar(bytes.at(pos));
                if (label == 0xF9 && firstDelay < 0 && len >= 4)
                    firstDelay = uchar(bytes.at(pos + 2)) | (uchar(bytes.at(pos + 3)) << 8);
                while (pos < bytes.size()) {
                    len = uchar(bytes.at(pos++));
                    if (len == 0) break;
                    pos += len;
                }
            } else if (b == 0x2C) {
                ++descriptors;
                const uchar packed = uchar(bytes.at(pos + 9));
                pos += 10;
                if (packed & 0x80) pos += 3 * (1 << ((packed & 7) + 1));
                pos += 1;
                while (pos < bytes.size()) {
                    const int len = uchar(bytes.at(pos++));
                    if (len == 0) break;
                    pos += len;
                }
            } else if (b == 0x3B) {
                break;
            } else {
                break;
            }
        }
        QList<QImage> decoded;
        check(decodeFrames(holdPath, 1, &decoded) && decoded.size() == 1,
              QStringLiteral("the still hold decodes as one image"));
        check(descriptors == 1,
              QStringLiteral("identical frames write ONE image descriptor (%1)").arg(descriptors));
        check(firstDelay == 50,
              QStringLiteral("their time folds into its delay (%1 cs)").arg(firstDelay));
    }
    }

    void tableExtremes() {
    // A two-colour animation exercises the smallest table (2 entries) and LZW
    // minimum code 2; a noisy 256-colour animation fills and resets the LZW
    // dictionary, which is where a hand-written encoder typically breaks.
    {
        QList<QImage> mono;
        for (int i = 0; i < 4; ++i) {
            QImage img(40, 24, QImage::Format_RGBA8888);
            for (int y = 0; y < 24; ++y) {
                uchar* line = img.scanLine(y);
                for (int x = 0; x < 40; ++x) {
                    const bool white = ((x + i * 3) / 5 + y / 5) % 2 == 0;
                    line[4*x+0] = line[4*x+1] = line[4*x+2] = white ? 255 : 0;
                    line[4*x+3] = 255;
                }
            }
            mono << img;
        }
        const QString monoPath = aeTestTempPath(QStringLiteral("gif_mono_local.gif"));
        QString monoError;
        check(encodeFrames(mono, monoPath, media::GifEncoder::PaletteMode::Local, &monoError,
                           true, 2),
              QStringLiteral("the two-colour animation encodes (%1)").arg(monoError));
        QList<QImage> monoFrames;
        check(decodeFrames(monoPath, mono.size(), &monoFrames)
                  && monoFrames.size() == mono.size(),
              QStringLiteral("the two-colour animation decodes every frame"));
        if (monoFrames.size() == mono.size()) {
            double error = 0.0;
            for (int i = 0; i < mono.size(); ++i) error += meanError(mono.at(i), monoFrames.at(i));
            error /= mono.size();
            check(error < 1.0,
                  QStringLiteral("black and white survive exactly (%1)").arg(error, 0, 'f', 2));
        }

        QList<QImage> noise;
        for (int f = 0; f < 4; ++f) {
            QImage img(128, 96, QImage::Format_RGBA8888);
            quint32 seed = 0x9E3779B9u + quint32(f) * 2654435761u;
            for (int y = 0; y < 96; ++y) {
                uchar* line = img.scanLine(y);
                for (int x = 0; x < 128; ++x) {
                    seed = seed * 1664525u + 1013904223u;
                    line[4*x+0] = uchar(seed >> 24);
                    line[4*x+1] = uchar(seed >> 16);
                    line[4*x+2] = uchar(seed >> 8);
                    line[4*x+3] = 255;
                }
            }
            noise << img;
        }
        const QString noisePath = aeTestTempPath(QStringLiteral("gif_noise_local.gif"));
        QString noiseError;
        check(encodeFrames(noise, noisePath, media::GifEncoder::PaletteMode::Local, &noiseError,
                           true, 256),
              QStringLiteral("the 256-colour noise animation encodes (%1)").arg(noiseError));
        QList<QImage> noiseFrames;
        check(decodeFrames(noisePath, noise.size(), &noiseFrames)
                  && noiseFrames.size() == noise.size(),
              QStringLiteral("the noise animation decodes every frame (LZW dictionary resets)"));
        if (noiseFrames.size() == noise.size()) {
            double error = 0.0;
            for (int i = 0; i < noise.size(); ++i)
                error += meanError(noise.at(i), noiseFrames.at(i));
            error /= noise.size();
            check(error < 24.0,
                  QStringLiteral("256 colours keep the noise error bounded (%1)")
                      .arg(error, 0, 'f', 2));
        }
    }
    }

    void preview() {
    // The strip used to show the render's full colour, which a GIF never stores.
    // previewFrame must reproduce the file's own frame (Global), and a Local
    // preview must stay inside the table size it will write.
    {
        const QList<QImage> scenes = twoScenes(2, 96, 64);
        const QString previewPath = aeTestTempPath(QStringLiteral("gif_preview_global.gif"));
        QString previewError;

        media::GifEncoder::Config config;
        config.outputPath = previewPath;
        config.fps = 10;
        config.transparent = false;
        config.maxColours = 64;
        config.dither = media::GifEncoder::DitherMode::Diffusion;
        config.paletteMode = media::GifEncoder::PaletteMode::Global;
        const QImage preview = media::GifEncoder::previewFrame(scenes, 1, config);
        check(!preview.isNull(), QStringLiteral("the Global preview frame renders"));

        // The control must use the SAME config the preview was asked about
        // (encodeFrames defaults to no dither, which is a different file).
        media::GifEncoder previewEncoder;
        check(previewEncoder.encode(scenes, config, &previewError),
              QStringLiteral("the preview's control animation encodes (%1)")
                  .arg(previewError));
        QList<QImage> decoded;
        check(decodeFrames(previewPath, scenes.size(), &decoded),
              QStringLiteral("the preview's control animation decodes"));
        if (!preview.isNull() && decoded.size() == scenes.size()) {
            const QImage fileFrame = decoded.at(1).convertToFormat(QImage::Format_ARGB32);
            int differing = 0;
            if (fileFrame.size() == preview.size()) {
                for (int y = 0; y < preview.height(); ++y) {
                    for (int x = 0; x < preview.width(); ++x) {
                        if ((fileFrame.pixel(x, y) & 0x00ffffff)
                            != (preview.pixel(x, y) & 0x00ffffff)) {
                            ++differing;
                        }
                    }
                }
            } else {
                differing = -1;
            }
            check(differing == 0,
                  QStringLiteral("the Global preview is the encoded frame pixel-for-pixel "
                                 "(%1 differing)")
                      .arg(differing));
        }

        config.paletteMode = media::GifEncoder::PaletteMode::Local;
        const QImage localPreview = media::GifEncoder::previewFrame(scenes, 1, config);
        QSet<QRgb> localColours;
        for (int y = 0; y < localPreview.height(); ++y) {
            for (int x = 0; x < localPreview.width(); ++x) {
                localColours.insert(localPreview.pixel(x, y) & 0x00ffffff);
            }
        }
        check(localPreview.isNull() || localColours.size() <= 64,
              QStringLiteral("a Local preview stays inside its own table (%1 colours)")
                  .arg(localColours.size()));
    }
    }

    void determinism() {
        const QImage source = gradient(96, 64);
        const QString firstPath = aeTestTempPath(QStringLiteral("gif_determinism_a.gif"));
        const QString secondPath = aeTestTempPath(QStringLiteral("gif_determinism_b.gif"));
        QString error;
        check(encodeOne(source, firstPath, media::GifEncoder::DitherMode::Diffusion, &error),
              QStringLiteral("the first repeat encode succeeds (%1)").arg(error));
        check(encodeOne(source, secondPath, media::GifEncoder::DitherMode::Diffusion, &error),
              QStringLiteral("the second repeat encode succeeds (%1)").arg(error));
        const QByteArray first = readAll(firstPath);
        const QByteArray second = readAll(secondPath);
        check(!first.isEmpty() && first == second,
              QStringLiteral("two runs produce identical bytes (%1 vs %2)")
                  .arg(first.size()).arg(second.size()));
    }
};

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    TestGifQuality test;
    return QTest::qExec(&test, argc, argv);
}

#include "gif_quality.moc"
