#ifndef CORE_SCENEPICKER_H
#define CORE_SCENEPICKER_H

#include <QPoint>
#include <QScopedPointer>
#include <QSize>

class QOpenGLFramebufferObject;

namespace core {

class ClippingFrame;
class DestinationTexturizer;
class FilterFrame;
class ObjectNode;
class Project;
class Renderer;
class RenderInfo;
class TimeCacheAccessor;

// THE CANVAS'S VISUAL-SELECTION PICK (docs/design/ui/visual-selection.md).
//
// Answers "which layer is under this device pixel?" by RENDERING, never by a CPU
// approximation: every candidate unit is drawn alone with its own renderer into a
// small crop framebuffer centred on the click (CameraInfo::croppedAt), and the
// pixel's alpha decides. The unit's matte, mesh/FFD/bone deformation, filters and
// transparency chain are therefore exactly the scene's - a second alpha model would
// disagree with the pixels the user is looking at.
//
// Units are tried TOPMOST FIRST (reverse draw order), so the answer is the top layer
// the user can see. A clipped group resolves per member: the clipper's own pixels
// select the clipper, a clipped layer's pixels select that layer - the clip field the
// member is drawn against is written by the clipper's own renderer (the same
// Renderer::renderClipper pass the scene runs), so this is not a special case in the
// shaders, only in the order the pick visits them.
//
// The pick is read-only with respect to the document: no command, no undo step. The
// picker owns the small GL resources, which live and die with the viewport's context.
// Call it with a CURRENT GL context, in the GUI thread, when no frame is mid-draw.
class ScenePicker {
public:
    // The crop's device-pixel size. Big enough that a filter kernel well past the
    // centre is still evaluated inside the window (a blur whose footprint exceeds
    // half the crop is clamped at the crop's edge), small enough that the per-unit
    // cost is the draw call, not the pixels.
    static constexpr int kWindowPx = 128;

    ScenePicker();
    ~ScenePicker();

    ScenePicker(const ScenePicker&) = delete;
    ScenePicker& operator=(const ScenePicker&) = delete;

    // aDeviceClick is in the viewport's DEVICE pixels. aSceneInfo is the scene's own
    // RenderInfo (camera, time, flip); its framebuffer/texturizer/filter members are
    // replaced by the pick's crop-sized ones. Returns null when nothing covers the
    // point.
    ObjectNode* pick(Project& aProject, const RenderInfo& aSceneInfo, const QPoint& aDeviceClick);

private:
    // Renders one unit into the crop; true when the pixel under the click holds any
    // coverage. aInfo carries the clip field selection (clippingFrame/clippingId).
    bool unitCovers(const RenderInfo& aInfo, Renderer& aRenderer, const TimeCacheAccessor& aAccessor);

    void ensureResources();
    void clearCrop();
    // The largest alpha of the 2x2 block whose corner meets the clicked device point
    // (a 128 crop puts the point between four texel centres).
    int alphaAtClick() const;

    QScopedPointer<QOpenGLFramebufferObject> mFramebuffer;
    QScopedPointer<ClippingFrame> mClippingFrame;
    QScopedPointer<FilterFrame> mFilterFrame;
    QScopedPointer<DestinationTexturizer> mTexturizer;
};

} // namespace core

#endif // CORE_SCENEPICKER_H
