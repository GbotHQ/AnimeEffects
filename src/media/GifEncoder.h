#ifndef ANIMEEFFECTS_SRC_MEDIA_GIFENCODER_H
#define ANIMEEFFECTS_SRC_MEDIA_GIFENCODER_H

#include <QImage>
#include <QList>
#include <QString>

// In-process GIF encoder over the linked libav* (avcodec 'gif' encoder + the
// gif muxer). Replaces the legacy 2-pass ffmpeg CLI palettegen/paletteuse
// subprocess. It builds an adaptive palette by median cut, maps each frame to
// pal8 with an optional dither, and encodes + muxes a .gif in one pass.
//
// The colour table is a CHOICE (see PaletteMode): Global (median cut over all
// frames, the GIMP/palettegen shape; stable colours and smaller files) or Local
// (a median-cut table per frame, the Aseprite/ScreenToGif shape; each frame keeps
// its own colours at the cost of size and a jump where the table changes). The
// linked libavcodec GIF encoder writes a real Local Colour Table when the pal8
// frame's palette differs from the global one, so local mode needs no custom
// muxer.
//
// GL-free and QCoreApplication-free, so it is unit-testable headless.
namespace media {

class GifEncoder {
public:
    // What happens between the 8-bit palette and the source pixels. The palette
    // is the limit; dithering is how a professional GIF hides it:
    //   Diffusion  error diffusion (Floyd-Steinberg). FFmpeg's paletteuse defaults
    //              to an error-diffusion kernel (sierra2_4a); Photoshop calls its
    //              equivalent "Diffusion". Best for gradients and photographic art.
    //   Ordered    a deterministic 8x8 Bayer pattern. GIMP documents positioned
    //              dithering as well suited to animations because the pattern does
    //              not shimmer between frames.
    //   None       nearest colour. Smallest files, visible banding on gradients.
    enum class DitherMode { None, Diffusion, Ordered };

    // Where the colour table lives. GLOBAL is one table for the animation (GIMP,
    // FFmpeg palettegen's default): stable colours and better compression.
    // LOCAL gives every frame its own table and, for an opaque animation, writes
    // only the CHANGED RECTANGLE of each frame with that rectangle's table - the
    // Aseprite RGB-sprites path and ScreenToGif's per-frame mode. A moving
    // subject over a static background therefore costs its own small table and
    // the changed pixels, not a full-frame table per frame.
    //
    // A TRANSPARENT animation, or a user-supplied palette (one table by
    // definition), keeps the full-frame path: a GIF cannot erase a pixel by
    // drawing transparency over it, so a delta rectangle would leave trails.
    enum class PaletteMode { Global, Local };

    struct Config {
        QString outputPath;
        int fps = 15;           // frame delay is 100/fps centiseconds
        bool transparent = false;
        int loop = 0;           // 0 = infinite; -1 = no loop
        DitherMode dither = DitherMode::Diffusion;
        PaletteMode paletteMode = PaletteMode::Global;
        // Local mode writes each frame's changed rectangle (Aseprite/ScreenToGif).
        // False keeps the full-frame table every frame; it exists as the
        // comparison control for the size measurement and for callers that need
        // byte-for-byte old output.
        bool localChangedRects = true;
        // How many palette entries may be used, ignoring any supplied palette's
        // extras. A GIF has no CRF, so this is the only QUALITY knob it has: the
        // fit-to-cap loop reduces it to quantise harder before it starts throwing
        // away resolution or frames.
        int maxColours = 256;
        QString palettePath;    // optional: a PNG whose pixels ARE the 256-color
                                // palette (the ffmpeg paletteuse convention).
                                // Empty = build an adaptive palette from frames.
    };

    GifEncoder() = default;
    ~GifEncoder() = default;

    bool encode(const QList<QImage>& aFrames, const Config& aConfig, QString* aError = nullptr);
    QString error() const { return mError; }

    // One frame through the SAME palette build and dither the file will use:
    // Global builds the palette from aFrames (the export's animation), Local from
    // this frame alone, and a user palette from its PNG. The settings page's
    // preview calls this so a GIF's banding and dithering are visible before the
    // export - otherwise the strip shows colours the file cannot contain.
    //
    // A Global palette here comes from the frames the caller passes (the preview's
    // samples), not from every frame of a long animation; the caller states that.
    static QImage previewFrame(const QList<QImage>& aFrames, int aIndex, const Config& aConfig);

private:
    // The changed-rectangle Local path: a hand-written GIF muxer around
    // libavcodec's pal8/LZW packets (see the .cpp for why the shared muxer
    // cannot express a per-frame rectangle).
    bool encodeLocalRects(const QList<QImage>& aFrames, const Config& aConfig, QString* aError);
    QString mError;
};

} // namespace media

#endif
