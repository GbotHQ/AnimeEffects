#ifndef CORE_PROJECT_H
#define CORE_PROJECT_H

#include <QUuid>
#include <memory>
#include <QColor>
#include <QVector>
#include <functional>
#include <functional>
#include "util/LifeLink.h"
#include "util/Signaler.h"
#include "util/NonCopyable.h"
#include "util/Range.h"
#include "thr/Paralleler.h"
#include "cmnd/Stack.h"
#include "core/ObjectTree.h"
#include "core/Animator.h"
#include "core/TimeInfo.h"
#include "core/TimeLineEvent.h"
#include "core/ResourceHolder.h"
#include "core/ResourceEvent.h"
#include "core/ObjectTreeEvent.h"
#include "core/ProjectEvent.h"
#include "core/AudioConfig.h"
#include "core/MediaState.h"

namespace core {

class Project: private util::NonCopyable {
public:
    class Attribute {
    public:
        Attribute();

        // Attribute setters are OBSERVABLE: changing a value emits the owning
        // project's onProjectAttributeModified (with a matching event type), so
        // a value change is a first-class notification independent of any undo
        // command. The settings dialog and the attribute commands both set the
        // attribute and get the same re-sync; undo is a separate grain that
        // records the before/after of a session.
        void setImageSize(const QSize& aSize);
        const QSize& imageSize() const { return mImageSize; }
        // The project's frame range (inclusive). Everything playback-related
        // (transport, the playhead, the playback tick) is bounded by it; the
        // temporary playback window (ctrl::TimeLineEditor) overrides it while
        // active.
        void setFrameRange(const util::Range& aRange);
        const util::Range& frameRange() const { return mFrameRange; }
        void setFps(int aFps);
        int fps() const { return mFps; }
        void setLoop(bool aLoop);
        bool loop() const { return mLoop; }

        // Optional viewport background override. Unset is the default for every
        // project that never picked one, and means "follow the theme" (see
        // gui::GUIResources::viewportBackground); the colour is only meaningful
        // while hasViewportBackground() is true.
        void setViewportBackground(const QColor& aColor);
        void clearViewportBackground();
        bool hasViewportBackground() const { return mHasViewportBackground; }
        const QColor& viewportBackground() const { return mViewportBackground; }

        // Value copy without emitting: an export snapshot carries the same
        // project settings under its own change notifier.
        void copyFrom(const Attribute& aRhs);

        // Wire the observable change notification (called by the owning Project).
        void setChangeNotifier(std::function<void(ProjectEvent::Type)> aNotifier) { mChangeNotifier = std::move(aNotifier); }

    private:
        QSize mImageSize;
        util::Range mFrameRange;
        int mFps;
        bool mLoop;
        bool mHasViewportBackground;
        QColor mViewportBackground;
        std::function<void(ProjectEvent::Type)> mChangeNotifier;
    };

    class Hook {
    public:
        virtual ~Hook() {}
    };

    Project(QString aFileName, Animator& aAnimator, Hook* aHookGrabbed);
    ~Project();

    util::LifeLink::Pointee<Project> pointee() { return mLifeLink.pointee<Project>(this); }
    util::LifeLink::Pointee<const Project> constPointee() { return mLifeLink.pointee<const Project>(this); }

    // Monotonic authored-state counter. Every project modification signal
    // advances it, so a queued export can tell whether its frozen state still
    // matches the live document. Selection/camera changes do not advance it.
    quint64 stateRevision() const { return mStateRevision; }

    // A deep-authored copy for an in-memory frozen export state. Resource
    // pixel buffers are shared by handle; caches and animation runtime state
    // are fresh and rebuilt. The exact copy must be made without concurrent
    // document edits (the export queue freezes on its render thread while the
    // GUI thread waits for the clone).
    std::unique_ptr<Project> clone(Animator& aAnimator) const;

    void setFileName(const QString& aFileName);
    const QString& fileName() const { return mFileName; }
    bool isNameless() const { return mFileName.isEmpty(); }

    bool isModified() const { return mCommandStack.isEdited(); }

    Attribute& attribute() { return mAttribute; }
    const Attribute& attribute() const { return mAttribute; }

    Animator& animator() { return mAnimator; }
    const Animator& animator() const { return mAnimator; }

    TimeInfo currentTimeInfo() const;

    ResourceHolder& resourceHolder() { return mResourceHolder; }
    const ResourceHolder& resourceHolder() const { return mResourceHolder; }

    cmnd::Stack& commandStack() { return mCommandStack; }
    const cmnd::Stack& commandStack() const { return mCommandStack; }

    ObjectTree& objectTree() { return mObjectTree; }
    const ObjectTree& objectTree() const { return mObjectTree; }

    thr::Paralleler& paralleler() { return *mParalleler; }
    const thr::Paralleler& paralleler() const { return *mParalleler; }

    Hook* hook() { return mHook.data(); }
    // Per-project identity, used for transient cache artifacts (the crash-
    // recovery copies). Stable for the lifetime of this object and unique
    // across sessions, so two nameless tabs never collide and repeated
    // autosaves overwrite the same file.
    const QUuid& id() const { return mId; }

    util::Signaler<void(TimeLineEvent&, bool)> onTimeLineModified;
    // A gesture's live PREVIEW: document values have been written so the
    // renderer can blend, but the gesture is not yet committed and must not
    // announce a timeline edit (a net-zero return must leave no event). The
    // GUI connects this to its pending-blend marker only; timeline/panels
    // refresh on the committed onTimeLineModified events at gesture end.
    util::Signaler<void(TimeLineEvent&)> onTimeLinePreview;
    void notifyTimeLinePreview(TimeLineEvent& aEvent) {
        aEvent.setProject(*this);
        onTimeLinePreview(aEvent);
    }
    util::Signaler<void(ObjectNode&, bool)> onNodeAttributeModified;
    // One Inspector attribute edit (blend mode / clipped) can change several
    // nodes at once. This batch signal is the one notification for the whole
    // edit; the single-node signal above stays for existing producers.
    util::Signaler<void(QVector<ObjectNode*>, bool)> onNodeAttributesModified;
    void notifyNodeAttributesModified(const QVector<ObjectNode*>& aNodes, bool aUndo) {
        onNodeAttributesModified(aNodes, aUndo);
    }
    util::Signaler<void(ResourceEvent&, bool)> onResourceModified;
    util::Signaler<void(ObjectTreeEvent&, bool)> onTreeRestructured;
    util::Signaler<void(ProjectEvent&, bool)> onProjectAttributeModified;
    // Authored skin weights changed on the owner node. Deliberately separate
    // from the attribute/pose events: a pose or move rebuilds one affected key,
    // while one baked field is addressed by every BoneKey of the owner (all
    // frames). The bool is the command's undo flag, as the other signals use it.
    util::Signaler<void(ObjectNode&, bool)> onSkinWeightsModified;
    // Audio
    std::vector<audioConfig>* pConf = new std::vector<audioConfig>();
    mediaState* mediaPlayer = new mediaState();
    bool mediaRefresh = false;
    bool uiRefresh = false;

private:
    util::LifeLink mLifeLink;
    QString mFileName;
    Attribute mAttribute;
    QUuid mId;
    quint64 mStateRevision = 0;

    QScopedPointer<thr::Paralleler> mParalleler;
    ResourceHolder mResourceHolder;
    cmnd::Stack mCommandStack;
    ObjectTree mObjectTree;
    Animator& mAnimator;
    QScopedPointer<Hook> mHook;
};

} // namespace core

#endif // CORE_PROJECT_H
