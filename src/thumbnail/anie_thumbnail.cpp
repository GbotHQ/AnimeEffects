#include "anie_thumbnail.h"

#include <cstring>

namespace anie {
namespace {

std::uint32_t ReadU32(const std::uint8_t* aData) {
    return std::uint32_t(aData[0]) | (std::uint32_t(aData[1]) << 8) |
           (std::uint32_t(aData[2]) << 16) | (std::uint32_t(aData[3]) << 24);
}

bool ReadExact(
    const ThumbnailReadAt& aReadAt,
    std::uint64_t aOffset,
    std::uint8_t* aDst,
    std::size_t aCount,
    std::uint64_t aFileSize
) {
    if (aOffset > aFileSize || aCount > aFileSize - aOffset)
        return false;
    if (aCount == 0)
        return true;
    return aReadAt && aReadAt(aOffset, aDst, aCount);
}

std::uint32_t ReadBe32(const std::uint8_t* aData) {
    return (std::uint32_t(aData[0]) << 24) | (std::uint32_t(aData[1]) << 16) |
           (std::uint32_t(aData[2]) << 8) | std::uint32_t(aData[3]);
}

// Checks the PNG chunk framing (signature, IHDR first, an IEND that ends the
// payload) and that the IHDR dimensions match the block header. WIC does the
// real decode; this keeps a truncated or mislabeled payload out of it.
bool ValidPng(
    const std::uint8_t* aData,
    std::size_t aSize,
    std::uint32_t aExpectedWidth,
    std::uint32_t aExpectedHeight
) {
    static const std::uint8_t kSignature[8] = {0x89, 0x50, 0x4e, 0x47, 0x0d, 0x0a, 0x1a, 0x0a};
    if (!aData || aSize < sizeof(kSignature) + 25u ||
        std::memcmp(aData, kSignature, sizeof(kSignature)) != 0) {
        return false;
    }
    std::size_t offset = sizeof(kSignature);
    bool first = true;
    while (offset + 12u <= aSize) {
        const std::uint32_t chunkLength = ReadBe32(aData + offset);
        if (chunkLength > aSize - offset - 12u)
            return false;
        const bool iend = std::memcmp(aData + offset + 4, "IEND", 4) == 0;
        if (first) {
            if (chunkLength != 13u || std::memcmp(aData + offset + 4, "IHDR", 4) != 0)
                return false;
            if (ReadBe32(aData + offset + 8) != aExpectedWidth ||
                ReadBe32(aData + offset + 12) != aExpectedHeight) {
                return false;
            }
            first = false;
        }
        if (iend)
            return chunkLength == 0u && offset + 12u == aSize;
        offset += 12u + chunkLength;
    }
    return false;
}

} // namespace

bool ParseThumbnailPayload(
    const std::uint8_t* aData, std::size_t aSize, EmbeddedThumbnail& aOut
) noexcept {
    aOut = EmbeddedThumbnail();
    try {
        if (!aData || aSize < kThumbnailPayloadHeaderBytes)
            return false;
        const std::uint32_t format = ReadU32(aData);
        const std::uint32_t width = ReadU32(aData + 4);
        const std::uint32_t height = ReadU32(aData + 8);
        if (format != kThumbnailFormatPng)
            return false;
        if (width == 0 || height == 0 || width > kMaxThumbnailSide || height > kMaxThumbnailSide)
            return false;
        if (aSize > kMaxThumbnailBlockBytes)
            return false;
        const std::size_t pngSize = aSize - kThumbnailPayloadHeaderBytes;
        if (!ValidPng(aData + kThumbnailPayloadHeaderBytes, pngSize, width, height))
            return false;
        aOut.png.assign(aData + kThumbnailPayloadHeaderBytes, aData + aSize);
        aOut.width = width;
        aOut.height = height;
        return true;
    } catch (...) {
        aOut = EmbeddedThumbnail();
        return false;
    }
}

bool ReadEmbeddedThumbnail(
    const ThumbnailReadAt& aReadAt, std::uint64_t aFileSize, EmbeddedThumbnail& aOut
) noexcept {
    aOut = EmbeddedThumbnail();
    try {
        if (!aReadAt || aFileSize < 32)
            return false;

        std::uint8_t header[32];
        if (!ReadExact(aReadAt, 0, header, sizeof(header), aFileSize))
            return false;
        if (std::memcmp(header, "ANIMFX", 6) != 0 || header[6] != 0xff || header[7] != 0x00)
            return false;
        const std::uint32_t major = ReadU32(header + 8);
        const std::uint32_t minor = ReadU32(header + 12);
        if (major != 0 || minor < 4)
            return false;

        std::uint64_t pos = 32;
        std::uint8_t blockHeader[8];
        if (!ReadExact(aReadAt, pos, blockHeader, sizeof(blockHeader), aFileSize))
            return false;
        if (std::memcmp(blockHeader, "GLBL", 4) != 0)
            return false;
        const std::uint32_t globalLength = ReadU32(blockHeader + 4);
        if (globalLength > 1024u * 1024u || globalLength > aFileSize - (pos + 8))
            return false;
        pos += 8 + globalLength;

        // Extension blocks sit between GLBL and the Resource tree. Skipping
        // AUDI (and any future block of the same shape is deliberately not
        // guessed at) reaches THMB without parsing anything else.
        for (int i = 0; i < 8; ++i) {
            if (aFileSize - pos < 4)
                return false;
            std::uint8_t tag[4];
            if (!ReadExact(aReadAt, pos, tag, sizeof(tag), aFileSize))
                return false;
            if (std::memcmp(tag, "AUDI", 4) != 0 && std::memcmp(tag, "THMB", 4) != 0)
                return false;
            if (aFileSize - pos < 8)
                return false;
            std::uint8_t lengthBytes[4];
            if (!ReadExact(aReadAt, pos + 4, lengthBytes, sizeof(lengthBytes), aFileSize))
                return false;
            const std::uint32_t length = ReadU32(lengthBytes);
            if (std::memcmp(tag, "AUDI", 4) == 0) {
                constexpr std::uint32_t kMaxAudio = 4u * 1024u * 1024u;
                if (length > kMaxAudio || length > aFileSize - (pos + 8))
                    return false;
                pos += 8 + length;
                continue;
            }
            if (length < kThumbnailPayloadHeaderBytes || length > kMaxThumbnailBlockBytes ||
                length > aFileSize - (pos + 8))
                return false;
            std::vector<std::uint8_t> payload(length);
            if (!ReadExact(aReadAt, pos + 8, payload.data(), payload.size(), aFileSize))
                return false;
            return ParseThumbnailPayload(payload.data(), payload.size(), aOut);
        }
        return false;
    } catch (...) {
        aOut = EmbeddedThumbnail();
        return false;
    }
}

bool ExtractEmbeddedThumbnail(
    const std::uint8_t* aData, std::size_t aSize, EmbeddedThumbnail& aOut
) noexcept {
    aOut = EmbeddedThumbnail();
    if (!aData || aSize == 0)
        return false;
    try {
        const ThumbnailReadAt readAt = [aData, aSize](
                                           std::uint64_t aOffset, std::uint8_t* aDst,
                                           std::size_t aCount
                                       ) {
            if (aOffset > aSize || aCount > aSize - aOffset)
                return false;
            if (aCount)
                std::memcpy(aDst, aData + std::size_t(aOffset), aCount);
            return true;
        };
        return ReadEmbeddedThumbnail(readAt, std::uint64_t(aSize), aOut);
    } catch (...) {
        aOut = EmbeddedThumbnail();
        return false;
    }
}

} // namespace anie
