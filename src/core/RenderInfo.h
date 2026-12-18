#ifndef CORE_RENDERINFO_H
#define CORE_RENDERINFO_H

#include <QtOpenGL/QtOpenGL>
#include "XC.h"
#include "core/CameraInfo.h"
#include "core/TimeInfo.h"

namespace core {
class MaskKey;
}
namespace core {
class ClippingFrame;
class FilterMask;
class ObjectNode;
}
namespace core {
class DestinationTexturizer;
}
namespace core {
class FilterFrame;
}

namespace core {

class RenderInfo {
public:
    RenderInfo():
        camera(),
        time(),
        framebuffer(),
        dest(0),
        isGrid(false),
        nonPosed(false),
        originMesh(false),
        clippingId(0),
        clippingFrame(),
        destTexturizer(),
        filterFrame(),
        demandOnly(false),
        brushDial(false),
        cursorVisible(false),
        opacityScale(1.0f),
        maskPreview(nullptr),
        maskPreviewKey(nullptr),
        maskPreviewTarget(nullptr),
        maskPreviewColor() {}

    CameraInfo camera;
    TimeInfo time;
    GLuint framebuffer;
    GLuint dest;
    bool isGrid;
    bool nonPosed;
    bool originMesh;
    uint8 clippingId;
    ClippingFrame* clippingFrame;
    DestinationTexturizer* destTexturizer;
    FilterFrame* filterFrame;
    // THE EXPORT'S PRE-PASS: walk the tree and mark the paged textures' demand, draw nothing.
    // An export renders one frame at a time and cannot wait two frames for a readback, so it
    // asks for the same frame's demand, synchronises the pool, then draws (see Exporter::update
    // and VirtualTexture::synchronize). The viewport never sets this.
    bool demandOnly;
    // THE ALT+RIGHT SIZE/HARDNESS DIAL IS IN FLIGHT (the viewport sets this while the audience
    // gesture runs; the exporter never does). The painting tools read it to choose which cue the
    // brush ring shows: their footprint at rest, their hard core while a value is being adjusted
    // (ctrl::brushRingState). One fact, one place - the four tools must not each guess.
    bool brushDial;
    // True only while the live viewport's pointer is inside the canvas. The
    // exporter and headless renderers leave it false; brush rings are cursor
    // feedback and must not be drawn at a stale or default position.
    bool cursorVisible;
    float opacityScale; // 1/ (product of ancestor composite folder opacities)

    // THE MASK PREVIEW while the Mask tool paints: the field being painted, the node
    // it belongs to, and the tint. A node draws it as one extra pass over its content
    // (LayerNode/FolderNode), so the artist sees what is painted where - the field
    // lives in content space, which a screen-space overlay cannot show.
    const FilterMask* maskPreview;
    // The LAYER MASK being painted (core/MaskKey): a key's field, not a per-lane side
    // table, so the preview carries the key itself. Same tint pass, same rule.
    const MaskKey* maskPreviewKey;
    const ObjectNode* maskPreviewTarget;
    QColor maskPreviewColor;
};

} // namespace core

#endif // CORE_RENDERINFO_H
