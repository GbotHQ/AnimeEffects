#include "ctrl/srt/srt_GroupTransformMode.h"

#include "core/TimeKeyExpans.h"
#include "ctrl/srt/srt_ContentBounds.h"
#include "ctrl/srt/srt_MovePosition.h"
#include "ctrl/srt/srt_Symbol.h"

namespace ctrl {
namespace srt {

namespace {

bool gestureKindForFocus(FocusType aFocus, GroupGestureKind& aKind) {
    switch (aFocus) {
    case FocusType_Trans:
        aKind = GroupGestureKind::Move;
        return true;
    case FocusType_Rotate:
        aKind = GroupGestureKind::Rotate;
        return true;
    case FocusType_Scale:
        aKind = GroupGestureKind::ScaleUniform;
        return true;
    case FocusType_ScaleX:
        aKind = GroupGestureKind::ScaleAxisX;
        return true;
    case FocusType_ScaleY:
        aKind = GroupGestureKind::ScaleAxisY;
        return true;
    default:
        return false;
    }
}

} // namespace

GroupTransformMode::GroupTransformMode(
    core::Project& aProject, const QVector<core::ObjectNode*>& aRoots,
    const SRTParam& aParam, UILogger& aUILogger,
    bool aHasPivotOverride, const QVector2D& aPivotOverrideWorld,
    std::function<void(const QVector2D&)> aPivotChanged
):
    mProject(aProject),
    mRoots(aRoots),
    mRootSkipped(),
    mParam(aParam),
    mUILogger(aUILogger),
    mSymbol(),
    mFocus(FocusType_TERM),
    mDragging(false),
    mPivotDragging(false),
    mHasPivotOverride(aHasPivotOverride),
    mPivotOverrideWorld(aPivotOverrideWorld),
    mPivotDragOffset(),
    mPivotDragStart(),
    mPivotChanged(std::move(aPivotChanged)),
    mNeedsReset(false),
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

void GroupTransformMode::updateParam(const SRTParam& aParam) {
    if (mDragging) {
        return;
    }
    mParam = aParam;
}

bool GroupTransformMode::anyWritable() const {
    for (int i = 0; i < mRoots.size(); ++i) {
        const bool skipped = i < mRootSkipped.size() ? mRootSkipped[i] : true;
        if (!skipped && !mGesture.isSkipped(mRoots[i])) {
            return true;
        }
    }
    return false;
}

void GroupTransformMode::buildSymbol(const core::CameraInfo& aCamera) {
    if (mDragging && mHasBaseFrame && mGesture.kind() != GroupGestureKind::Move) {
        // Rotation/scale happen about the fixed press pivot. Recomputing the
        // world AABB from the already-mutated roots would make the drawn box
        // and centre drift away from that pivot; keep the press frame while
        // the gesture is in flight.
        mAllSkipped = false;
        mSymbol.build(
            mBaseRect, mBaseFrames, aCamera,
            mHasPivotOverride ? &mPivotOverrideWorld : nullptr
        );
        return;
    }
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
    mSymbol.build(
        rect, frames, aCamera,
        mHasPivotOverride ? &mPivotOverrideWorld : nullptr
    );
}

void GroupTransformMode::captureBaseFrame() {
    const WorldBounds bounds = groupContentBounds(mRoots);
    mBaseRect = bounds.valid ? bounds.rect : QRectF();
    mBaseFrames.clear();
    mBaseFrames.reserve(mRoots.size());
    for (int i = 0; i < mRoots.size(); ++i) {
        core::ObjectNode* root = mRoots[i];
        if (!root || !root->timeLine()) {
            continue;
        }
        const ContentBounds content = contentBoundsForNode(*root);
        GroupRootFrame frame;
        frame.rect = content.rect;
        frame.world = content.world;
        frame.valid = content.valid;
        frame.skipped = i < mRootSkipped.size() ? mRootSkipped[i] : true;
        mBaseFrames.push_back(frame);
    }
    mHasBaseFrame = true;
}

Qt::CursorShape GroupTransformMode::cursorShape() const {
    return mSymbol.cursorShape(mFocus);
}

QCursor GroupTransformMode::cursor() const {
    if (mFocus == FocusType_Rotate) {
        return rotationCursor();
    }
    return QCursor(cursorShape());
}

bool GroupTransformMode::updateCursor(
    const core::CameraInfo& aCamera, const core::AbstractCursor& aCursor
) {
    buildSymbol(aCamera);
    bool mod = false;
    const bool pivotModifier = aCursor.modifiers().testFlag(Qt::AltModifier);

    if (aCursor.emitsLeftPressedEvent()) {
        mFocus = mSymbol.findFocus(aCursor.screenPos(), pivotModifier);
        if (mFocus == FocusType_Pivot) {
            if (!mAllSkipped) {
                mSuspend.construct(mProject);
                mPivotDragging = true;
                mPivotDragStart = mSymbol.pivotWorld();
                mPivotDragOffset = mPivotDragStart - aCursor.worldPos();
            } else {
                mFocus = FocusType_TERM;
            }
        } else {
            GroupGestureKind kind = GroupGestureKind::Move;
            if (gestureKindForFocus(mFocus, kind)
                && !mAllSkipped && anyWritable()) {
                mSuspend.construct(mProject);
                if (kind != GroupGestureKind::Move) {
                    captureBaseFrame();
                } else {
                    mHasBaseFrame = false;
                }
                if (mGesture.begin(
                        mProject, mParam, mRoots, kind, mSymbol.pivotWorld(),
                        aCursor.worldPos(), &mUILogger
                    )) {
                    mDragging = true;
                } else {
                    mSuspend.destruct();
                    mDragging = false;
                    mFocus = FocusType_TERM;
                    mHasBaseFrame = false;
                }
            } else if (mFocus != FocusType_TERM) {
                // Every root is skipped/invalid or the handle is degenerate: refuse.
                mFocus = FocusType_TERM;
            }
        }
        mod = true;
    } else if (aCursor.emitsLeftDraggedEvent()) {
        if (mPivotDragging) {
            const QVector2D nextPivot = aCursor.worldPos() + mPivotDragOffset;
            if (std::isfinite(nextPivot.x()) && std::isfinite(nextPivot.y())) {
                if (mHasPivotOverride
                    || (nextPivot - mPivotDragStart).lengthSquared() > 1.0e-10f) {
                    mHasPivotOverride = true;
                    mPivotOverrideWorld = nextPivot;
                    if (mPivotChanged) {
                        mPivotChanged(nextPivot);
                    }
                }
                mod = true;
            }
        } else if (mDragging) {
            const GroupTransformGesture::Result result = mGesture.drag(aCursor.worldPos());
            if (result == GroupTransformGesture::Result::Aborted) {
                mNeedsReset = true;
                clearState();
            }
            mod = true;
        }
    } else if (aCursor.emitsLeftReleasedEvent()) {
        if (mDragging || mPivotDragging) {
            clearState();
            mod = true;
        }
    } else {
        const FocusType prev = mFocus;
        mFocus = mSymbol.findFocus(aCursor.screenPos(), pivotModifier);
        mod = mFocus != prev;
    }
    return mod;
}

void GroupTransformMode::clearState() {
    mDragging = false;
    mPivotDragging = false;
    mFocus = FocusType_TERM;
    mHasBaseFrame = false;
    mBaseFrames.clear();
    mPivotDragOffset = QVector2D();
    mPivotDragStart = QVector2D();
    mGesture.end();
    mSuspend.destruct();
}

void GroupTransformMode::renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) {
    buildSymbol(aInfo.camera);
    mSymbol.draw(aInfo, aPainter, mFocus, mAllSkipped);
}

} // namespace srt
} // namespace ctrl
