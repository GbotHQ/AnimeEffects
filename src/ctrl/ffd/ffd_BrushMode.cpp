#include "cmnd/ScopedMacro.h"
#include "cmnd/BasicCommands.h"
#include "gl/Global.h"
#include "ctrl/TimeLineUtil.h"
#include "ctrl/BrushRing.h"
#include "ctrl/CmndName.h"
#include "ctrl/ffd/ffd_BrushMode.h"
#include "core/FFDKey.h"

using namespace core;

namespace ctrl {
namespace ffd {

    //-------------------------------------------------------------------------------------------------
    BrushMode::Status::Status(): state(State_Idle), commandRef() {}

    void BrushMode::Status::clear() {
        state = State_Idle;
        commandRef = nullptr;
    }

    bool BrushMode::Status::isDrawing() const { return state == State_Draw; }

    //-------------------------------------------------------------------------------------------------
    BrushMode::BrushMode(core::Project& aProject, Targets& aTargets):
        mProject(aProject), mTargets(aTargets), mParam(), mStatus(), mStroke(), mStrokeSmoothing(false) {}

    void BrushMode::updateParam(const FFDParam& aParam) {
        mParam = aParam;
        mParam.setType(aParam.type); // keeps brush.erase in step with the mode
    }

    bool BrushMode::updateCursor(const core::CameraInfo&, const core::AbstractCursor& aCursor) {
        mCursorValid = true;
        if (mStatus.state == State_Idle) {
            mCursorPos = aCursor.worldPos();

            if (aCursor.emitsLeftPressedEvent()) {
                mStatus.commandRef = nullptr;
                // The mode and the Shift override are decided AT THE PRESS, like the
                // Alt eyedropper: releasing or pressing Shift mid-stroke must not
                // change what the gesture is while stamps are still going out.
                const bool smoothing = mParam.type == FFDParam::Type_Smooth
                    || ((mParam.type == FFDParam::Type_Pencil
                         || mParam.type == FFDParam::Type_Eraser)
                        && aCursor.modifiers().testFlag(Qt::ShiftModifier));
                if (mParam.brush.radius > 0.0f && mTargets.hasValidTarget()) {
                    mStrokeSmoothing = smoothing;
                    mStatus.state = State_Draw;
                    // The shared stroke (ctrl/Brush.h) turns the press, the drags and
                    // the release into spaced stamps. One stamp here is one task, so a
                    // fast stroke is a continuous band instead of a row of dots.
                    mStroke.begin(
                        mParam.brush, aCursor.worldPos(), aCursor.pressure(),
                        [this](const BrushStamp& aStamp) { executeStamp(aStamp); }
                    );
                } else {
                    mStrokeSmoothing = false;
                }
            }
        } else if (mStatus.state == State_Draw) {
            mCursorPos = aCursor.worldPos();

            if (aCursor.emitsLeftDraggedEvent()) {
                mStroke.move(aCursor.worldPos(), aCursor.pressure());
            } else if (aCursor.emitsLeftReleasedEvent()) {
                mStroke.end();
                // THE LAST DRAG SAMPLES STILL BELONG TO THE OPEN COMMAND. Stamps are
                // drained once per frame, and the release can arrive before the paint
                // that would drain the final move; clearing the status first left those
                // stamps without a command, and the next frame opened a SECOND macro -
                // measured 2026-11-23 as one drag producing two commands (48 stamps then
                // 1), so one undo reverted only the fragment and left the stroke's keys
                // and deformation behind. The drain here is the remainder of this
                // stroke, and the mode still reports isEditing(), so the command's own
                // event cannot reset the editor inside this handler.
                flushPendingWork();
                mStatus.clear();
                mStrokeSmoothing = false;
            }
        }

        return true;
    }

    void BrushMode::renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) {
        if (!aInfo.cursorVisible || !mCursorValid)
            return;
        // ONE RING, whose state says what the tool is showing: the painted diameter at rest,
        // the HARD CORE while the Alt+right size/hardness dial is running (ctrl/BrushRing.h).
        // It used to draw both at once, which is the "outer and inner brush cursor" report.
        const bool smoothing = mParam.type == FFDParam::Type_Smooth || mStrokeSmoothing;
        paintBrushRing(
            aPainter,
            aInfo.camera.toScreenPos(mCursorPos).toPointF(),
            aInfo.camera.toScreenLength(mParam.brush.radius),
            mParam.brush.hardness,
            aInfo.brushDial,
            mStatus.isDrawing(),
            mParam.brush.erase && !smoothing,
            smoothing
        );
    }

    void BrushMode::flushPendingWork() {
        // THE BATCH: every stamp the frame's samples produced is executed here, in one pass over the
        // queue, after the pointer has been drained. Per-stamp execution inside the event handler
        // meant one transform-feedback pass (and one command rewrite) per sample, which is what made
        // a fast warping stroke collapse - the loop was busy in the GPU task, not reading the pointer.
        if (mQueuedStamps.isEmpty())
            return;
        QVector<BrushStamp> stamps = std::move(mQueuedStamps);
        mQueuedStamps.clear();
        for (const BrushStamp& stamp : stamps)
            executeStampNow(stamp);
    }


