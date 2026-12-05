#include <algorithm>
#include <array>
#include <cstring>
#include <limits>
#include <memory>
#include <span>
#include <string>
#include <vector>

#include <QByteArray>
#include <QFile>
#include <QImage>
#include <QString>

#include "psd/psd.h"

#include "img/PsdImport.h"

namespace img {

namespace {

// The Parse::memoryBudget this importer asks psd-core for.
//
// psd-core's default (1 GiB) is a LIBRARY default, not this application's
// policy: AnimeEffects materialises the whole document (every layer's decoded
// channels, then every layer's texture), and the previous reader had no bound at
// all, so a 15000 x 15000 layered document - a real project size here - would
// start failing at the default. The application's own memory guard
// (ae_memory_cap: 12 GiB by default) is the limit that is meant to apply, so the
// reader is given room below it. A file over this bound fails with a clear
// psd-core status instead of dying in the allocator.
constexpr std::uint64_t kImportMemoryBudget = 8ULL * 1024ULL * 1024ULL * 1024ULL;

// MacRoman bytes 0x80..0xFF, the table psd-core decodes a PSD Pascal name with
// (Python's mac_roman codec). Layer names are stored as MacRoman; the importer's
// display path is not, it is a Shift-JIS heuristic over the RAW BYTES (see
// img::Util::TextFilter), so the exact bytes have to come back out of the
// decoded UTF-8. The mapping is a bijection, which is what makes that exact.
constexpr char32_t kMacRomanHigh[128] = {
    0x00C4, 0x00C5, 0x00C7, 0x00C9, 0x00D1, 0x00D6, 0x00DC, 0x00E1, 0x00E0, 0x00E2, 0x00E4, 0x00E3, 0x00E5,
    0x00E7, 0x00E9, 0x00E8, 0x00EA, 0x00EB, 0x00ED, 0x00EC, 0x00EE, 0x00EF, 0x00F1, 0x00F3, 0x00F2, 0x00F4,
    0x00F6, 0x00F5, 0x00FA, 0x00F9, 0x00FB, 0x00FC, 0x2020, 0x00B0, 0x00A2, 0x00A3, 0x00A7, 0x2022, 0x00B6,
    0x00DF, 0x00AE, 0x00A9, 0x2122, 0x00B4, 0x00A8, 0x2260, 0x00C6, 0x00D8, 0x221E, 0x00B1, 0x2264, 0x2265,
    0x00A5, 0x00B5, 0x2202, 0x2211, 0x220F, 0x03C0, 0x222B, 0x00AA, 0x00BA, 0x03A9, 0x00E6, 0x00F8, 0x00BF,
    0x00A1, 0x00AC, 0x221A, 0x0192, 0x2248, 0x2206, 0x00AB, 0x00BB, 0x2026, 0x00A0, 0x00C0, 0x00C3, 0x00D5,
    0x0152, 0x0153, 0x2013, 0x2014, 0x201C, 0x201D, 0x2018, 0x2019, 0x00F7, 0x25CA, 0x00FF, 0x0178, 0x2044,
    0x20AC, 0x2039, 0x203A, 0xFB01, 0xFB02, 0x2021, 0x00B7, 0x201A, 0x201E, 0x2030, 0x00C2, 0x00CA, 0x00C1,
    0x00CB, 0x00C8, 0x00CD, 0x00CE, 0x00CF, 0x00CC, 0x00D3, 0x00D4, 0xF8FF, 0x00D2, 0x00DA, 0x00DB, 0x00D9,
    0x0131, 0x02C6, 0x02DC, 0x00AF, 0x02D8, 0x02D9, 0x02DA, 0x00B8, 0x02DD, 0x02DB, 0x02C7,
};

// The inverse of kMacRomanHigh, built once. A code point the table does not hold
// cannot occur in a name psd-core produced from MacRoman - the '?' below is a
// last resort, not a path this importer takes.
QByteArray macRomanEncode(const std::string& aUtf8) {
    static const std::array<int, 0x2200> reverse = [] {
        std::array<int, 0x2200> table{};
        table.fill(-1);
        for (int i = 0; i < 128; ++i) {
            const auto code = static_cast<size_t>(kMacRomanHigh[i]);
            if (code < table.size() && table[code] < 0)
                table[code] = i;
        }
        return table;
    }();

    QByteArray bytes;
    bytes.reserve(int(aUtf8.size()));
    // Decode UTF-8, then map each code point back to its byte.
    const auto* text = reinterpret_cast<const unsigned char*>(aUtf8.data());
    const size_t size = aUtf8.size();
    size_t i = 0;
    while (i < size) {
        char32_t code = text[i];
        size_t length = 1;
        if (code >= 0xF0) {
            length = 4;
            code = char32_t((text[i] & 0x07) << 18);
            for (size_t k = 1; k < length && i + k < size; ++k)
                code = char32_t((code << 6) | (text[i + k] & 0x3F));
        } else if (code >= 0xE0) {
            length = 3;
            code = char32_t((text[i] & 0x0F) << 12);
            for (size_t k = 1; k < length && i + k < size; ++k)
                code = char32_t((code << 6) | (text[i + k] & 0x3F));
        } else if (code >= 0xC0) {
            length = 2;
            code = char32_t((text[i] & 0x1F) << 6);
            for (size_t k = 1; k < length && i + k < size; ++k)
                code = char32_t((code << 6) | (text[i + k] & 0x3F));
        }
        i += std::min(length, size - i);
        if (code < 0x80) {
            bytes.append(char(code));
        } else {
            const int mapped = code < reverse.size() ? reverse[code] : -1;
            bytes.append(char(mapped < 0 ? '?' : (0x80 + mapped)));
        }
    }
    return bytes;
}

// A "luni" block as text: UTF-16BE with a leading code-unit count. Writers differ
// on whether the trailing null is counted, so the nulls are dropped either way
// rather than trusted from the count; a count that claims more than the block
// holds is capped (the same rule the previous reader applied).
QString decodeUnicodeName(const std::byte* aData, size_t aSize) {
    if (aSize < 4)
        return QString();
    const auto* raw = reinterpret_cast<const unsigned char*>(aData);
    const uint32 charCount = (uint32(raw[0]) << 24) | (uint32(raw[1]) << 16) | (uint32(raw[2]) << 8) | uint32(raw[3]);
    const auto available = (aSize - 4) / 2;
    const size_t unitCount = std::min<size_t>(charCount, available);
    // The units are swapped by hand: QString::fromUtf16 reads the host's order.
    std::vector<char16_t> units(unitCount);
    for (size_t i = 0; i < unitCount; ++i) {
        units[i] = char16_t((uint16(raw[4 + i * 2]) << 8) | uint16(raw[5 + i * 2]));
    }
    QString name = QString::fromUtf16(units.data(), qsizetype(units.size()));
    while (!name.isEmpty() && name.at(name.size() - 1).isNull()) {
        name.chop(1);
    }
    return name;
}

const std::vector<std::byte>* findTag(const psd::AdditionalInfo* aInfo, size_t aCount, const char* aKey) {
    for (size_t i = 0; i < aCount; ++i) {
        const psd::AdditionalInfo& info = aInfo[i];
        if (std::memcmp(info.key.data(), aKey, 4) == 0)
            return &info.data;
    }
    return nullptr;
}

QString identityOf(const psd::Layer& aLayer) {
    const std::vector<std::byte>* block =
        findTag(aLayer.additionalInfo.data(), aLayer.additionalInfo.size(), "lyid");
    if (block == nullptr || block->size() < 4)
        return QString();
    // Photoshop's stable id, read as the unsigned 32-bit value it is written as
    // (the previous reader read a uint32; psd-core carries it as an int32, which
    // would print the top half negative).
    const auto* raw = reinterpret_cast<const unsigned char*>(block->data());
    const uint32 id = (uint32(raw[0]) << 24) | (uint32(raw[1]) << 16) | (uint32(raw[2]) << 8) | uint32(raw[3]);
    return QString::number(id);
}

bool hasCspTsly(const psd::Layer& aLayer) {
    // CSP writes "tsly" with a 4-byte value of 0 for its Add (Glow) / Glow Dodge
    // variants, which reuse the plain "lddg"/"div " keys. Adobe never writes it.
    const std::vector<std::byte>* block =
        findTag(aLayer.additionalInfo.data(), aLayer.additionalInfo.size(), "tsly");
    return block != nullptr && block->size() >= 4 && std::to_integer<uint8>((*block)[0]) == 0 &&
           std::to_integer<uint8>((*block)[1]) == 0 && std::to_integer<uint8>((*block)[2]) == 0 &&
           std::to_integer<uint8>((*block)[3]) == 0;
}

bool hasRgbPlanes(const std::vector<psd::Channel>& aChannels) {
    bool red = false;
    bool green = false;
    bool blue = false;
    for (const psd::Channel& channel : aChannels) {
        if (channel.id == 0)
            red = true;
        else if (channel.id == 1)
            green = true;
        else if (channel.id == 2)
            blue = true;
    }
    return red && green && blue;
}

const psd::Channel* findChannel(const std::vector<psd::Channel>& aChannels, int16_t aId) {
    for (const psd::Channel& channel : aChannels) {
        if (channel.id == aId)
            return &channel;
    }
    return nullptr;
}

// The importer's interleave: R, G, B and the transparency plane, each sample a
// byte at depth 8; a plane the record does not carry is filled with 255 (the
// behaviour the previous reader had, which is why a layer with only an alpha
// still reads as an opaque colour layer). A channel psd-core could not decode
// makes the layer undecodable, which the caller reports as no image at all.
bool interleaveRgba(
    const std::vector<psd::Channel>& aChannels, const QRect& aRect, std::vector<uint8>& aOut
) {
    if (aRect.width() <= 0 || aRect.height() <= 0)
        return false;
    const psd::Channel* planes[4] = {
        findChannel(aChannels, 0), findChannel(aChannels, 1), findChannel(aChannels, 2), findChannel(aChannels, -1)
    };
    for (const psd::Channel* plane : planes) {
        if (plane != nullptr && !plane->data)
            return false;
    }
    if (!planes[0] || !planes[1] || !planes[2])
        return false;

    const size_t width = size_t(aRect.width());
    const size_t height = size_t(aRect.height());
    std::vector<uint8> out(width * height * 4);
    for (int i = 0; i < 4; ++i) {
        const psd::Channel* plane = planes[i];
        if (plane == nullptr) {
            for (size_t p = 0; p < width * height; ++p)
                out[p * 4 + size_t(i)] = 0xff;
            continue;
        }
        const psd::ChannelData& data = *plane->data;
        if (data.depth != 8 || data.width != width || data.height != height)
            return false;
        for (size_t y = 0; y < height; ++y) {
            const std::span<const std::byte> row = data.row(uint32_t(y));
            for (size_t x = 0; x < width; ++x) {
                out[(y * width + x) * 4 + size_t(i)] = std::to_integer<uint8>(row[x]);
            }
        }
    }
    aOut = std::move(out);
    return true;
}

// The `-2` channel over the mask record's own rect, at depth 8. Returns a null
// image when there is nothing to decode; the importer counts that, it does not
// fail the file.
QImage decodeMaskField(const psd::Layer& aLayer) {
    if (!aLayer.mask)
        return QImage();
    const psd::Channel* plane = findChannel(aLayer.channels, -2);
    if (plane == nullptr || !plane->data)
        return QImage();
    const psd::ChannelData& data = *plane->data;
    if (data.depth != 8 || data.width == 0 || data.height == 0)
        return QImage();
    const int width = int(data.width);
    const int height = int(data.height);
    QImage field(width, height, QImage::Format_Grayscale8);
    if (field.isNull())
        return QImage();
    for (int y = 0; y < height; ++y) {
        std::memcpy(field.scanLine(y), data.row(uint32_t(y)).data(), size_t(width));
    }
    return field;
}

QRect toRect(const psd::Rect& aRect) {
    return QRect(aRect.left, aRect.top, aRect.width(), aRect.height());
}

std::unique_ptr<PsdMaskRecord> makeMask(const psd::Layer& aLayer) {
    if (!aLayer.mask)
        return nullptr;
    auto mask = std::make_unique<PsdMaskRecord>();
    mask->rect = toRect(aLayer.mask->rect);
    mask->flags = aLayer.mask->flags;
    mask->defaultColor = aLayer.mask->defaultColor;
    mask->hasReal = aLayer.mask->hasReal;
    mask->field = decodeMaskField(aLayer);
    return mask;
}

// The fields every record shares, whether it came from a Layer or from a group's
// opening bounding record (psd-core keeps the latter in GroupSection).
void fillCommonFields(PsdLayerRecord& aRecord, const psd::Layer& aLayer) {
    aRecord.rect = toRect(aLayer.rect);
    aRecord.rawName = macRomanEncode(aLayer.name);
    aRecord.identity = identityOf(aLayer);
    if (const std::vector<std::byte>* luni = findTag(
            aLayer.additionalInfo.data(), aLayer.additionalInfo.size(), "luni"
        )) {
        aRecord.unicodeName = decodeUnicodeName(luni->data(), luni->size());
    } else {
        aRecord.unicodeName.clear();
    }
    aRecord.blendMode = psd::fourccToString(aLayer.blendMode);
    aRecord.cspTsly = hasCspTsly(aLayer);
    aRecord.opacity = aLayer.opacity;
    aRecord.clipping = aLayer.clipping;
    aRecord.flags = aLayer.flags;
    aRecord.tagKeys.clear();
    for (const psd::AdditionalInfo& info : aLayer.additionalInfo)
        aRecord.tagKeys.push_back(std::string(info.key.data(), 4));
    aRecord.mask = makeMask(aLayer);
}

// A group's opening bounding record in the shape fillCommonFields reads. It is a
// copy of the model's own fields, because the walk treats that record exactly
// like any other: it decodes the record's mask, and its name feeds the text
// filter along with every other record's.
psd::Layer asLayer(const psd::GroupSection& aSection) {
    psd::Layer layer;
    layer.rect = aSection.rect;
    layer.name = aSection.name;
    layer.unicodeName = aSection.unicodeName;
    layer.channels = aSection.channels;
    layer.mask = aSection.mask;
    layer.blendMode = aSection.blendMode;
    layer.opacity = aSection.opacity;
    layer.fillOpacity = aSection.fillOpacity;
    layer.clipping = aSection.clipping;
    layer.flags = aSection.flags;
    layer.additionalInfo = aSection.additionalInfo;
    return layer;
}

std::shared_ptr<const PsdLayerPixels> makePixels(const psd::Layer& aLayer, bool aDecodesPixels, bool aHasRgb) {
    if (!aDecodesPixels || !aHasRgb)
        return nullptr;
    const QRect rect = toRect(aLayer.rect);
    auto pixels = std::make_shared<PsdLayerPixels>();
    if (!interleaveRgba(aLayer.channels, rect, pixels->rgba))
        return nullptr;
    pixels->rect = rect;
    return pixels;
}

std::shared_ptr<const PsdComposite> makeComposite(const psd::Document& aDocument, bool aDecodesPixels) {
    if (!aDecodesPixels)
        return nullptr;
    if (!aDocument.composite)
        return nullptr;
    const auto& image = *aDocument.composite;
    if (image.channels.empty())
        return nullptr;

    const QRect rect(0, 0, int(aDocument.header.width), int(aDocument.header.height));
    std::vector<uint8> rgba;
    if (!interleaveRgba(image.channels, rect, rgba))
        return nullptr;

    auto composite = std::make_shared<PsdComposite>();
    composite->size = rect.size();
    composite->hasTransparency = aDocument.mergedTransparency;
    // The transparency plane is only part of the interleave when the document
    // declares one - the caller drops it otherwise (a flattened RGB file's dummy
    // zero alpha would blank the content) - so the matte is conditional on the
    // same flag, exactly as before.
    if (aDocument.mergedTransparency) {
        const psd::Channel* alpha = image.find(-1);
        if (alpha != nullptr && alpha->data && alpha->data->depth == 8) {
            // The white matte the previous reader applied, to all four planes
            // including alpha (see PsdComposite::rgba).
            const auto width = uint32_t(rect.width());
            for (uint32_t y = 0; y < uint32_t(rect.height()); ++y) {
                for (uint32_t x = 0; x < width; ++x) {
                    const uint32_t a = alpha->data->sample8(x, y);
                    const size_t p = (size_t(y) * size_t(width) + size_t(x)) * 4;
                    for (size_t i = 0; i < 4; ++i) {
                        const uint32 merged = (uint32(rgba[p + i]) * a + 255u * (255u - a)) / 255u;
                        rgba[p + i] = uint8(merged & 0xffu);
                    }
                }
            }
        }
    }
    composite->rgba = std::move(rgba);
    return composite;
}

// FILE order, which is what the walk consumes: the importer iterates this list
// BACKWARDS, so a group must appear here as the file stores it - bounding
// record, children, then the group's own section-divider record. psd-core hands
// back the nested form (the group's closing record carrying `groupSection` for
// the bounding one), so the flat list is rebuilt in the serialized order. A
// list emitted in nested order instead pops the tree before it opens it: the
// bounding record lands first in the reversed walk.
void appendRecords(
    const std::vector<psd::Layer>& aLayers, bool aDecodesPixels, std::vector<PsdLayerRecord>& aOut
) {
    for (const psd::Layer& layer : aLayers) {
        if (layer.kind == psd::LayerKind::Group) {
            // The bounding record, which the walk pops the folder on. Its own
            // fields are only ever read for the log and the mask count.
            PsdLayerRecord end;
            end.entry = PsdLayerRecord::Entry_GroupEnd;
            if (layer.groupSection) {
                fillCommonFields(end, asLayer(*layer.groupSection));
            }
            aOut.push_back(std::move(end));

            appendRecords(layer.children, aDecodesPixels, aOut);

            PsdLayerRecord folder;
            folder.entry = PsdLayerRecord::Entry_Folder;
            fillCommonFields(folder, layer);
            folder.hasRgbChannels = hasRgbPlanes(layer.channels);
            aOut.push_back(std::move(folder));
            continue;
        }

        PsdLayerRecord record;
        record.entry = PsdLayerRecord::Entry_Layer;
        fillCommonFields(record, layer);
        record.hasRgbChannels = hasRgbPlanes(layer.channels);
        record.pixels = makePixels(layer, aDecodesPixels, record.hasRgbChannels);
        aOut.push_back(std::move(record));
    }
}

} // namespace

const char* psdColorModeName(int aMode) {
    switch (aMode) {
    case PsdColorMode_Bitmap:
        return "Bitmap";
    case PsdColorMode_Grayscale:
        return "Grayscale";
    case PsdColorMode_Indexed:
        return "Indexed";
    case PsdColorMode_RGB:
        return "RGB";
    case PsdColorMode_CMYK:
        return "CMYK";
    case PsdColorMode_Multichannel:
        return "Multichannel";
    case PsdColorMode_Duotone:
        return "Duotone";
    case PsdColorMode_Lab:
        return "Lab";
    default:
        break;
    }
    return "Unknown";
}

std::shared_ptr<PsdDocument> readPsd(const QByteArray& aBytes, QString* aError) {
    psd::ReadOptions options;
    options.memoryBudget = kImportMemoryBudget;
    auto result = psd::read(
        std::span<const std::byte>(
            reinterpret_cast<const std::byte*>(aBytes.constData()), size_t(aBytes.size())
        ),
        options
    );
    if (!result) {
        if (aError) {
            *aError = QStringLiteral("error(%1) %2")
                          .arg(int(result.status().code))
                          .arg(QString::fromStdString(result.status().message));
        }
        return nullptr;
    }

    const psd::Document& document = result.value();
    auto parsed = std::make_shared<PsdDocument>();
    parsed->version = document.header.version;
    parsed->depth = document.header.depth;
    parsed->mode = document.header.colorMode;
    parsed->headerChannels = document.header.channels;
    parsed->canvasWidth = document.header.width;
    parsed->canvasHeight = document.header.height;
    // Only an 8-bit RGB document becomes pixels. The importer refuses the other
    // modes and depths by name right after this call (an RGBA8 texture is the only
    // thing the renderer produces), and the layer interleave below is the RGB
    // mapping: a CMYK plane 1 is not green, so building "pixels" for it would be a
    // lie that nothing may draw. The previous reader refused them at the same
    // point (PSDUtil::makeInterleavedImage returned a failure for any other mode
    // or depth), so the record structure is still parsed for the relink path.
    const bool decodesPixels =
        document.header.mode() == psd::ColorMode::RGB && document.header.depth == 8;
    parsed->composite = makeComposite(document, decodesPixels);

    appendRecords(document.layers, decodesPixels, parsed->layers);

    // The Shift-JIS heuristic scores the whole name set, so the raw names are
    // joined in the file order the reader has always walked them.
    for (const PsdLayerRecord& record : parsed->layers) {
        parsed->joinedRawNames.append(record.rawName.constData(), size_t(record.rawName.size()));
        parsed->joinedRawNames.append(" ");
    }
    return parsed;
}

std::shared_ptr<PsdDocument> readPsd(const QString& aFilePath, QString* aError) {
    QFile file(aFilePath);
    if (!file.open(QFile::ReadOnly)) {
        if (aError)
            *aError = QStringLiteral("error(1) cannot open the file");
        return nullptr;
    }
    const QByteArray bytes = file.readAll();
    if (bytes.isEmpty() && file.error() != QFileDevice::NoError) {
        if (aError)
            *aError = QStringLiteral("error(1) cannot read the file");
        return nullptr;
    }
    return readPsd(bytes, aError);
}

// ---------------------------------------------------------------------------
// Record classifiers
// ---------------------------------------------------------------------------

bool psdHasTag(const PsdLayerRecord& aRecord, const char* aKey) {
    for (const std::string& key : aRecord.tagKeys) {
        if (key.size() == 4 && std::memcmp(key.data(), aKey, 4) == 0)
            return true;
    }
    return false;
}

PsdUnsupportedLayer psdUnsupportedLayerKind(const PsdLayerRecord& aRecord) {
    if (psdHasTag(aRecord, "TySh"))
        return PsdUnsupportedLayer_Text;
    if (psdHasTag(aRecord, "SoLd") || psdHasTag(aRecord, "PlLd"))
        return PsdUnsupportedLayer_SmartObject;

    // A fill layer is only a loss when there are no pixels to fall back on. A
    // writer that flattened one into RGB planes imported correctly, so it must not
    // be warned about.
    if (!aRecord.hasRgbChannels) {
        if (psdHasTag(aRecord, "SoCo"))
            return PsdUnsupportedLayer_SolidFill;
        if (psdHasTag(aRecord, "GdFl"))
            return PsdUnsupportedLayer_GradientFill;
        if (psdHasTag(aRecord, "PtFl"))
            return PsdUnsupportedLayer_PatternFill;
    }

    // The adjustment kinds Photoshop stores per layer. Checked even when RGB
    // planes are listed: an adjustment layer's rect is zero, so any planes it
    // carries are empty, and the layer still renders as nothing.
    static const char* const kAdjustmentKeys[] = {
        "brit", "levl", "curv", "hue2", "blnc", "vibA", "phfl",
        "grdm", "mixr", "nvrt", "thrs", "post", "expA",
    };
    for (const char* key : kAdjustmentKeys) {
        if (psdHasTag(aRecord, key))
            return PsdUnsupportedLayer_Adjustment;
    }

    if (!aRecord.hasRgbChannels) {
        // A plain layer with no colour planes: a mask-only remnant, or a writer
        // that dropped the pixels. Either way the renderer cannot draw it.
        return PsdUnsupportedLayer_NoImageData;
    }

    return PsdUnsupportedLayer_None;
}

const char* psdUnsupportedLayerName(PsdUnsupportedLayer aKind) {
    switch (aKind) {
    case PsdUnsupportedLayer_SolidFill:
        return "solid fill";
    case PsdUnsupportedLayer_GradientFill:
        return "gradient fill";
    case PsdUnsupportedLayer_PatternFill:
        return "pattern fill";
    case PsdUnsupportedLayer_Adjustment:
        return "adjustment";
    case PsdUnsupportedLayer_Text:
        return "text";
    case PsdUnsupportedLayer_SmartObject:
        return "smart object";
    case PsdUnsupportedLayer_NoImageData:
        return "no image data";
    case PsdUnsupportedLayer_None:
        break;
    }
    return "unknown";
}

bool psdUnsupportedLayerKeepsRaster(PsdUnsupportedLayer aKind) {
    return aKind == PsdUnsupportedLayer_Text || aKind == PsdUnsupportedLayer_SmartObject;
}

} // namespace img
