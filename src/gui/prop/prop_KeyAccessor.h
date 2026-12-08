#ifndef GUI_PROP_KEYACCESSOR_H
#define GUI_PROP_KEYACCESSOR_H

#include "util/Easing.h"
#include "img/ResourceHandle.h"
#include "core/Project.h"
#include "core/ObjectNode.h"
#include "core/BlurKey.h"
#include "core/WaveKey.h"
#include "core/TimeLineEvent.h"
#include "ctrl/TimeLineUtil.h"

namespace gui {
namespace prop {

    class KeyAccessor {
    public:
        KeyAccessor();
        void setProject(core::Project* aProject);
        void setTarget(core::ObjectNode* aTarget);
        void setAutoKey(bool aAutoKey) { mAutoKey = aAutoKey; }

        // default values
        void assignDefaultDepth(float);
        void assignDefaultOpacity(float);
        void assignDefaultHSV(QList<int>);
        void assignDefaultImageResource(img::ResourceNode&);
        void assignDefaultImageOffset(const QVector2D&);
        void assignDefaultImageCellSize(int);

        // move
        void assignMoveEasing(util::Easing::Param);
        void assignMoveSpline(int);
        void assignMovePosition(const QVector2D&, int aComponent = -1);
        void assignMoveCentroid(const QVector2D&, int aComponent = -1);

        // rotate
        void assignRotateEasing(util::Easing::Param);
        void assignRotateAngle(float);

        // scale
        void assignScaleEasing(util::Easing::Param);
        void assignScaleRate(const QVector2D&, int aComponent = -1);

        // depth
        void assignDepthEasing(util::Easing::Param);
        void assignDepthPosition(float);

        // opa
        void assignOpacityEasing(util::Easing::Param);
        void assignOpacity(float);

        // hsv
        void assignHSVEasing(util::Easing::Param);
        void assignHSV(int aValue, QString aType);

        // blur
        void assignBlurEasing(util::Easing::Param);
        void assignBlur(float aAmount);
        void assignBlurEllipse(float aBlurX, float aBlurY, float aAngleDeg, int aComponent = -1);
        void assignBlurDirectional(bool aIsDirectional);
        core::BlurKey::Data blurData() const;

        // wave deform: the whole Data is written at once because nine fields
        // (five graph channels and four shape decisions) share one key, and a
        // per-field setter would have to be kept in step with the key's layout
        void assignWave(const core::WaveKey::Data& aData, int aComponent = -1);
        core::WaveKey::Data waveData() const;

        // pose
        void assignPoseEasing(util::Easing::Param);

        // ffd
        void assignFFDEasing(util::Easing::Param);

        // image
        void assignImageResource(img::ResourceNode&);
        void assignImageOffset(const QVector2D&, int aComponent = -1);
        void assignImageCellSize(int);

        // new keys
        void knockNewMove();
        void knockNewRotate();
        void knockNewScale();
        void knockNewDepth();
        void knockNewOpacity();
        void knockNewHSV();
        void knockNewBlur();
        void knockNewWave();
        void knockNewPose();
        void knockNewFFD();
        void knockNewImage(const img::ResourceHandle& aHandle);

        // The key dot is a TOGGLE, not an add-only button: a filled dot removes
        // the explicit key at the current frame (one undo step). The default
        // key is untouched, so a property that loses its last explicit key
        // becomes static again rather than losing its value.
        void removeKey(core::TimeKeyType aType);

        // A SCRUBBED numeric field previews while the pointer moves and stays
        // ONE undo step. previewChannelValue() opens the gesture on its first
        // call (resolving the base value or the key at the playhead, creating
        // that key under the same macro), rewrites the same command on every
        // later call, and announces the same targets each time
        // (ctrl::TimeLineUtil::RewriteAnnounce). endLivePreview() closes the
        // gesture; the command keeps its last value on the stack.
        //
        // The property must be channel-track backed. A legacy bundle-key map is
        // not previewed: every transform/filter property migrates to tracks on
        // load (TimeLine::migrateLegacyKeyMapsToTracks), so the writer that can
        // still see one is the one-shot setter, which commits on release.
        //
        // The WRITE is never the cost: MEASURED 2026-12-08, Debug, one opacity
        // step is 0.024 ms. A step's cost is the full-tree re-blend and the frame
        // (Driver::flushPendingBlend), which a repaint pays anyway; the fields
        // that still commit on release are deferred for their FRAME, not their
        // write (FilterRowModel::previewValue and PropertiesPanel.qml carry those
        // measurements).
        bool previewChannelValue(core::TimeKeyType aType, int aComponent, float aValue);
        // The image offset is stored in TWO places (its property channels and the
        // ImageKey payload), so its live command writes both; the field is light
        // enough to preview and is not deferred.
        bool previewImageOffset(int aComponent, float aValue);
        void endLivePreview();

    private:
        bool isValid() const { return mProject && mTarget && mTarget->timeLine(); }
        int getFrame() const { return mProject->animator().currentFrame().get(); }
        core::TimeLine& currline() { return *mTarget->timeLine(); }

        bool livePreviewMatches(core::TimeKeyType aType, int aComponent) const;
        bool finishLivePreview(core::TimeKeyType aType, int aComponent, float aValue);

        core::Project* mProject;
        core::ObjectNode* mTarget;
        bool mAutoKey = false;

        ctrl::TimeLineUtil::RewriteAnnounce mLiveWrite;
        bool mLiveActive = false;
        bool mLiveBase = false;
        core::TimeKeyType mLiveType = core::TimeKeyType_TERM;
        int mLiveComponent = -1;
        float mLiveLast = 0.0f;
    };

    // The Auto context of one component of a KEY - not of the frame the playhead
    // happens to be on, which is the frame KeyAccessor itself is bound to: the
    // picker and the header's chip edit the keys the caller SELECTED, and a
    // selection is not at the playhead. aComponent is the component being edited
    // (an Auto Move x segment is shaped by x values, its y segment by y values).
    // The derivation is the blender's and the graph panel's (see
    // core::autoEasingContext): the key's successor in its own lane ends the
    // segment it shapes, and the keys either side of that pair shape its handles.
    // Empty when the lane has no such pair, which leaves an Auto curve the neutral
    // straight line.
    //
    // A key's Auto context is a DOCUMENT fact, so it is here rather than inside
    // the widget that happens to open the picker: this is the one walk every reader of it
    // (the header's chip and the picker) is given, so a second copy cannot drift from
    // the shape the blender plays.
    util::Easing::AutoContext autoContextOf(
        const core::TimeLineEvent::Target& aTarget, const core::TimeKey& aKey, int aComponent);

} // namespace prop
} // namespace gui

#endif // GUI_PROP_KEYACCESSOR_H
