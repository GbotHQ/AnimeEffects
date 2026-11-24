#include <algorithm>
#include <vector>
#include <QOpenGLFramebufferObject>

#include "gl/Global.h"
#include "gl/Util.h"
#include "core/ClippingFrame.h"
#include "core/DestinationTexturizer.h"
#include "core/FilterFrame.h"
#include "core/ObjectNode.h"
#include "core/ObjectNodeUtil.h"
#include "core/Project.h"
#include "core/RenderInfo.h"
#include "core/ScenePicker.h"
#include "core/TimeCacheAccessor.h"

namespace core {

namespace {

bool compareDepth(const Renderer::SortUnit& aLhs, const Renderer::SortUnit& aRhs) {
    return aLhs.depth < aRhs.depth;
}

} // namespace

ScenePicker::ScenePicker():
    mFramebuffer(), mClippingFrame(), mFilterFrame(), mTexturizer() {}

ScenePicker::~ScenePicker() = default;

void ScenePicker::ensureResources() {
    const QSize window(kWindowPx, kWindowPx);
    if (!mFramebuffer) {
        mFramebuffer.reset(new QOpenGLFramebufferObject(window, QOpenGLFramebufferObject::NoAttachment));
    }
    if (!mClippingFrame) {
        mClippingFrame.reset(new ClippingFrame());
        mClippingFrame->resize(window);
    }
    if (!mFilterFrame) {
        mFilterFrame.reset(new FilterFrame());
        mFilterFrame->resize(window);
    }
    if (!mTexturizer) {
        mTexturizer.reset(new DestinationTexturizer());
        mTexturizer->resize(window);
    }
}

void ScenePicker::clearCrop() {
    auto& ggl = gl::Global::functions();
    ggl.glBindFramebuffer(GL_FRAMEBUFFER, mFramebuffer->handle());
    gl::Util::setViewportAsActualPixels(QSize(kWindowPx, kWindowPx));
    gl::Util::resetRenderState();
    ggl.glClearColor(0.0f, 0.0f, 0.0f, 0.0f);
    ggl.glClear(GL_COLOR_BUFFER_BIT);
}

// The click lands between the four central texels of an even-sized crop, so the
// question "does this unit cover the point" is asked of that whole 2x2 block and
// answered by its strongest texel. A unit that only grazes the point with an
// antialiased edge still owns it; a unit whose geometry misses it leaves all four
// at zero.
int ScenePicker::alphaAtClick() const {
    auto& ggl = gl::Global::functions();
    uint8 pixels[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
    const int centre = kWindowPx / 2 - 1;
    ggl.glReadPixels(centre, centre, 2, 2, GL_RGBA, GL_UNSIGNED_BYTE, pixels);
    int strongest = 0;
    for (int i = 3; i < 16; i += 4)
        strongest = std::max(strongest, int(pixels[i]));
    return strongest;
}

bool ScenePicker::unitCovers(
    const RenderInfo& aInfo, Renderer& aRenderer, const TimeCacheAccessor& aAccessor
) {
    clearCrop();
    aRenderer.render(aInfo, aAccessor);
    return alphaAtClick() > 0;
}

ObjectNode* ScenePicker::pick(
    Project& aProject, const RenderInfo& aSceneInfo, const QPoint& aDeviceClick
) {
    auto* top = aProject.objectTree().topNode();
    if (!top)
        return nullptr;

    ensureResources();

    auto& ggl = gl::Global::functions();
    auto& tree = aProject.objectTree();
    TimeCacheAccessor accessor(*top, tree.timeCacheLock(), aSceneInfo.time, false);

    // The scene's own pass, for the same reason SortAndRenderCall runs one: prerender
    // builds every node's mesh buffers, and a unit's render reads them. It is keyed
    // on the deformation inputs, not the camera, so a still view reuses the cache.
    {
        ObjectNode::Iterator itr(top);
        while (itr.hasNext()) {
            if (auto renderer = itr.next()->renderer())
                renderer->prerender(aSceneInfo, accessor);
        }
    }

    RenderInfo info = aSceneInfo;
    info.camera = aSceneInfo.camera.croppedAt(QPointF(aDeviceClick), QSize(kWindowPx, kWindowPx));
    info.framebuffer = mFramebuffer->handle();
    info.dest = mFramebuffer->texture();
    info.isGrid = false;
    info.demandOnly = false;
    info.clippingId = 0;
    info.clippingFrame = mClippingFrame.data();
    info.filterFrame = mFilterFrame.data();
    info.destTexturizer = mTexturizer.data();
    info.opacityScale = 1.0f;
    // The pick must see artwork, not the Mask tool's rubylith (an opaque wash would
    // make every masked pixel look like a hit of the target).
    info.maskPreview = nullptr;
    info.maskPreviewKey = nullptr;
    info.maskPreviewTarget = nullptr;

    std::vector<Renderer::SortUnit> units;
    ObjectNodeUtil::collectRenderUnits(*top, true, units, accessor, info.time);
    std::stable_sort(units.begin(), units.end(), compareDepth);

    const auto search = [&]() -> ObjectNode* {
        // TOPMOST FIRST: the collection is in draw order (ascending depth), so the last
        // drawn unit is the first the user sees.
        for (int i = int(units.size()) - 1; i >= 0; --i) {
            Renderer::SortUnit& unit = units[size_t(i)];
            ObjectNode* node = unit.node;
            if (!node)
                continue;

            if (!ObjectNodeUtil::isClipper(node)) {
                info.clippingFrame = nullptr;
                info.clippingId = 0;
                if (unitCovers(info, *unit.renderer, accessor))
                    return node;
                continue;
            }

            // A CLIPPED GROUP, RESOLVED PER MEMBER. The group draws as one unit, but its
            // pixels belong to different rows: each clipped layer sits ABOVE the clipper
            // and is drawn through the clipper's alpha field, so the members are asked
            // first (topmost down) and the base last - trying the base first would blame
            // every overlap on the clipper.
            std::vector<Renderer::SortUnit> members;
            ObjectNodeUtil::collectRenderClippees(*node, members, accessor, info.time);
            for (int m = int(members.size()) - 1; m >= 0; --m) {
                Renderer::SortUnit& member = members[size_t(m)];
                if (!member.node || !member.renderer)
                    continue;

                // The field the member is tested against is written by the clipper's own
                // renderer - the pass the scene runs - so the pick cannot drift from the
                // draw. It is rewritten per member because a nested structure may have
                // overwritten the frame while rendering the previous one.
                mClippingFrame->clearTexture();
                mClippingFrame->resetClippingId();
                const uint8 clippingId = mClippingFrame->forwardClippingId();
                gl::Util::setViewportAsActualPixels(QSize(kWindowPx, kWindowPx));
                RenderInfo maskInfo = info;
                maskInfo.clippingFrame = mClippingFrame.data();
                maskInfo.clippingId = 0;
                node->renderer()->renderClipper(maskInfo, accessor, clippingId);

                RenderInfo memberInfo = info;
                memberInfo.clippingFrame = mClippingFrame.data();
                memberInfo.clippingId = clippingId;
                if (unitCovers(memberInfo, *member.renderer, accessor))
                    return member.node;
            }

            // the clipper's own artwork, where no clipped layer covers it
            info.clippingFrame = nullptr;
            info.clippingId = 0;
            if (unitCovers(info, *unit.renderer, accessor))
                return node;
        }
        return nullptr;
    };

    ObjectNode* found = search();
    // Do not leave the crop target bound: the caller's next paint binds its own, but a
    // stale binding is how a later read ends up asking the wrong surface.
    ggl.glBindFramebuffer(GL_FRAMEBUFFER, 0);
    return found;
}

} // namespace core
