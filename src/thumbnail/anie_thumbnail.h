#ifndef ANIE_THUMBNAIL_H
#define ANIE_THUMBNAIL_H

#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>

namespace anie {

// The THMB block in an ANIMFX 0.30 project file:
//
//   "THMB"              4 bytes
//   payloadLength       uint32 little-endian (12 + PNG bytes)
//   format              uint32 little-endian (0 = none, 1 = PNG)
//   width, height       uint32 little-endian (0 when format is none)
//   image                PNG bytes when format is 1
//
// The image is a normal PNG, stored before the resources and object tree so a
// reader can paint it from the file prefix without loading the project.
constexpr std::uint32_t kThumbnailFormatNone = 0;
constexpr std::uint32_t kThumbnailFormatPng = 1;
constexpr std::uint32_t kThumbnailPayloadHeaderBytes = 12;
constexpr std::uint32_t kMaxThumbnailBlockBytes = 16u * 1024u * 1024u;
constexpr std::uint32_t kMaxThumbnailSide = 4096;

struct EmbeddedThumbnail {
    std::vector<std::uint8_t> png;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

// Random-access read used to avoid loading a whole project for the THMB
// fast path. Returns false when the requested range cannot be read.
using ThumbnailReadAt =
    std::function<bool(std::uint64_t aOffset, std::uint8_t* aDst, std::size_t aCount)>;

// Parses the THMB payload (the bytes after tag and length). True only for a
// usable PNG thumbnail; format 0, a wrong format, bad dimensions or a
// non-PNG payload return false and clear aOut.
bool ParseThumbnailPayload(
    const std::uint8_t* aData, std::size_t aSize, EmbeddedThumbnail& aOut
) noexcept;

// Reads the leading ANIMFX blocks through the optional THMB block. Only the
// header, GLBL, optional AUDI and THMB are read, so a large project's
// resources are never touched. False when the file has no usable THMB block.
bool ReadEmbeddedThumbnail(
    const ThumbnailReadAt& aReadAt, std::uint64_t aFileSize, EmbeddedThumbnail& aOut
) noexcept;

// Convenience wrapper over an in-memory file.
bool ExtractEmbeddedThumbnail(
    const std::uint8_t* aData, std::size_t aSize, EmbeddedThumbnail& aOut
) noexcept;

} // namespace anie

#endif // ANIE_THUMBNAIL_H
