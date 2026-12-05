#ifndef IMG_PSDIMPORT_H
#define IMG_PSDIMPORT_H

#include <QByteArray>
#include <QImage>
#include <QRect>
#include <QSize>
#include <QString>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "XC.h"

// The importer's view of a PSD/PSB file, built from psd-core (the shared reader).
//
// WHY A SECOND MODEL AT ALL: psd-core owns the FORMAT (rects, blend fourccs,
// channels, masks, unknown blocks, round-trip fidelity). What AnimeEffects needs
// is a DOCUMENT: the flat record list this application walks to build its object
// tree, the decoded RGBA8 pixels its renderer can texture, and the handful of
// Photoshop-specific blocks its layer kinds and its CSP blend modes are read
// from. This type is that document, and it is the only thing the loader sees;
// psd-core's headers stay out of the img library's interface.
//
// The record list is FLAT and in FILE order (bottom-to-top, a group opened by its
// bounding record and closed by its section-divider record), because that is the
// shape ctrl::ImageFileLoader already walks - it iterates the list BACKWARDS so
// the topmost layer becomes the first child, and its children are in top-to-
// bottom order with a decreasing depth. Handing it psd-core's nested tree
// instead would have meant rewriting that walk and the depth rule with it; a
// flat list keeps the one behaviour (and the one set of goldens) that matters.

namespace img {

enum PsdColorModeId : uint16 {
    PsdColorMode_Bitmap = 0,
    PsdColorMode_Grayscale = 1,
    PsdColorMode_Indexed = 2,
    PsdColorMode_RGB = 3,
    PsdColorMode_CMYK = 4,
    PsdColorMode_Multichannel = 7,
    PsdColorMode_Duotone = 8,
    PsdColorMode_Lab = 9,
};

/// The colour mode's name, as the importer's messages spell it.
const char* psdColorModeName(int aMode);

/// One layer record's decoded colour planes: straight (not premultiplied) RGBA8,
/// exactly rect.width() * rect.height() texels in row order.
struct PsdLayerPixels {
    QRect rect;
    std::vector<uint8> rgba;
};

/// A layer mask record. The field is the `-2` (user mask) channel, one byte per
/// texel of the record's own rect; it is EMPTY when the channel is absent or the
/// document's depth is not 8 -- the importer counts what it could not apply
/// instead of refusing the file, which is what it has always done.
struct PsdMaskRecord {
    QRect rect;
    uint8 flags = 0;
    uint8 defaultColor = 0;
    bool hasReal = false;
    QImage field;
};

/// One record of the layer list.
struct PsdLayerRecord {
    enum EntryType {
        Entry_Layer,    ///< a pixel layer (or a fill/adjustment/smart object's record)
        Entry_Folder,   ///< a group's lsct/lsdk section-divider record: the group's own fields
        Entry_GroupEnd, ///< a group's bounding record: the walk pops the folder on it
    };

    EntryType entry = Entry_Layer;
    QRect rect;

    /// The Pascal name bytes as the file stores them. The importer runs its
    /// Shift-JIS heuristic over exactly these bytes (img::Util::TextFilter), so
    /// the bytes psd-core decoded as MacRoman are restored; a name is displayed
    /// the same way whether the front end is the old reader or psd-core.
    QByteArray rawName;
    /// Photoshop's stable layer id ("lyid") in decimal, or empty. It is the
    /// identity a reimport matches a layer by (see ResourceData::identityId).
    QString identity;
    /// The Unicode layer name ("luni"), empty when the file carries none. Only
    /// the identity uses it: the DISPLAY name stays the Pascal field, which is
    /// what this importer has always shown.
    QString unicodeName;

    std::string blendMode{"norm"}; ///< four-character blend key
    bool cspTsly = false;          ///< CSP's "tsly" flag (Glow Dodge / Add (Glow))
    uint8 opacity = 255;
    uint8 clipping = 0;
    uint8 flags = 0;

    bool isVisible() const { return (flags & 0x02) == 0; }

