#include "ctrl/srt/srt_GroupTranslateMode.h"

#include "ctrl/srt/srt_ContentBounds.h"

namespace ctrl {
namespace srt {

GroupTranslateMode::GroupTranslateMode(
    core::Project& aProject, const QVector<core::ObjectNode*>& aRoots,
    const SRTParam& aParam, UILogger& aUILogger
):
    mProject(aProject),
    mRoots(aRoots),
    mRootSkipped(),
    mParam(aParam),
    mUILogger(aUILogger),
    mSymbol(),
    mFocus(FocusType_TERM),
    mDragging(false),
    mAllSkipped(false),
    mGesture(),
    mSuspend() {
    for (core::ObjectNode* root : mRoots) {
        bool bound = false;
        bool singular = false;
        const bool skip = !root || !root->timeLine()
            || movePositionRootIsSkipped(*root->timeLine(), true, &bound, &singular);
        mRootSkipped.push_back(skip);
    }
    mAllSkipped = !mRootSkipped.isEmpty();
    for (bool skipped : mRootSkipped) {
        if (!skipped) {
            mAllSkipped = false;
            break;
        }
    }
}

void GroupTranslateMode::updateParam(const SRTParam& aParam) { mParam = aParam; }

bool GroupTranslateMode::anyWritable() const {
    for (int i = 0; i < mRoots.size(); ++i) {
        const bool skipped = i < mRootSkipped.size() ? mRootSkipped[i] : true;
        if (!skipped && !mGesture.isSkipped(mRoots[i])) {
            return true;
        }
    }
    return false;
}

void GroupTranslateMode::buildSymbol(const core::CameraInfo& aCamera) {
    const WorldBounds bounds = groupContentBounds(mRoots);
    QVector<GroupRootFrame> frames;
    frames.reserve(mRoots.size());
    bool anySkipped = false;
    bool anyWritableRoot = false;
    for (int i = 0; i < mRoots.size(); ++i) {
        core::ObjectNode* root = mRoots[i];
        if (!root || !root->timeLine()) {
            continue;
        }
        const ContentBounds content = contentBoundsForNode(*root);
        const bool staticSkipped = i < mRootSkipped.size() ? mRootSkipped[i] : true;
        const bool skipped = staticSkipped || mGesture.isSkipped(root);
        GroupRootFrame frame;
        frame.rect = content.rect;
        frame.world = content.world;
        frame.valid = content.valid;
        frame.skipped = skipped;
        frames.push_back(frame);
        if (skipped) {
            anySkipped = true;
        } else {
            anyWritableRoot = true;
        }
    }
    mAllSkipped = anySkipped && !anyWritableRoot;
    QRectF rect = bounds.valid ? bounds.rect : QRectF();
    mSymbol.build(rect, frames, aCamera);
}

Qt::CursorShape GroupTranslateMode::cursorShape() const {
    return mSymbol.cursorShape(mFocus);
}

QCursor GroupTranslateMode::cursor() const {
    return QCursor(cursorShape());
}

bool GroupTranslateMode::updateCursor(
    const core::CameraInfo& aCamera, const core::AbstractCursor& aCursor
) {
    buildSymbol(aCamera);
    bool mod = false;

    if (aCursor.emitsLeftPressedEvent()) {
        mFocus = mSymbol.findFocus(aCursor.screenPos(), false);
        if (mFocus == FocusType_Trans && !mAllSkipped && anyWritable()) {
            mSuspend.construct(mProject);
            if (mGesture.begin(
                    mProject, mParam, mRoots, aCursor.worldPos(), true, &mUILogger
                )) {
                mDragging = true;
            } else {
                mSuspend.destruct();
                mDragging = false;
                mFocus = FocusType_TERM;
            }
        } else if (mFocus == FocusType_Trans) {
            // Every root is skipped/invalid: refuse the gesture. The warning was
            // already logged when the target set was built.
            mFocus = FocusType_TERM;
        }
        mod = true;
    } else if (aCursor.emitsLeftDraggedEvent()) {
        if (mDragging) {
            mGesture.drag(aCursor.worldPos());
            mod = true;
        }
    } else if (aCursor.emitsLeftReleasedEvent()) {
        if (mDragging) {
            clearState();
            mod = true;
        }
    } else {
        const FocusType prev = mFocus;
        mFocus = mSymbol.findFocus(aCursor.screenPos(), false);
        mod = mFocus != prev;
    }
    return mod;
}

void GroupTranslateMode::clearState() {
    mDragging = false;
    mFocus = FocusType_TERM;
    mGesture.end();
    mSuspend.destruct();
}

void GroupTranslateMode::renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) {
    buildSymbol(aInfo.camera);
    mSymbol.draw(aInfo, aPainter, mFocus, mAllSkipped);
}

} // namespace srt
} // namespace ctrl
