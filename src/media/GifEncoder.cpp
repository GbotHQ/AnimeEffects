#include "media/GifEncoder.h"

#include <QFile>
#include <QImageReader>
#include <QHash>
#include <QRect>
#include <QSet>
#include <algorithm>
#include <cmath>
#include <cstring>

extern "C" {
#include <libavformat/avformat.h>
#include <libavcodec/avcodec.h>
#include <libavutil/frame.h>
#include <libavutil/imgutils.h>
#include <libavutil/opt.h>
}

namespace media {

namespace {

constexpr int kPaletteCount = 256;

// Fill any palette slots beyond the supplied colors with grays so the palette
// is always a complete 256 entries (a must for the pal8 GIF encoder).
void fillRemainingGray(QVector<quint32>& aPalette, int aStart) {
    for (int i = aStart; i < kPaletteCount; ++i) {
        const int v = (i - 1) * 255 / (kPaletteCount - 2);
        aPalette[i] = 0xFF000000u | (quint32(v) << 16) | (quint32(v) << 8) | quint32(v);
    }
}

// One occupied cell of a 32x32x32 RGB histogram, with the 8-bit representative
// colour and the pixel count that weights it.
struct ColorBin {
    quint8 r = 0, g = 0, b = 0;
    quint32 count = 0;
};

// A median-cut box over a contiguous range of the sorted bin vector.
struct ColorBox {
    int start = 0;
    int end = 0; // exclusive
    quint32 count = 0;
    quint8 rMin = 0, rMax = 0, gMin = 0, gMax = 0, bMin = 0, bMax = 0;
};

void computeBox(ColorBox& aBox, const QVector<ColorBin>& aBins) {
    aBox.count = 0;
    aBox.rMin = aBox.gMin = aBox.bMin = 255;
    aBox.rMax = aBox.gMax = aBox.bMax = 0;
    for (int i = aBox.start; i < aBox.end; ++i) {
        const ColorBin& bin = aBins.at(i);
        aBox.count += bin.count;
        aBox.rMin = std::min(aBox.rMin, bin.r);
        aBox.rMax = std::max(aBox.rMax, bin.r);
        aBox.gMin = std::min(aBox.gMin, bin.g);
        aBox.gMax = std::max(aBox.gMax, bin.g);
        aBox.bMin = std::min(aBox.bMin, bin.b);
        aBox.bMax = std::max(aBox.bMax, bin.b);
    }
}

// Build one palette (0xAARRGGBB) for the whole animation, by median cut over a
// 5-bit-per-channel histogram of every frame.
//
// This replaces "the 256 most frequent exact colours". Frequency alone spends a
// palette of 256 shades on a few loud regions and leaves the rest of the gamut
// empty; median cut splits the occupied colour volume until each box is one
// palette entry, which is the shape Photoshop's Adaptive/Perceptual palettes,
// Aseprite's Octree and FFmpeg's palettegen (range boxes) all take. The output is
// deterministic: bins are sorted by colour first, split ties go to the lower
// colour, and the final entries are sorted by RGB, so a repeated export produces
// the same palette and the same file size (the fit loop's verification depends on
// that).
void buildPalette(const QList<QImage>& aFrames, bool aTransparent, int aLimit,
                  QVector<quint32>& aPalette, bool& aHasTransparent, int* aUsed) {
    aHasTransparent = aTransparent;
    // A flat count array, not a QHash: QHash iteration order is randomized per
    // process, and the palette must be a function of the frames alone.
    constexpr int kCells = 32 * 32 * 32;
    QVector<quint32> histogram(kCells, 0);
    bool sawTransparent = false;
    for (const QImage& f : aFrames) {
        QImage img = f.convertToFormat(QImage::Format_RGBA8888);
        for (int y = 0; y < img.height(); ++y) {
            const uchar* line = img.constBits() + y * img.bytesPerLine();
            for (int x = 0; x < img.width(); ++x) {
                const uchar r = line[4 * x + 0], g = line[4 * x + 1], b = line[4 * x + 2];
                const uchar a = line[4 * x + 3];
                if (aTransparent && a < 128) { sawTransparent = true; continue; }
                const int cell = (int(r >> 3) << 10) | (int(g >> 3) << 5) | int(b >> 3);
                ++histogram[cell];
            }
        }
    }
    aHasTransparent = aTransparent || sawTransparent;

    QVector<ColorBin> bins;
    bins.reserve(kCells / 4);
    for (int cell = 0; cell < kCells; ++cell) {
        if (histogram.at(cell) == 0) continue;
        const int r5 = (cell >> 10) & 31, g5 = (cell >> 5) & 31, b5 = cell & 31;
        ColorBin bin;
        bin.r = quint8((r5 << 3) | (r5 >> 2));
        bin.g = quint8((g5 << 3) | (g5 >> 2));
        bin.b = quint8((b5 << 3) | (b5 >> 2));
        bin.count = histogram.at(cell);
        bins.push_back(bin);
    }
    // Deterministic initial order.
    std::sort(bins.begin(), bins.end(), [](const ColorBin& x, const ColorBin& y) {
        if (x.r != y.r) return x.r < y.r;
        if (x.g != y.g) return x.g < y.g;
        return x.b < y.b;
    });

    const int colorSlots = std::max(1, aLimit - (aHasTransparent ? 1 : 0));
    QVector<ColorBox> boxes;
    if (!bins.isEmpty()) {
        ColorBox first;
        first.start = 0;
        first.end = bins.size();
        computeBox(first, bins);
        boxes.push_back(first);
    }

    // Split the box with the largest weighted extent until the palette is full
    // or no box has two colours left. Weighted by count so a large flat region
    // gets a share, but a wide gradient still wins over two near-identical bins.
    while (boxes.size() < colorSlots) {
        int chosen = -1;
        qint64 bestScore = -1;
        for (int i = 0; i < boxes.size(); ++i) {
            const ColorBox& box = boxes.at(i);
            if (box.end - box.start < 2) continue;
            const int extent = std::max({ int(box.rMax) - int(box.rMin),
                                          int(box.gMax) - int(box.gMin),
                                          int(box.bMax) - int(box.bMin) });
            const qint64 score = qint64(extent) * qint64(box.count);
            if (score > bestScore || (score == bestScore && (chosen < 0 || box.start < boxes.at(chosen).start))) {
                bestScore = score;
                chosen = i;
            }
        }
        if (chosen < 0) break;

        ColorBox box = boxes.at(chosen);
        const int rExtent = int(box.rMax) - int(box.rMin);
        const int gExtent = int(box.gMax) - int(box.gMin);
        const int bExtent = int(box.bMax) - int(box.bMin);
        const int axis = (rExtent >= gExtent && rExtent >= bExtent)
                             ? 0
                             : (gExtent >= bExtent ? 1 : 2);
        std::sort(bins.begin() + box.start, bins.begin() + box.end,
                  [axis](const ColorBin& x, const ColorBin& y) {
                      if (axis == 0) {
                          if (x.r != y.r) return x.r < y.r;
                          if (x.g != y.g) return x.g < y.g;
                          return x.b < y.b;
                      }
                      if (axis == 1) {
                          if (x.g != y.g) return x.g < y.g;
                          if (x.r != y.r) return x.r < y.r;
                          return x.b < y.b;
                      }
                      if (x.b != y.b) return x.b < y.b;
                      if (x.r != y.r) return x.r < y.r;
                      return x.g < y.g;
                  });
        // Split at the weighted median, always leaving both halves non-empty.
        const quint32 half = box.count / 2;
        quint32 accumulated = 0;
        int split = box.start + 1;
        for (int i = box.start; i < box.end - 1; ++i) {
            accumulated += bins.at(i).count;
            if (accumulated >= half) {
                split = i + 1;
                break;
            }
        }
        split = std::clamp(split, box.start + 1, box.end - 1);

        ColorBox left;
        left.start = box.start;
        left.end = split;
        computeBox(left, bins);
        ColorBox right;
        right.start = split;
        right.end = box.end;
        computeBox(right, bins);
        boxes[chosen] = left;
        boxes.push_back(right);
    }

    QVector<quint32> colors;
    colors.reserve(boxes.size());
    for (const ColorBox& box : boxes) {
        quint64 sumR = 0, sumG = 0, sumB = 0, weight = 0;
        for (int i = box.start; i < box.end; ++i) {
            const ColorBin& bin = bins.at(i);
            sumR += quint64(bin.r) * bin.count;
            sumG += quint64(bin.g) * bin.count;
            sumB += quint64(bin.b) * bin.count;
            weight += bin.count;
        }
        if (weight == 0) continue;
        const quint32 r = quint32((sumR + weight / 2) / weight);
        const quint32 g = quint32((sumG + weight / 2) / weight);
        const quint32 b = quint32((sumB + weight / 2) / weight);
        colors.push_back(0xFF000000u | (r << 16) | (g << 8) | b);
    }
    // Deterministic palette order (the transparent entry stays index 0).
    std::sort(colors.begin(), colors.end());

    aPalette.fill(0, kPaletteCount);
    int paletteIndex = 0;
    if (aHasTransparent) aPalette[paletteIndex++] = 0x00000000;
    for (const quint32 color : colors) {
        if (paletteIndex >= aLimit) break;
        aPalette[paletteIndex++] = color;
    }
    if (aUsed) *aUsed = paletteIndex;
    fillRemainingGray(aPalette, paletteIndex);
}

// Load a user-supplied palette PNG. Its pixels ARE the palette (the ffmpeg
// paletteuse convention): each distinct opaque pixel color becomes one entry.
// If transparency is requested (or the PNG contains a fully-transparent pixel),
// entry 0 is reserved as the transparent index.
bool loadPaletteFromPng(const QString& aPath, bool aTransparent, int aLimit,
                        QVector<quint32>& aPalette, bool& aHasTransparent, int* aUsed) {
    QImageReader reader(aPath);
    reader.setAutoTransform(true);
    QImage pal = reader.read();
    if (pal.isNull()) return false; // caller sets a readable-error message

    pal = pal.convertToFormat(QImage::Format_RGBA8888);
    QSet<quint32> seen;
    bool palHasTransparent = false;
    for (int y = 0; y < pal.height(); ++y) {
        const uchar* line = pal.constBits() + y * pal.bytesPerLine();
        for (int x = 0; x < pal.width(); ++x) {
            const uchar r = line[4*x+0], g = line[4*x+1], b = line[4*x+2], a = line[4*x+3];
            if (a < 128) { palHasTransparent = true; continue; }
            const quint32 rgb = (quint32(r) << 16) | (quint32(g) << 8) | quint32(b);
            if (seen.contains(rgb)) continue;
            seen.insert(rgb);
            if (seen.size() > kPaletteCount) break; // too many colors; keep first 256
        }
        if (seen.size() > kPaletteCount) break;
    }

    aPalette.fill(0, kPaletteCount);
    aHasTransparent = aTransparent || palHasTransparent;
    int paletteIndex = 0;
    if (aHasTransparent) {
        aPalette[0] = 0x00000000;
        paletteIndex = 1;
    }
    // Deterministic order (sorted by RGB) so a given PNG always maps identically.
    QList<quint32> colors = seen.values();
    std::sort(colors.begin(), colors.end());
    for (const quint32 rgb : colors) {
        if (paletteIndex >= aLimit) break;
        aPalette[paletteIndex++] = 0xFF000000u | rgb;
    }
    if (aUsed) *aUsed = paletteIndex;
    fillRemainingGray(aPalette, paletteIndex);
    return true;
}

// The 8x8 Bayer matrix, 0..63. Ordered dithering keeps the same pattern on every
// frame, which is why GIMP documents positioned dithering as well suited to
// animations: error diffusion can shimmer as the picture moves.
constexpr int kBayer8[8][8] = {
    { 0, 32,  8, 40,  2, 34, 10, 42},
    {48, 16, 56, 24, 50, 18, 58, 26},
    {12, 44,  4, 36, 14, 46,  6, 38},
    {60, 28, 52, 20, 62, 30, 54, 22},
    { 3, 35, 11, 43,  1, 33,  9, 41},
    {51, 19, 59, 27, 49, 17, 57, 25},
    {15, 47,  7, 39, 13, 45,  5, 37},
    {63, 31, 55, 23, 61, 29, 53, 21},
};

// Map one frame to palette indices. The palette size is a hard limit; this is
// where a professional GIF spends its quality: nearest colour on its own bands a
// gradient (Photoshop's "No Dither" warning), so diffusion and ordered modes
// trade a little LZW-compressible noise for a much lower colour error.
void mapFrame(const QImage& aImage, bool aTransparent, bool aHasAlpha,
              const QVector<quint32>& aPalette, const QVector<uchar>& aLut,
              GifEncoder::DitherMode aMode, uchar* aDst, int aDstLine) {
    const int width = aImage.width();
    const int height = aImage.height();
    const int stride = aImage.bytesPerLine();
    const uchar* src = aImage.constBits();

    if (aMode == GifEncoder::DitherMode::None) {
        for (int y = 0; y < height; ++y) {
            const uchar* line = src + y * stride;
            uchar* row = aDst + y * aDstLine;
            for (int x = 0; x < width; ++x) {
                const uchar a = line[4 * x + 3];
                if (aTransparent && aHasAlpha && a < 128) { row[x] = 0; continue; }
                const int cell = (int(line[4 * x + 0] >> 3) << 10)
                                 | (int(line[4 * x + 1] >> 3) << 5)
                                 | int(line[4 * x + 2] >> 3);
                row[x] = aLut.at(cell);
            }
        }
        return;
    }

    if (aMode == GifEncoder::DitherMode::Ordered) {
        // The bias is half a 5-bit cell: the pattern can move a colour across the
        // nearest-colour boundary, which is what breaks a visible band.
        constexpr float kBias = 32.0f;
        for (int y = 0; y < height; ++y) {
            const uchar* line = src + y * stride;
            uchar* row = aDst + y * aDstLine;
            for (int x = 0; x < width; ++x) {
                const uchar a = line[4 * x + 3];
                if (aTransparent && aHasAlpha && a < 128) { row[x] = 0; continue; }
                const float threshold = (kBayer8[y & 7][x & 7] + 0.5f) / 64.0f - 0.5f;
                const float bias = threshold * kBias;
                const int r = std::clamp(int(std::lround(line[4 * x + 0] + bias)), 0, 255);
                const int g = std::clamp(int(std::lround(line[4 * x + 1] + bias)), 0, 255);
                const int b = std::clamp(int(std::lround(line[4 * x + 2] + bias)), 0, 255);
                const int cell = ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
                row[x] = aLut.at(cell);
            }
        }
        return;
    }

    // Floyd-Steinberg error diffusion (the Photoshop "Diffusion" family; FFmpeg's
    // paletteuse defaults to a related sierra2_4a kernel).
    QVector<float> curR(width + 2), curG(width + 2), curB(width + 2);
    QVector<float> nextR(width + 2), nextG(width + 2), nextB(width + 2);
    for (int y = 0; y < height; ++y) {
        std::fill(nextR.begin(), nextR.end(), 0.0f);
        std::fill(nextG.begin(), nextG.end(), 0.0f);
        std::fill(nextB.begin(), nextB.end(), 0.0f);
        const uchar* line = src + y * stride;
        uchar* row = aDst + y * aDstLine;
        for (int x = 0; x < width; ++x) {
            const int ix = x + 1;
            const uchar a = line[4 * x + 3];
            if (aTransparent && aHasAlpha && a < 128) { row[x] = 0; continue; }
            const int r = std::clamp(int(std::lround(line[4 * x + 0] + curR.at(ix))), 0, 255);
            const int g = std::clamp(int(std::lround(line[4 * x + 1] + curG.at(ix))), 0, 255);
            const int b = std::clamp(int(std::lround(line[4 * x + 2] + curB.at(ix))), 0, 255);
            const int cell = ((r >> 3) << 10) | ((g >> 3) << 5) | (b >> 3);
            const uchar index = aLut.at(cell);
            row[x] = index;
            const quint32 color = aPalette.at(index);
            const float er = float(r - int((color >> 16) & 0xFF));
            const float eg = float(g - int((color >> 8) & 0xFF));
            const float eb = float(b - int(color & 0xFF));
            curR[ix + 1] += er * (7.0f / 16.0f);
            curG[ix + 1] += eg * (7.0f / 16.0f);
            curB[ix + 1] += eb * (7.0f / 16.0f);
            nextR[ix - 1] += er * (3.0f / 16.0f);
            nextG[ix - 1] += eg * (3.0f / 16.0f);
            nextB[ix - 1] += eb * (3.0f / 16.0f);
            nextR[ix] += er * (5.0f / 16.0f);
            nextG[ix] += eg * (5.0f / 16.0f);
            nextB[ix] += eb * (5.0f / 16.0f);
            nextR[ix + 1] += er * (1.0f / 16.0f);
            nextG[ix + 1] += eg * (1.0f / 16.0f);
            nextB[ix + 1] += eb * (1.0f / 16.0f);
        }
        curR.swap(nextR);
        curG.swap(nextG);
        curB.swap(nextB);
    }
}

// Build a 32x32x32 LUT mapping quantized RGB -> nearest palette index.
// aUsed is how many entries the palette actually built. The rest are grey filler
// (GIF always carries 256 slots), and searching them would let the encoder emit
// colours that are not in the palette the fit loop asked for: reducing the palette
// to 8 entries produced a BIGGER file, because a grey filler was often the nearest
// match and every grey used costs bits.
void buildLut(const QVector<quint32>& aPalette, int aUsed, QVector<uchar>& aLut) {
    const int kCube = 32;
    aLut.fill(0, kCube * kCube * kCube);
    for (int ci = 0; ci < kCube; ++ci)
        for (int cj = 0; cj < kCube; ++cj)
            for (int ck = 0; ck < kCube; ++ck) {
                const int cell = (ci << 10) | (cj << 5) | ck;
                int best = 1, bestD = INT_MAX;
                // representative color of the cell (5 bits -> 8 bits)
                const int R = (ci << 3) | (ci >> 2);
                const int G = (cj << 3) | (cj >> 2);
                const int B = (ck << 3) | (ck >> 2);
                for (int p = 0; p < aUsed; ++p) {
                    const quint32 c = aPalette[p];
                    if ((c >> 24) == 0) continue; // skip transparent
                    const int pr = (c >> 16) & 0xFF, pg = (c >> 8) & 0xFF, pb = c & 0xFF;
                    const int dr = R - pr, dg = G - pg, db = B - pb;
                    const int d = dr * dr + dg * dg + db * db;
                    if (d < bestD) { bestD = d; best = p; }
                }
                aLut[cell] = uchar(best);
            }
}

// A LUT is a pure function of the palette's first aUsed entries. Local mode
// rebuilds one per frame, and consecutive frames very often share the table (a
// still background, a limited palette): cache by the palette bytes so the exact
// output is unchanged and the common case skips the 32768-cell scan.
const QVector<uchar>& cachedLut(QHash<QByteArray, QVector<uchar>>& aCache,
                                const QVector<quint32>& aPalette, int aUsed) {
    QByteArray key;
    key.reserve(4 + aUsed * 4);
    key.append(char(aUsed & 0xFF));
    key.append(char((aUsed >> 8) & 0xFF));
    key.append(char((aUsed >> 16) & 0xFF));
    key.append(char((aUsed >> 24) & 0xFF));
    key.append(reinterpret_cast<const char*>(aPalette.constData()), aUsed * 4);
    const auto found = aCache.constFind(key);
    if (found != aCache.constEnd()) return found.value();
    QVector<uchar> lut;
    buildLut(aPalette, aUsed, lut);
    return aCache.insert(key, lut).value();
}

// ---- the changed-rectangle Local path -------------------------------------
//
// The shared gif muxer can express neither a per-frame rectangle nor a table
// smaller than 256 entries (libavcodec's encoder always writes a 256-entry
// global table for pal8), so the changed-rectangle write is a small muxer of our
// own: header, Netscape loop, GCE, an offset descriptor with the rectangle's own
// trimmed table, and GIF LZW. Palette mapping and the median cut above still do
// the colour work; this part only writes what Aseprite/ScreenToGif write.
void appendLe16(QByteArray& aOut, quint16 aValue) {
    aOut.append(char(aValue & 0xFF));
    aOut.append(char((aValue >> 8) & 0xFF));
}

// The smallest power-of-two table GIF can carry that holds aUsed entries.
int paletteTableSize(int aUsed) {
    int size = 2;
    while (size < aUsed && size < kPaletteCount) size <<= 1;
    return size;
}

void appendPalette(QByteArray& aOut, const QVector<quint32>& aPalette, int aCount) {
    for (int i = 0; i < aCount; ++i) {
        const quint32 c = aPalette.at(i);
        aOut.append(char((c >> 16) & 0xFF));
        aOut.append(char((c >> 8) & 0xFF));
        aOut.append(char(c & 0xFF));
    }
}

// A Graphic Control Extension: disposal 1 ("do not dispose", so the rectangles
// accumulate), no transparency, the given delay in centiseconds.
void appendGce(QByteArray& aOut, quint16 aDelay) {
    aOut.append(char(0x21));
    aOut.append(char(0xF9));
    aOut.append(char(4));
    aOut.append(char(0x04));
    appendLe16(aOut, aDelay);
    aOut.append(char(0)); // transparent colour index (unused)
    aOut.append(char(0));
}

void appendDescriptor(QByteArray& aOut, int aLeft, int aTop, int aWidth, int aHeight,
                      bool aLocalTable, int aTableSize,
                      const QVector<quint32>& aPalette) {
    aOut.append(char(0x2C));
    appendLe16(aOut, quint16(aLeft));
    appendLe16(aOut, quint16(aTop));
    appendLe16(aOut, quint16(aWidth));
    appendLe16(aOut, quint16(aHeight));
    // Bit 7: local table. Bits 2..0: log2(entries) - 1. No interlace, no sort.
    uchar packed = 0;
    if (aLocalTable) {
        int sizeCode = 0;
        for (int n = aTableSize; n > 2; n >>= 1) ++sizeCode;
        packed = uchar(0x80 | (sizeCode & 7));
    }
    aOut.append(char(packed));
    if (aLocalTable) appendPalette(aOut, aPalette, aTableSize);
}

// GIF LZW: codes packed LSB-first, dictionary reset at 4096 with a clear code,
// end code, then the sub-block envelope. The decoder (QMovie, ffmpeg, browsers)
// is the oracle in gif_quality.
QByteArray gifLzw(const QVector<uchar>& aIndices, int aMinCodeSize) {
    const int clearCode = 1 << aMinCodeSize;
    const int endCode = clearCode + 1;
    QByteArray out;
    int bitBuffer = 0;
    int bitCount = 0;
    const auto emitCode = [&](int aCode, int aBits) {
        bitBuffer |= (aCode & ((1 << aBits) - 1)) << bitCount;
        bitCount += aBits;
        while (bitCount >= 8) {
            out.append(char(bitBuffer & 0xFF));
            bitBuffer >>= 8;
            bitCount -= 8;
        }
    };

    // An open-addressing table (the classic 5003-slot GIF LZW hash), not a
    // QHash: the GIF encoder visits every pixel and a node-based map made this
    // path ~10x slower than libavcodec's own LZW on a 512x512 animation.
    constexpr int kHashSize = 5003;
    QVector<quint32> keys(kHashSize, 0xFFFFFFFFu);
    QVector<quint16> codes(kHashSize, 0xFFFF);
    const auto clearTable = [&]() {
        std::fill(codes.begin(), codes.end(), quint16(0xFFFF));
        std::fill(keys.begin(), keys.end(), 0xFFFFFFFFu);
    };
    int nextCode = endCode + 1;
    int codeSize = aMinCodeSize + 1;
    emitCode(clearCode, codeSize);

    if (!aIndices.isEmpty()) {
        int current = aIndices.first();
        for (int i = 1; i < aIndices.size(); ++i) {
            const int pixel = aIndices.at(i);
            const quint32 key = (quint32(current) << 8) | quint32(pixel);
            int slot = int((key * 2654435761u) % kHashSize);
            int found = -1;
            while (codes.at(slot) != 0xFFFF) {
                if (keys.at(slot) == key) {
                    found = slot;
                    break;
                }
                slot = (slot + 1) % kHashSize;
            }
            if (found >= 0) {
                current = codes.at(found);
                continue;
            }
            emitCode(current, codeSize);
            if (nextCode < 4096) {
                keys[slot] = key;
                codes[slot] = quint16(nextCode);
                ++nextCode;
                // The decoder adds its entry one code later than the encoder
                // (the first code after a clear has no prefix), so the size
                // grows one insertion late: giflib's `RunningCode > MaxCode1`.
                if (nextCode > (1 << codeSize) && codeSize < 12) ++codeSize;
            } else {
                emitCode(clearCode, codeSize);
                clearTable();
                nextCode = endCode + 1;
                codeSize = aMinCodeSize + 1;
            }
            current = pixel;
        }
        emitCode(current, codeSize);
    }
    emitCode(endCode, codeSize);
    if (bitCount > 0) out.append(char(bitBuffer & 0xFF));

    QByteArray block;
    block.append(char(aMinCodeSize));
    for (int pos = 0; pos < out.size(); pos += 255) {
        const int chunk = std::min<int>(255, int(out.size()) - pos);
        block.append(char(chunk));
        block.append(out.constData() + pos, chunk);
    }
    block.append(char(0));
    return block;
}

// The bounding box of the pixels that differ between two same-size RGBA8888
// frames. Empty when the frames are identical.
QRect changedBounds(const QImage& aPrevious, const QImage& aCurrent) {
    int left = aCurrent.width();
    int top = aCurrent.height();
    int right = -1;
    int bottom = -1;
    const int bytes = aCurrent.width() * 4;
    for (int y = 0; y < aCurrent.height(); ++y) {
        const uchar* prev = aPrevious.constBits() + y * aPrevious.bytesPerLine();
        const uchar* cur = aCurrent.constBits() + y * aCurrent.bytesPerLine();
        if (std::memcmp(prev, cur, size_t(bytes)) == 0) continue;
        int x0 = 0;
        while (x0 < aCurrent.width() && std::memcmp(prev + x0 * 4, cur + x0 * 4, 4) == 0) ++x0;
        int x1 = aCurrent.width() - 1;
        while (x1 > x0 && std::memcmp(prev + x1 * 4, cur + x1 * 4, 4) == 0) --x1;
        left = std::min(left, x0);
        right = std::max(right, x1);
        top = std::min(top, y);
        bottom = y;
    }
    if (right < left) return QRect();
    return QRect(left, top, right - left + 1, bottom - top + 1);
}

} // namespace

bool GifEncoder::encodeLocalRects(const QList<QImage>& aFrames, const Config& aConfig,
                                  QString* aError) {
    mError.clear();
    const int width = aFrames.first().width();
    const int height = aFrames.first().height();
    const int limit = std::clamp(aConfig.maxColours, 2, kPaletteCount);
    const int delay = std::max(1, int(std::lround(100.0 / double(aConfig.fps))));

    QList<QImage> frames;
    frames.reserve(aFrames.size());
    for (const QImage& frame : aFrames) {
        if (frame.width() != width || frame.height() != height) {
            mError = QStringLiteral("gif frames have different sizes");
            if (aError) *aError = mError;
            return false;
        }
        frames.push_back(frame.convertToFormat(QImage::Format_RGBA8888));
    }

    // Frame 0 builds the animation's first table and is written whole; its table
    // is the file's global table.
    QVector<quint32> palette;
    QVector<uchar> indices(width * height);
    bool unusedAlpha = false;
    int used = 0;
    buildPalette(QList<QImage>{ frames.first() }, false, limit, palette, unusedAlpha, &used);
    QHash<QByteArray, QVector<uchar>> lutCache;
    const QVector<uchar>& lut = cachedLut(lutCache, palette, used);
    mapFrame(frames.first(), false, false, palette, lut, aConfig.dither, indices.data(), width);
    const int firstTable = paletteTableSize(used);
    int firstSizeCode = 0;
    for (int n = firstTable; n > 2; n >>= 1) ++firstSizeCode;
    int firstMinCode = std::max(2, firstSizeCode + 1);

    QByteArray file;
    file.reserve(1024 + frames.size() * 64);
    file.append("GIF89a", 6);
    appendLe16(file, quint16(width));
    appendLe16(file, quint16(height));
    // Global table present, 8-bit colour resolution, log2(entries) - 1.
    file.append(char(0xF0 | uchar(firstSizeCode)));
    file.append(char(0));    // background colour index
    file.append(char(0));    // pixel aspect ratio
    appendPalette(file, palette, firstTable);
    // 0 means loop forever; -1 omits the extension (play once), the muxer's own
    // convention that Config::loop already used.
    if (aConfig.loop >= 0) {
        file.append(char(0x21));
        file.append(char(0xFF));
        file.append(char(11));
        file.append("NETSCAPE2.0", 11);
        file.append(char(3));
        file.append(char(1));
        appendLe16(file, quint16(aConfig.loop));
        file.append(char(0));
    }
    int lastGceOffset = file.size();
    appendGce(file, quint16(delay));
    appendDescriptor(file, 0, 0, width, height, false, firstTable, palette);
    file.append(gifLzw(indices, firstMinCode));

    // Every later frame writes only the bounding box of the pixels that differ
    // from the previous SOURCE frame, with a table built from that box. Drawing
    // over the accumulated canvas is exactly the source picture because the box
    // covers every pixel that changed. A frame with no change is folded into the
    // previous frame's delay instead of drawing anything.
    int pendingDelay = 0;
    for (int fi = 1; fi < frames.size(); ++fi) {
        const QRect rect = changedBounds(frames.at(fi - 1), frames.at(fi));
        if (rect.isEmpty()) {
            pendingDelay += delay;
            continue;
        }
        const QImage crop = frames.at(fi).copy(rect);
        QVector<quint32> rectPalette;
        QVector<uchar> rectIndices(rect.width() * rect.height());
        int rectUsed = 0;
        buildPalette(QList<QImage>{ crop }, false, limit, rectPalette, unusedAlpha, &rectUsed);
        const QVector<uchar>& rectLut = cachedLut(lutCache, rectPalette, rectUsed);
        mapFrame(crop, false, false, rectPalette, rectLut, aConfig.dither, rectIndices.data(),
                 rect.width());
        const int rectTable = paletteTableSize(rectUsed);
        int rectSizeCode = 0;
        for (int n = rectTable; n > 2; n >>= 1) ++rectSizeCode;
        const int rectMinCode = std::max(2, rectSizeCode + 1);
        lastGceOffset = file.size();
        appendGce(file, quint16(std::min<int>(65535, delay + pendingDelay)));
        pendingDelay = 0;
        appendDescriptor(file, rect.left(), rect.top(), rect.width(), rect.height(), true,
                         rectTable, rectPalette);
        file.append(gifLzw(rectIndices, rectMinCode));
    }
    if (pendingDelay > 0) {
        // Trailing unchanged frames: their time belongs to the last drawn frame.
        const int at = lastGceOffset + 4; // GCE: 21 F9 04 packed, then the delay
        const quint32 current = quint32(uchar(file.at(at)))
                                | (quint32(uchar(file.at(at + 1))) << 8);
        const quint32 total = std::min<quint32>(65535, current + quint32(pendingDelay));
        file[at] = char(total & 0xFF);
        file[at + 1] = char((total >> 8) & 0xFF);
    }
    file.append(char(0x3B));

    QFile out(aConfig.outputPath);
    if (!out.open(QIODevice::WriteOnly)) {
        mError = QStringLiteral("could not open the gif output");
        if (aError) *aError = mError;
        return false;
    }
    if (out.write(file) != file.size()) {
        mError = QStringLiteral("could not write the gif");
        if (aError) *aError = mError;
        return false;
    }
    return true;
}

bool GifEncoder::encode(const QList<QImage>& aFrames, const Config& aConfig, QString* aError) {
    mError.clear();
    if (aFrames.isEmpty()) { mError = QStringLiteral("no frames to encode"); if (aError) *aError = mError; return false; }
    if (aFrames.first().width() <= 0 || aFrames.first().height() <= 0 || aConfig.fps <= 0) {
        mError = QStringLiteral("invalid gif parameters"); if (aError) *aError = mError; return false;
    }

    const int width = aFrames.first().width();
    const int height = aFrames.first().height();

    // How many entries the palette may use. 256 is a GIF's ceiling, not a target:
    // a capped destination can be fitted by quantising harder instead of shrinking.
    const int limit = std::clamp(aConfig.maxColours, 2, kPaletteCount);

    // A user palette is one table by definition; the local mode is ignored then.
    const bool local =
        aConfig.paletteMode == PaletteMode::Local && aConfig.palettePath.isEmpty();
    // An opaque Local export writes changed rectangles with their own tables
    // (Aseprite/ScreenToGif). A transparent one cannot: GIF transparency cannot
    // erase a previous pixel, so a delta rectangle would leave a trail; it keeps
    // the full-frame path below.
    if (local && aConfig.localChangedRects && !aConfig.transparent) {
        return encodeLocalRects(aFrames, aConfig, aError);
    }

    int used = 0;
    QVector<quint32> palette;
    bool alpha = false;
    if (!aConfig.palettePath.isEmpty()) {
        if (!loadPaletteFromPng(aConfig.palettePath, aConfig.transparent, limit, palette, alpha, &used)) {
            mError = QStringLiteral("could not load palette: ") + aConfig.palettePath;
            if (aError) *aError = mError;
            return false;
        }
    } else if (local) {
        // The FIRST frame's table is the GIF's global table; every later frame
        // gets its own. libavcodec writes an LCT when the pal8 frame's palette
        // differs, which is the whole mechanism (no custom muxer).
        buildPalette(QList<QImage>{aFrames.first()}, aConfig.transparent, limit, palette, alpha,
                     &used);
    } else {
        buildPalette(aFrames, aConfig.transparent, limit, palette, alpha, &used);
    }
    QVector<uchar> lut;
    buildLut(palette, used, lut);
    QHash<QByteArray, QVector<uchar>> lutCache;

    AVFormatContext* fmt = nullptr;
    if (::avformat_alloc_output_context2(&fmt, nullptr, "gif", aConfig.outputPath.toUtf8().constData()) < 0) {
        mError = QStringLiteral("could not allocate gif muxer"); if (aError) *aError = mError; return false;
    }
    const AVCodec* codec = ::avcodec_find_encoder(AV_CODEC_ID_GIF);
    AVCodecContext* ctx = ::avcodec_alloc_context3(codec);
    ctx->width = width; ctx->height = height;
    ctx->pix_fmt = AV_PIX_FMT_PAL8;
    ctx->time_base = AVRational{ 1, aConfig.fps };
    ctx->framerate = AVRational{ aConfig.fps, 1 };
    if (::avcodec_open2(ctx, codec, nullptr) < 0) {
        mError = QStringLiteral("could not open gif encoder"); ::avcodec_free_context(&ctx); ::avformat_free_context(fmt);
        if (aError) *aError = mError; return false;
    }
    AVStream* stream = ::avformat_new_stream(fmt, nullptr);
    stream->id = fmt->nb_streams - 1;
    if (::avcodec_parameters_from_context(stream->codecpar, ctx) < 0) {
        mError = QStringLiteral("could not set gif stream params"); if (aError) *aError = mError;
        ::avcodec_free_context(&ctx); ::avformat_free_context(fmt); return false;
    }
    stream->time_base = ctx->time_base;
    stream->avg_frame_rate = AVRational{ aConfig.fps, 1 };
    if (::avio_open(&fmt->pb, aConfig.outputPath.toUtf8().constData(), AVIO_FLAG_WRITE) < 0) {
        mError = QStringLiteral("could not write gif header"); if (aError) *aError = mError;
        ::avformat_free_context(fmt); ::avcodec_free_context(&ctx); return false;
    }
    // The loop count is a MUXER option ("-loop": -1 no loop, 0 infinite), and it
    // only reaches the file if it is passed at header time. Config::loop was
    // declared and never used, so every GIF looped forever no matter what the
    // export dialog's Loop box said.
    AVDictionary* headerOpts = nullptr;
    if (aConfig.loop != 0) {
        ::av_dict_set(&headerOpts, "loop", QByteArray::number(aConfig.loop).constData(), 0);
    }
    const int headerRet = ::avformat_write_header(fmt, &headerOpts);
    // A silently ignored option is how a control stops meaning anything.
    const AVDictionaryEntry* ignored = ::av_dict_get(headerOpts, "", nullptr, AV_DICT_IGNORE_SUFFIX);
    const bool hadUnknown = (ignored != nullptr);
    const QString unknownKey = hadUnknown ? QString::fromUtf8(ignored->key) : QString();
    ::av_dict_free(&headerOpts);
    if (hadUnknown) {
        // Out of range and unknown are indistinguishable here: ffmpeg leaves the
        // entry in the dictionary in both cases.
        mError = QStringLiteral("the gif muxer did not accept the '%1' option (unknown or out of "
                                "range)").arg(unknownKey);
        ::avformat_free_context(fmt); ::avcodec_free_context(&ctx);
        if (aError) *aError = mError;
        return false;
    }
    if (headerRet < 0) {
        mError = QStringLiteral("could not write gif header"); if (aError) *aError = mError;
        ::avformat_free_context(fmt); ::avcodec_free_context(&ctx); return false;
    }

    bool ok = true;
    AVFrame* frame = ::av_frame_alloc();
    frame->format = AV_PIX_FMT_PAL8;
    frame->width = width; frame->height = height;
    if (::av_frame_get_buffer(frame, 0) < 0) { ok = false; mError = QStringLiteral("frame buffer alloc failed"); }
    // The palette lives in data[1] (uint32_t[256]) for pal8.
    if (ok) std::memcpy(frame->data[1], palette.constData(), kPaletteCount * 4);

    for (int fi = 0; fi < aFrames.size() && ok; ++fi) {
        QImage img = aFrames[fi].convertToFormat(QImage::Format_RGBA8888);
        if (::av_frame_make_writable(frame) < 0) { ok = false; mError = QStringLiteral("frame not writable"); break; }
        if (local && fi > 0) {
            buildPalette(QList<QImage>{aFrames.at(fi)}, aConfig.transparent, limit, palette,
                         alpha, &used);
            lut = cachedLut(lutCache, palette, used);
            std::memcpy(frame->data[1], palette.constData(), kPaletteCount * 4);
        }
        mapFrame(img, aConfig.transparent, alpha, palette, lut, aConfig.dither,
                 frame->data[0], frame->linesize[0]);
        frame->pts = fi;

        if (::avcodec_send_frame(ctx, frame) >= 0) {
            AVPacket* pkt = ::av_packet_alloc();
            int ret;
            while ((ret = ::avcodec_receive_packet(ctx, pkt)) >= 0) {
                ::av_packet_rescale_ts(pkt, ctx->time_base, stream->time_base);
                pkt->stream_index = stream->index;
                if (::av_interleaved_write_frame(fmt, pkt) < 0) { ok = false; mError = QStringLiteral("gif write failed"); }
                ::av_packet_unref(pkt);
                if (!ok) break;
            }
            ::av_packet_free(&pkt);
            if (ok && ret != AVERROR(EAGAIN) && ret != AVERROR_EOF) { ok = false; mError = QStringLiteral("gif encode error"); }
        } else { ok = false; mError = QStringLiteral("gif send_frame failed"); }
    }

    if (ok) {
        ::avcodec_send_frame(ctx, nullptr);
        AVPacket* pkt = ::av_packet_alloc();
        int ret;
        while ((ret = ::avcodec_receive_packet(ctx, pkt)) >= 0) {
            ::av_packet_rescale_ts(pkt, ctx->time_base, stream->time_base);
            pkt->stream_index = stream->index;
            if (::av_interleaved_write_frame(fmt, pkt) < 0) ok = false;
            ::av_packet_unref(pkt);
            if (!ok) break;
        }
        ::av_packet_free(&pkt);
        if (::av_write_trailer(fmt) < 0) ok = false;
    }

    ::av_frame_free(&frame);
    if (fmt->pb) ::avio_closep(&fmt->pb);
    ::avformat_free_context(fmt);
    ::avcodec_free_context(&ctx);

    if (!ok && aError) *aError = mError;
    return ok;
}

QImage GifEncoder::previewFrame(const QList<QImage>& aFrames, int aIndex, const Config& aConfig) {
    if (aFrames.isEmpty() || aIndex < 0 || aIndex >= aFrames.size()) return QImage();
    const QImage frame = aFrames.at(aIndex).convertToFormat(QImage::Format_RGBA8888);
    if (frame.isNull() || frame.width() <= 0 || frame.height() <= 0) return QImage();

    const int limit = std::clamp(aConfig.maxColours, 2, kPaletteCount);
    const bool local =
        aConfig.paletteMode == PaletteMode::Local && aConfig.palettePath.isEmpty();
    QVector<quint32> palette;
    bool alpha = false;
    int used = 0;
    if (!aConfig.palettePath.isEmpty()) {
        if (!loadPaletteFromPng(aConfig.palettePath, aConfig.transparent, limit, palette, alpha,
                                &used)) {
            return QImage();
        }
    } else if (local) {
        buildPalette(QList<QImage>{frame}, aConfig.transparent, limit, palette, alpha, &used);
    } else {
        buildPalette(aFrames, aConfig.transparent, limit, palette, alpha, &used);
    }
    QVector<uchar> lut;
    buildLut(palette, used, lut);

    const int width = frame.width();
    const int height = frame.height();
    QVector<uchar> indices(width * height);
    mapFrame(frame, aConfig.transparent, alpha, palette, lut, aConfig.dither, indices.data(),
             width);

    QImage out(frame.size(), QImage::Format_ARGB32);
    for (int y = 0; y < height; ++y) {
        auto* line = reinterpret_cast<QRgb*>(out.scanLine(y));
        for (int x = 0; x < width; ++x) {
            const uchar index = indices.at(y * width + x);
            const quint32 color = palette.at(index);
            // mapFrame writes index 0 for a transparent source pixel; the palette
            // carries that entry as fully transparent, so the preview keeps the
            // checker visible exactly where the file will.
            const int a = (aConfig.transparent && alpha && index == 0) ? 0 : 255;
            line[x] = qRgba(int((color >> 16) & 0xFF), int((color >> 8) & 0xFF),
                            int(color & 0xFF), a);
        }
    }
    return out;
}

} // namespace media