    /// Whether the record carries red, green and blue planes. A fill or
    /// adjustment layer has none: its appearance is parameters, not pixels.
    bool hasRgbChannels = false;
    /// The additional-info 4CCs the record carries, which is how the unsupported
    /// layer kinds are recognised (see psdUnsupportedLayerKind).
    std::vector<std::string> tagKeys;

    std::unique_ptr<PsdMaskRecord> mask;
    /// Null when the record has no colour planes to decode (a fill/adjustment
    /// layer) - never "decoding failed", which would be a broken file.
    std::shared_ptr<const PsdLayerPixels> pixels;
};

/// The merged image (the flattened composite), already interleaved.
struct PsdComposite {
    QSize size;
    bool hasTransparency = false;
    /// RGBA8 at `size`. When the file declares transparency this is the previous
    /// reader's white matte: colour = (colour * a + 255 * (255 - a)) / 255,
    /// applied to the ALPHA plane as well. That is not a tidy rule - it is the
    /// one this importer shipped, and a flattened file reimported into a
    /// different answer is exactly the regression the parity harness exists to
    /// catch.
    std::vector<uint8> rgba;
};

/// A parsed PSD, as the importer consumes it.
class PsdDocument {
public:
    uint16 version = 1;
    uint16 depth = 8;
    uint16 mode = PsdColorMode_RGB;
    uint32 headerChannels = 0;
    uint32 canvasWidth = 0;
    uint32 canvasHeight = 0;

    /// The layer records, flattened, in FILE order.
    std::vector<PsdLayerRecord> layers;
    /// The merged image, decoded at the header's size.
    std::shared_ptr<const PsdComposite> composite;

    /// Every record's raw name joined by a space, which is the text the Shift-JIS
    /// heuristic scores (img::Util::isShiftJisCode works on the whole name set,
    /// not per name).
    std::string joinedRawNames;

    QSize canvasSize() const { return QSize(int(canvasWidth), int(canvasHeight)); }
};

/// Parse a PSD/PSB file from memory or from disk. On failure the document is null
/// and `aError` holds the status text the importer reports ("error(<code>) ...").
std::shared_ptr<PsdDocument> readPsd(const QByteArray& aBytes, QString* aError);
std::shared_ptr<PsdDocument> readPsd(const QString& aFilePath, QString* aError);

// ---------------------------------------------------------------------------
// The record classifiers the importer and the relink path share. They read the
// additional-info keys Photoshop writes, so both paths name a layer's kind the
// same way (a "solid fill" on import is not an "adjustment" on relink).
// ---------------------------------------------------------------------------

enum PsdUnsupportedLayer {
    PsdUnsupportedLayer_None = 0,
    PsdUnsupportedLayer_SolidFill,    // "SoCo"
    PsdUnsupportedLayer_GradientFill, // "GdFl"
    PsdUnsupportedLayer_PatternFill,  // "PtFl"
    PsdUnsupportedLayer_Adjustment,   // brit/levl/curv/hue2/blnc/vibA/phfl/grdm/mixr/nvrt/thrs/post/expA
    PsdUnsupportedLayer_Text,         // "TySh"
    PsdUnsupportedLayer_SmartObject,  // "SoLd"/"PlLd"
    PsdUnsupportedLayer_NoImageData,  // no RGB planes and no kind key we know
};

/// Whether the record carries one of the additional-info keys.
bool psdHasTag(const PsdLayerRecord& aRecord, const char* aKey);

PsdUnsupportedLayer psdUnsupportedLayerKind(const PsdLayerRecord& aRecord);

/// The kind in words, shared by every message that reports one.
const char* psdUnsupportedLayerName(PsdUnsupportedLayer aKind);

/// Whether the kind's pixels survive as a flattened raster (text and smart
/// objects do; a fill or adjustment layer has nothing to draw).
bool psdUnsupportedLayerKeepsRaster(PsdUnsupportedLayer aKind);

} // namespace img

#endif // IMG_PSDIMPORT_H
