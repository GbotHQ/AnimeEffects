#include <QFileInfo>
#include <QUndoCommand>
#include <QtMultimedia/QMediaPlayer>
#include "XC.h"
#include "core/Project.h"
#include "core/BoneKeyUpdater.h"
#include "core/BoneKey.h"
#include "core/Skeleton.h"
#include "core/TimeLine.h"
#include "core/Bone2.h"

namespace {
const int kParaThreadCount = 4;
const int kStandardFps = 24;
const int kDefaultFrameCount = 60 * 10;
} // namespace

namespace core {
//-------------------------------------------------------------------------------------------------
Project::Attribute::Attribute(): mImageSize(), mFrameRange(1, kDefaultFrameCount), mFps(kStandardFps), mLoop(false), mHasViewportBackground(false), mViewportBackground() {}

void Project::Attribute::copyFrom(const Attribute& aRhs) {
    mImageSize = aRhs.mImageSize;
    mFrameRange = aRhs.mFrameRange;
    mFps = aRhs.mFps;
    mLoop = aRhs.mLoop;
    mHasViewportBackground = aRhs.mHasViewportBackground;
    mViewportBackground = aRhs.mViewportBackground;
}

// Observable setters: emit the owning project's onProjectAttributeModified only
// when a value actually changes, so re-sync (bone caches, timeline, display,
// driver) is driven by the value being set rather than by each call site.
void Project::Attribute::setImageSize(const QSize& aSize) {
    if (mImageSize == aSize) return;
    mImageSize = aSize;
    if (mChangeNotifier) mChangeNotifier(ProjectEvent::Type_ChangeImageSize);
}
void Project::Attribute::setFrameRange(const util::Range& aRange) {
    if (mFrameRange == aRange) return;
    mFrameRange = aRange;
    if (mChangeNotifier) mChangeNotifier(ProjectEvent::Type_ChangeFrameRange);
}
void Project::Attribute::setFps(int aFps) {
    if (mFps == aFps) return;
    mFps = aFps;
    if (mChangeNotifier) mChangeNotifier(ProjectEvent::Type_ChangeFps);
}
void Project::Attribute::setLoop(bool aLoop) {
    if (mLoop == aLoop) return;
    mLoop = aLoop;
    if (mChangeNotifier) mChangeNotifier(ProjectEvent::Type_ChangeLoop);
}
void Project::Attribute::setViewportBackground(const QColor& aColor) {
    // turning the override on from unset is itself the change; an equal colour
    // against an already-set override is not.
    if (mHasViewportBackground && mViewportBackground == aColor) return;
    mHasViewportBackground = true;
    mViewportBackground = aColor;
    if (mChangeNotifier) mChangeNotifier(ProjectEvent::Type_ChangeViewportBackground);
}
void Project::Attribute::clearViewportBackground() {
    if (!mHasViewportBackground) return;
    mHasViewportBackground = false;
    mViewportBackground = QColor();
    if (mChangeNotifier) mChangeNotifier(ProjectEvent::Type_ChangeViewportBackground);
}

//-------------------------------------------------------------------------------------------------
Project::Project(QString aFileName, Animator& aAnimator, Hook* aHookGrabbed):
    mLifeLink(),
    mFileName(aFileName),
    mAttribute(),
    mId(QUuid::createUuid()),
    mParalleler(new thr::Paralleler(kParaThreadCount)),
    mResourceHolder(),
    mCommandStack(),
    mObjectTree(),
    mAnimator(aAnimator),
    mHook(aHookGrabbed) {
    if (!aFileName.isEmpty()) {
        setFileName(aFileName);
    }
    QFileInfo aFile = QFileInfo(aFileName);
    if(aFile.exists() && QDir(aFile.absoluteDir()).exists() && QFileInfo::exists(aFile.absoluteDir().absolutePath() + QLatin1Char('/') + aFile.baseName() + QStringLiteral(".aemus"))){
        QFile aemus = QFile(aFile.absoluteFilePath().remove(QLatin1String(".anie")).append(QStringLiteral(".aemus")));
        if(aemus.open(QIODevice::ReadOnly)){
            QJsonDocument doc = QJsonDocument::fromJson(aemus.readAll());
            if(!doc.isEmpty() && deserializeAudioConfig(doc.object(), pConf)){
                mediaRefresh = true;
                uiRefresh = true;
            }
            else {
                pConf->clear();
                pConf->emplace_back();
            }
        }
    }
    onTimeLineModified.connect([=](TimeLineEvent& aEvent, bool) { aEvent.setProject(*this); });
    onTimeLineModified.connect(&mObjectTree, &ObjectTree::onTimeLineModified);
    onTreeRestructured.connect(&mObjectTree, &ObjectTree::onTreeRestructured);
    onResourceModified.connect(&mObjectTree, &ObjectTree::onResourceModified);
    onProjectAttributeModified.connect(&mObjectTree, &ObjectTree::onProjectAttributeModified);
    // One authored field is shared by every BoneKey of its owner, so this is a
    // whole-owner cache reset, not a single-key refresh.
    onSkinWeightsModified.connect([this](ObjectNode& aOwner, bool aIsUndo) {
        BoneKeyUpdater::onSkinWeightsModified(*this, aOwner, aIsUndo);
    });
    // Attribute setters drive onProjectAttributeModified; the bool (undo) is not
    // consumed by any listener, so a forward re-sync is all that's needed here.
    mAttribute.setChangeNotifier([this](ProjectEvent::Type aType) {
        ProjectEvent event(*this, aType);
        onProjectAttributeModified(event, false);
    });

    // Every authored-state notification advances the revision. The queue uses
    // it only to decide whether a frozen in-memory state may be shared by the
    // next queued job; it never drives undo or redraw.
    onTimeLineModified.connect([this](TimeLineEvent&, bool) { ++mStateRevision; });
    onTimeLinePreview.connect([this](TimeLineEvent&) { ++mStateRevision; });
    onNodeAttributeModified.connect([this](ObjectNode&, bool) { ++mStateRevision; });
    onNodeAttributesModified.connect([this](QVector<ObjectNode*>, bool) { ++mStateRevision; });
    onResourceModified.connect([this](ResourceEvent&, bool) { ++mStateRevision; });
    onTreeRestructured.connect([this](ObjectTreeEvent&, bool) { ++mStateRevision; });
    onProjectAttributeModified.connect([this](ProjectEvent&, bool) { ++mStateRevision; });
    onSkinWeightsModified.connect([this](ObjectNode&, bool) { ++mStateRevision; });

#ifdef UNUSE_PARALLEL
#else
    mParalleler->start();
#endif
}

Project::~Project() {
    // STOP THE WORKERS FIRST, but keep the QUEUE alive. Members destroy in
    // reverse declaration order and mObjectTree is declared after mParalleler,
    // so the document would be freed while a running influence/FFD build task
    // was still reading it (MEASURED: weight_selection segfaulted in
    // BoneInfluenceMap::build on a worker during TimeLine::~TimeLine). Destroying
    // the whole paralleler here joins the task but frees the queue its maps
    // cancel through, crashing the other way (30/30 on the same test). Stop the
    // workers now, let the document's maps cancel against the live queue, and
    // let the member destructor take the queue afterwards.
    mParalleler->stopWorkers();

    // clear all command firstly
    mCommandStack.clear();
    if(mediaPlayer && mediaPlayer->playing){
        for(auto player : mediaPlayer->players){
            if (player) { player->stop(); }
        }
        mediaPlayer->playing = false;
    }
}

std::unique_ptr<Project> Project::clone(Animator& aAnimator) const {
    std::unique_ptr<Project> copy(new Project(QString(), aAnimator, nullptr));
    copy->mFileName = mFileName;
    copy->mAttribute.copyFrom(mAttribute);
    if (pConf && copy->pConf) {
        *copy->pConf = *pConf;
    }
    copy->mediaRefresh = mediaRefresh;
    copy->uiRefresh = uiRefresh;
    copy->mResourceHolder.cloneFrom(mResourceHolder);
    if (!copy->mObjectTree.cloneFrom(mObjectTree)) {
        return nullptr;
    }

    // Derived skinning caches are rebuilt on the clone exactly as ProjectLoader
    // rebuilds them for a loaded file (the authored data is complete now).
    if (ObjectNode* top = copy->mObjectTree.topNode()) {
        for (ObjectNode::Iterator itr(top); itr.hasNext();) {
            ObjectNode* node = itr.next();
            if (!node || !node->timeLine()) continue;
            TimeLine* line = node->timeLine();
            if (Skeleton* skeleton = line->skeleton()) {
                skeleton->resetCaches(*copy, *node, copy->currentTimeInfo());
                continue;
            }
            for (TimeKey* key : line->map(TimeKeyType_Bone)) {
                if (auto* boneKey = dynamic_cast<BoneKey*>(key)) {
                    boneKey->resetCaches(*copy, *node);
                }
            }
        }
    }
    return copy;
}

void Project::setFileName(const QString& aFileName) {
    mFileName = aFileName;
    mResourceHolder.setRootPath(QFileInfo(aFileName).path());
}

TimeInfo Project::currentTimeInfo() const {
    TimeInfo time;
    time.frameRange = mAttribute.frameRange();
    time.fps = mAttribute.fps();
    time.loop = mAttribute.loop();
    time.frame = mAnimator.currentFrame();
    return time;
}

} // namespace core
