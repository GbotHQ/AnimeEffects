#ifndef GUI_PROP_KEYACCESSOR_H
#define GUI_PROP_KEYACCESSOR_H

#include "util/Easing.h"
#include "img/ResourceHandle.h"
#include "core/Project.h"
#include "core/ObjectNode.h"
#include "core/BlurKey.h"
#include "core/WaveKey.h"
#include "core/OutlineKey.h"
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

        // wave deform GRAPH channels: the five values are written together because
        // one Data carries them all, and a per-field setter would have to be kept
        // in step with the key's layout. `aComponent < 0` writes all five.
        void assignWave(const core::WaveKey::Data& aData, int aComponent = -1);
        // The wave's SHAPE fields - speed, crest, ripple-vs-sway, the dual wave's
        // angle and scale - are NOT channels: they are the property's step-held
        // STATE track (core::WaveStateKey), the object TimeKeyBlender::blendWaveKey
        // samples and the wave pass receives. ONE undo step, in the shape
        // assignBlurDirectional gives a BlurStateKey.
        void assignWaveShape(const core::WaveKey::Data& aData);
        core::WaveKey::Data waveData() const;

        // outline GRAPH channels: Width (0), Opacity (1), RGB colour (2..4).
        // The colour setters write RGB as ONE undo command; all five channels
        // follow the model-2 base-vs-playhead rule.
        void assignOutlineWidth(float aWidth);
        void assignOutlineOpacity(float aOpacity);
        void assignOutlineColor(float aRed, float aGreen, float aBlue);
        void assignOutlineValues(const QVector<int>& aComponents, const QVector<float>& aValues);
        core::OutlineKey::Data outlineData() const;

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
        void knockNewOutline();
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
        // (ctrl::TimeLineUtil::RewriteAnnounce). The one-shot setter of the
        // property finishes that command on release (finishLivePreview) instead
        // of pushing a second one. endLivePreview() closes the gesture; the
        // command keeps its last value on the stack.
        //
        // The property must be channel-track backed. A legacy bundle-key map is
        // not previewed: every transform/filter property migrates to tracks on
        // load (TimeLine::migrateLegacyKeyMapsToTracks), so the writer that can
        // still see one is the one-shot setter, which commits on release.
        //
        // The WRITE is never the cost, and neither is the frame a filter needs.
        // MEASURED 2026-12-08/09 (Debug, radv TONGA R9 380, a folder of 3 x
        // 1024^2 image layers, core::ObjectTree::render - the app's frame path -
        // medians of 21 steps in two runs, tool `tests/live_step_cost.cpp`): one
        // opacity step's write 0.024 ms; a live BLUR AMOUNT step (three channels)
        // 0.02 ms of write + 0.07-0.12 of re-blend + the rest frame = 2.0-2.3 ms
        // in total at 1920x1080 and 3.2-3.4 at 3840x2160; a live WAVE channel
        // 1.7-1.8 / 2.7-2.9. The isolating composite is the larger term (direct
        // frame 1.1 / 1.0), and the step is 14 % / 20 % of a 16.7 ms frame. So
        // every numeric filter field
        // previews live, and the ONE field that still commits on release is the
        // image's mesh spacing, because there the WRITE itself rebuilds the grid
        // mesh: MEASURED 150 ms at cell 8 and 670 ms at cell 2 on a 1024^2 image
        // (PropertiesPanel.qml carries it).
        bool previewChannelValue(core::TimeKeyType aType, int aComponent, float aValue);
        // The blur AMOUNT is not a channel: BlurKey::Data::setAmount means the
        // whole ellipse (X = Y = amount, angle 0), which is what the one-shot
        // writer and the release commit, so this gesture writes all three
        // channels in ONE command. FilterRowModel::previewValue routes it here
        // for the blur card's Amount field.
        bool previewBlurAmount(float aAmount);
        // The image offset is stored in TWO places (its property channels and the
        // ImageKey payload), so its live command writes both; the field is light
        // enough to preview and is not deferred.
        bool previewImageOffset(int aComponent, float aValue);
        // The wave's five SHAPE rows (speed, crest, the dual wave's angle and
        // scale) are step-held data on the property's state track, not channels,
        // so their gesture writes a whole core::WaveStateKey in ONE command and
        // the row's release finishes it (assignWaveShape). Same reasoning as
        // every other filter field: one step is the isolating composite (measured
        // on previewChannelValue's declaration), so a shape field that costs that
        // must not hide its result behind an undo.
        bool previewWaveShape(const core::WaveKey::Data& aData);
        void endLivePreview();

    private:
        bool isValid() const { return mProject && mTarget && mTarget->timeLine(); }
        int getFrame() const { return mProject->animator().currentFrame().get(); }
        core::TimeLine& currline() { return *mTarget->timeLine(); }

        bool livePreviewMatches(core::TimeKeyType aType, int aComponent) const;
        bool livePreviewMatches(core::TimeKeyType aType, const QVector<int>& aWrite) const;
        bool finishLivePreview(core::TimeKeyType aType, int aComponent, float aValue);
        bool finishLivePreview(
            core::TimeKeyType aType, const QVector<int>& aWrite, const QVector<float>& aValues
        );
        // The wave shape gesture's release: re-applies the field's final shape
        // through the open command and closes it (one undo step).
        bool finishWaveShapePreview(const core::WaveKey::Data& aData);
        // The ONE state write behind assignWaveShape: the property's base
        // state, or the state key at the playhead when the track carries keys.
        bool writeWaveShape(const core::WaveKey::Data& aData);
        // The one shape behind every live channel write: `aWrite` are the
        // channels whose VALUES the gesture assigns (one value each), `aCreate`
        // are the channels whose keys must exist at the playhead - the
        // frame-linked group, or the written channel alone. The two differ for a
        // linked property key, where the setters materialise the siblings at the
        // values the document already plays but only the edited channel changes.
        bool previewChannelValues(
            core::TimeKeyType aType, const QVector<int>& aCreate, const QVector<int>& aWrite,
            const QVector<float>& aValues
        );

        core::Project* mProject;
        core::ObjectNode* mTarget;
        bool mAutoKey = false;

        ctrl::TimeLineUtil::RewriteAnnounce mLiveWrite;
        bool mLiveActive = false;
        bool mLiveBase = false;
        core::TimeKeyType mLiveType = core::TimeKeyType_TERM;
        // The channels the open gesture's command writes. A gesture is
        // identified by (type, this set), so a field of the same property with a
        // different write set opens its own command.
        QVector<int> mLiveChannels;
        QVector<float> mLiveLast;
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