    bool BrushMode::executeStamp(const BrushStamp& aStamp) {
        mQueuedStamps.push_back(aStamp);
        return true;
    }


    bool BrushMode::executeStampNow(const BrushStamp& aStamp) {
        static const size_t kCopySize = 1024;

        // setup input buffers
        gl::Global::makeCurrent();

        // request gl task
        for (int i = 0; i < mTargets.size(); ++i) {
            auto task = mTargets[i]->task.data();
            ObjectNode* node = mTargets[i]->node;
            LayerMesh* mesh = mTargets[i]->keyOwner.getParentMesh(node);
            ffd::KeyOwner& owner = mTargets[i]->keyOwner;
            FFDKey* key = owner.key;
            XC_PTR_ASSERT(node);
            XC_PTR_ASSERT(mesh);
            XC_PTR_ASSERT(key);
            if (mesh->vertexCount() != key->data().count()) {
                key->data().allocAndWrite(key->data().positions(), mesh->vertexCount());
            }
            XC_ASSERT(mesh->vertexCount() == key->data().count());

            // set task type (the press-latched smooth decision wins over the stamp's
            // erase flag, so Shift in Erase also smooths instead of pulling back)
            task->setType(
                mStrokeSmoothing ? Task::Type_Smoother
                                 : (aStamp.erase ? Task::Type_Eraser : Task::Type_Deformer)
            );

            // write vertex positions
            task->writeSrc(node->timeLine()->current(), key->data().positions(), *mesh, mParam);

            // set brush
            task->setBrush(aStamp);

            // execute
            task->request();
        }

        // make commands
        {
            cmnd::Stack& stack = mProject.commandStack();
            const int frame = mProject.animator().currentFrame().get();

            if (!mStatus.commandRef) {
                cmnd::ScopedMacro macro(stack, CmndName::tr("Update FFD"));

                // set notifier
                auto notifier = new TimeLineUtil::Notifier(mProject);
                macro.grabListener(notifier);
                notifier->event().setType(TimeLineEvent::Type_PushKey);
                for (int i = 0; i < mTargets.size(); ++i) {
                    XC_PTR_ASSERT(mTargets[i]->node->timeLine());
                    notifier->event().pushTarget(*mTargets[i]->node, TimeKeyType_FFD, frame);
                }

                // push owns keys
                for (int i = 0; i < mTargets.size(); ++i) {
                    XC_PTR_ASSERT(mTargets[i]->keyOwner.key);

                    if (mTargets[i]->keyOwner.owns()) {
                        mTargets[i]->keyOwner.pushOwnsKey(stack, *mTargets[i]->node->timeLine(), frame);
                    }
                }

                // create deform command
                mStatus.commandRef = new ffd::MoveVertices();

                // push memory assign commands
                for (int i = 0; i < mTargets.size(); ++i) {
                    FFDKey* key = mTargets[i]->keyOwner.key;
                    ffd::Task* task = mTargets[i]->task.data();
                    XC_PTR_ASSERT(key->data().positions());
                    XC_PTR_ASSERT(task->dstMesh());

                    // wait end of task
                    task->finish();

                    mStatus.commandRef->push(
                        new cmnd::AssignMemory(key->data().positions(), task->dstMesh(), task->dstSize(), kCopySize)
                    );
                }

                // push deform command
                stack.push(mStatus.commandRef);
            } else {
                const bool modifiable = stack.isModifiable(mStatus.commandRef);
                TimeLineEvent event;
                event.setType(TimeLineEvent::Type_ChangeKeyValue);

                for (int i = 0; i < mTargets.size(); ++i) {
                    FFDKey* key = mTargets[i]->keyOwner.key;
                    (void)key;
                    ffd::Task* task = mTargets[i]->task.data();
                    ObjectNode& node = *mTargets[i]->node;

                    // wait end of task
                    task->finish();

                    if (modifiable) {
                        // modify value
                        auto assign = mStatus.commandRef->assign(i);
                        XC_ASSERT(assign->size() == task->dstSize());
                        XC_ASSERT(assign->target() == key->data().positions());
                        assign->modifyValue(task->dstMesh());

                        // push event target
                        event.pushTarget(node, TimeKeyType_FFD, frame);
                    }
                }

                // notify
                if (event.targets().size()) {
                    mProject.onTimeLineModified(event, false);
                }

                return modifiable;
            }
        }
        return true;
    }

    //-------------------------------------------------------------------------------------------------
    void BrushMode::cancel()
    {
        mStroke.end();
        mStatus.clear();
        mStrokeSmoothing = false;
    }

} // namespace ffd
} // namespace ctrl
