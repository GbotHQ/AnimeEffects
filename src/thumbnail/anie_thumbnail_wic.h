#ifndef ANIE_THUMBNAIL_WIC_H
#define ANIE_THUMBNAIL_WIC_H

#include <cstdint>
#include <vector>

#include "anie_thumbnail.h"

namespace anie {

// Decodes a THMB PNG into top-down, premultiplied BGRA (the WTSAT_ARGB
// IThumbnailProvider contract), scaled so its longest edge is aMaxSize.
// Returns false on any decoder error or invalid size.
bool DecodeThumbnailPngToBgra(
    const EmbeddedThumbnail& aThumbnail,
    int aMaxSize,
    std::vector<std::uint8_t>& aBgra,
    int& aWidth,
    int& aHeight
) noexcept;

} // namespace anie

#endif // ANIE_THUMBNAIL_WIC_H
