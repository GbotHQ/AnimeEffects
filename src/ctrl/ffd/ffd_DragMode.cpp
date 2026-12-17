#include <algorithm>
#include <cmath>
#include <cstring>
#include <QLineF>
#include <QPainter>
#include <QPainterPath>
#include "cmnd/ScopedMacro.h"
#include "cmnd/BasicCommands.h"
#include "core/FFDKey.h"
#include "core/TimeKeyExpans.h"
#include "ctrl/CmndName.h"
#include "ctrl/TimeLineUtil.h"
#include "ctrl/FFDEditor.h"
#include "ctrl/ffd/ffd_DragMode.h"
#include "ctrl/ffd/ffd_PositionsCommand.h"
#include "ctrl/ffd/ffd_Selection.h"
#include "ctrl/ffd/ffd_Space.h"
#include "gui/theme/Colors.h"

using namespace core;

namespace ctrl {
namespace ffd {

namespace {

static const float kHitRadius = 12.0f;
static const float kClickThreshold = 3.0f;
static const float kHandleHit = 5.5f;
static const float kPivotHit = 6.5f;
static const float kFalloffRingDefaultMin = 0.0f;

QColor withAlpha(QColor aColor, float aAlpha) {
    aColor.setAlphaF(std::max(0.0f, std::min(1.0f, aAlpha)));
    return aColor;
}

QString compactNumber(double aValue) {
    QString text = QString::number(aValue, 'f', 2);
    if (text.contains(QLatin1Char('.'))) {
        while (text.endsWith(QLatin1Char('0')))
            text.chop(1);
        if (text.endsWith(QLatin1Char('.')))
            text.chop(1);
    }
    if (text == QLatin1String("-0"))
        text = QStringLiteral("0");
    return text;
}

float safeRatio(float aNum, float aDen) {
    if (std::fabs(aDen) < 1.0e-4f)
        return 1.0f;
    const float ratio = aNum / aDen;
    if (std::fabs(ratio) < 0.02f)
        return ratio < 0.0f ? -0.02f : 0.02f;
    return ratio;
}

QPointF rotatePoint(const QPointF& aPoint, const QPointF& aCenter, double aRadians) {
    const double c = std::cos(aRadians);
    const double s = std::sin(aRadians);
    const QPointF d = aPoint - aCenter;
    return QPointF(aCenter.x() + c * d.x() - s * d.y(),
                   aCenter.y() + s * d.x() + c * d.y());
}

} // namespace

DragMode::DragMode(FFDEditor& aEditor)
    : mEditor(aEditor),
      mProject(aEditor.project()),
      mTargets(aEditor.targets()),
      mParam(aEditor.param()) {}

void DragMode::updateParam(const FFDParam& aParam) { mParam = aParam; }

bool DragMode::isEditing() const {
    return mState == State_PointDrag || mState == State_Transform || mState == State_Pivot;
}

void DragMode::notify() { mEditor.notifyStateChanged(); }

void DragMode::clearState() {
    mState = State_Idle;
    mHover = HitPoint();
    mHoverFocus = Focus_None;
    mActiveHit = HitPoint();
    mBasePositions.clear();
    mGestureWeights.clear();
    mTouched.clear();
    mOwnedTargets.clear();
    mCommand = nullptr;
    mCommandStarted = false;
    mFocus = Focus_None;
    mPressFrame = FrameInfo();
    mHudText.clear();
    mMarqueePoints.clear();
    mRotateAccum = 0.0;
    mRotateLastVec = QVector2D();
    mLastWorldDelta = QVector2D();
    mAxisLocked = false;
    mSnapped = false;
}

QPointF DragMode::vertexScreen(const core::CameraInfo& aCamera, int aTarget, int aVertex) const {
    if (aTarget < 0 || aTarget >= mTargets.size())
        return QPointF();
    Target* target = mTargets.at(aTarget);
    if (!target || !target->space || !target->keyOwner.key)
        return QPointF();
    const core::FFDKey* key = target->keyOwner.key;
    if (aVertex < 0 || aVertex >= key->data().count())
        return QPointF();
    const QVector2D world = target->space->worldPoint(aVertex, key->data().positions()[aVertex]);
    return aCamera.toScreenPos(world).toPointF();
}

QVector2D DragMode::vertexWorld(int aTarget, int aVertex) const {
    if (aTarget < 0 || aTarget >= mTargets.size())
        return QVector2D();
    Target* target = mTargets.at(aTarget);
    if (!target || !target->space || !target->keyOwner.key)
        return QVector2D();
    const core::FFDKey* key = target->keyOwner.key;
    if (aVertex < 0 || aVertex >= key->data().count())
        return QVector2D();
    return target->space->worldPoint(aVertex, key->data().positions()[aVertex]);
}

DragMode::HitPoint DragMode::findNearestPoint(
    const core::CameraInfo& aCamera, const QPointF& aScreenPos
) const {
    HitPoint best;
    float bestDepth = 0.0f;
    const float tieEpsilon = 0.25f;
    for (int ti = 0; ti < mTargets.size(); ++ti) {
        Target* target = mTargets.at(ti);
        if (!target || !target->node || !target->space || !target->keyOwner.key)
            continue;
        const core::FFDKey* key = target->keyOwner.key;
        const int count = key->data().count();
        const gl::Vector3* positions = key->data().positions();
        const float depth = target->node->timeLine()
            ? target->node->timeLine()->current().worldDepth() : 0.0f;
        for (int vi = 0; vi < count; ++vi) {
            const QVector2D world = target->space->worldPoint(vi, positions[vi]);
            const QPointF screen = aCamera.toScreenPos(world).toPointF();
            const float distance = float(QLineF(screen, aScreenPos).length());
            if (distance > kHitRadius)
                continue;
            bool better = false;
            if (!best.valid() || distance < best.distance - tieEpsilon) {
                better = true;
            } else if (std::fabs(distance - best.distance) <= tieEpsilon) {
                // Visual frontmost wins a tie: higher world depth, then the
                // earlier document-order target (which is drawn on top at equal
                // depth), then the nearer point within that layer.
                if (ti == best.target) {
                    better = distance < best.distance;
                } else if (depth > bestDepth + 1.0e-5f) {
                    better = true;
                } else if (std::fabs(depth - bestDepth) <= 1.0e-5f && ti < best.target) {
                    better = true;
                }
            }
            if (better) {
                best.target = ti;
                best.vertex = vi;
                best.distance = distance;
                bestDepth = depth;
            }
        }
    }
    return best;
}

DragMode::FrameInfo DragMode::computeFrame(const core::CameraInfo& aCamera) const {
    FrameInfo frame;
    QVector<QPointF> explicitPoints;
    const SelectionState& selection = mEditor.selection();
    for (int ti = 0; ti < mTargets.size() && ti < selection.targets.size(); ++ti) {
        const SelectionTarget& st = selection.targets.at(ti);
        for (int vi = 0; vi < st.selected.size(); ++vi) {
            if (!st.selected.at(vi))
                continue;
            const QPointF p = vertexScreen(aCamera, ti, vi);
            if (!p.isNull() || st.vertexCount > 0)
                explicitPoints.push_back(p);
        }
    }
    if (explicitPoints.size() < 2)
        return frame;

    double minX = explicitPoints.first().x();
    double maxX = minX;
    double minY = explicitPoints.first().y();
    double maxY = minY;
    for (const QPointF& p : explicitPoints) {
        minX = std::min(minX, p.x());
        maxX = std::max(maxX, p.x());
        minY = std::min(minY, p.y());
        maxY = std::max(maxY, p.y());
    }
    frame.valid = true;
    frame.min = QPointF(minX, minY);
    frame.max = QPointF(maxX, maxY);
    frame.topMid = QPointF((minX + maxX) * 0.5, minY);
    frame.bottomMid = QPointF((minX + maxX) * 0.5, maxY);
    frame.leftMid = QPointF(minX, (minY + maxY) * 0.5);
    frame.rightMid = QPointF(maxX, (minY + maxY) * 0.5);
    const double g = kFrameHandleGap;
    frame.topLeft = frame.min + QPointF(-g, -g);
    frame.topRight = QPointF(frame.max.x() + g, frame.min.y() - g);
    frame.bottomLeft = QPointF(frame.min.x() - g, frame.max.y() + g);
    frame.bottomRight = frame.max + QPointF(g, g);
    frame.topEdge = frame.topMid + QPointF(0.0, -g);
    frame.bottomEdge = frame.bottomMid + QPointF(0.0, g);
    frame.leftEdge = frame.leftMid + QPointF(-g, 0.0);
    frame.rightEdge = frame.rightMid + QPointF(g, 0.0);
    frame.knob = frame.topMid + QPointF(0.0, -kRotationKnobOffset);

    if (selection.hasPivot) {
        frame.pivot = aCamera.toScreenPos(selection.pivotWorld).toPointF();
        frame.hasPivot = true;
    } else {
        QVector2D centroid;
        if (selectionCentroid(selection, mTargets, centroid)) {
            frame.pivot = aCamera.toScreenPos(centroid).toPointF();
            frame.hasPivot = true;
        }
    }
    return frame;
}

DragMode::Focus DragMode::hitFrame(const FrameInfo& aFrame, const QPointF& aScreenPos) const {
    if (!aFrame.valid)
        return Focus_None;
    auto near = [&](const QPointF& aPoint, float aRadius) {
        return QLineF(aPoint, aScreenPos).length() <= aRadius;
    };
    if (near(aFrame.knob, kHandleHit))
        return Focus_Rotate;
    const QPointF corners[4] = {aFrame.topLeft, aFrame.topRight,
                                aFrame.bottomRight, aFrame.bottomLeft};
    const Focus cornerFocus[4] = {Focus_CornerTL, Focus_CornerTR, Focus_CornerBR, Focus_CornerBL};
    for (int i = 0; i < 4; ++i) {
        if (near(corners[i], kHandleHit))
            return cornerFocus[i];
    }
    if (near(aFrame.topEdge, kHandleHit)) return Focus_EdgeTop;
    if (near(aFrame.bottomEdge, kHandleHit)) return Focus_EdgeBottom;
    if (near(aFrame.leftEdge, kHandleHit)) return Focus_EdgeLeft;
    if (near(aFrame.rightEdge, kHandleHit)) return Focus_EdgeRight;
    if (aFrame.hasPivot && near(aFrame.pivot, kPivotHit))
        return Focus_Pivot;
    const QRectF rect(aFrame.min, aFrame.max);
    if (rect.normalized().contains(aScreenPos))
        return Focus_FrameBody;
    return Focus_None;
}

void DragMode::snapshotGesture() {
    mBasePositions.clear();
    mGestureWeights.clear();
    mTouched.clear();
    mOwnedTargets.clear();
    mCommand = nullptr;
    mCommandStarted = false;

    const SelectionState& selection = mEditor.selection();
    for (int ti = 0; ti < mTargets.size(); ++ti) {
        Target* target = mTargets.at(ti);
        QVector<gl::Vector3> base;
        QVector<float> weights;
        if (target && target->node && target->node->timeLine() && target->keyOwner.key) {
            core::LayerMesh* mesh = target->node->timeLine()->current().ffdMesh();
            core::FFDKey* key = target->keyOwner.key;
            const int count = mesh ? mesh->vertexCount() : 0;
            if (mesh && key->data().count() == count) {
                base.resize(count);
                const gl::Vector3* pos = key->data().positions();
                for (int i = 0; i < count; ++i)
                    base[i] = pos[i];
                weights.fill(0.0f, count);
                if (ti < selection.targets.size()) {
                    const SelectionTarget& st = selection.targets.at(ti);
                    for (int i = 0; i < count && i < st.weights.size(); ++i)
                        weights[i] = st.weights.at(i);
                }
            }
        }
        mBasePositions.push_back(base);
        mGestureWeights.push_back(weights);
        bool touched = false;
        for (float w : weights) {
            if (w > 1.0e-6f) { touched = true; break; }
        }
        if (touched)
            mTouched.push_back(ti);
    }
}

void DragMode::selectPointClick(
    const core::CameraInfo&, const HitPoint& aHit, Qt::KeyboardModifiers aModifiers
) {
    SelectionState& selection = mEditor.selection();
    if (aHit.target < 0 || aHit.target >= selection.targets.size())
        return;
    SelectionTarget& st = selection.targets[aHit.target];
    if (aHit.vertex < 0 || aHit.vertex >= st.vertexCount)
        return;
    if (st.selected.size() != st.vertexCount) st.selected.fill(0, st.vertexCount);
    if (st.muted.size() != st.vertexCount) st.muted.fill(0, st.vertexCount);

    const bool shift = aModifiers.testFlag(Qt::ShiftModifier);
    const bool ctrl = aModifiers.testFlag(Qt::ControlModifier);
    const bool wasSelected = st.selected.at(aHit.vertex) != 0;

    if (ctrl) {
        if (wasSelected) {
            st.selected[aHit.vertex] = 0;
            st.muted[aHit.vertex] = 1;
            for (int i = selection.pointSources.size() - 1; i >= 0; --i) {
                if (selection.pointSources.at(i) == VertexRef{aHit.target, aHit.vertex})
                    selection.pointSources.removeAt(i);
            }
            // Do not keep a falloff/active ring anchored to a point that is no
            // longer selected: move the active reference to another selected
            // point (or clear it when the selection became empty).
            if (selection.activeTarget == aHit.target
                && selection.activeVertex == aHit.vertex) {
                selection.activeVertex = -1;
                for (int ti = 0; ti < selection.targets.size(); ++ti) {
                    const SelectionTarget& candidate = selection.targets.at(ti);
                    int firstSelected = -1;
                    for (int vi = 0; vi < candidate.selected.size(); ++vi) {
                        if (candidate.selected.at(vi)) { firstSelected = vi; break; }
                    }
                    if (firstSelected >= 0) {
                        selection.activeTarget = ti;
                        selection.activeVertex = firstSelected;
                        break;
                    }
                }
            }
        } else {
            st.selected[aHit.vertex] = 1;
            st.muted[aHit.vertex] = 0;
            const VertexRef ref{aHit.target, aHit.vertex};
            if (!selection.pointSources.contains(ref))
                selection.pointSources.push_back(ref);
            selection.activeTarget = aHit.target;
            selection.activeVertex = aHit.vertex;
        }
    } else if (shift) {
        if (!wasSelected) {
            st.selected[aHit.vertex] = 1;
            st.muted[aHit.vertex] = 0;
            const VertexRef ref{aHit.target, aHit.vertex};
            if (!selection.pointSources.contains(ref))
                selection.pointSources.push_back(ref);
        }
        selection.activeTarget = aHit.target;
        selection.activeVertex = aHit.vertex;
    } else {
        // Plain click on an unselected point replaces; on a selected point keeps.
        if (!wasSelected) {
            selection.clearGeometry();
            SelectionTarget& fresh = selection.targets[aHit.target];
            fresh.selected[aHit.vertex] = 1;
            fresh.muted[aHit.vertex] = 0;
            selection.pointSources.push_back(VertexRef{aHit.target, aHit.vertex});
        }
        selection.activeTarget = aHit.target;
        selection.activeVertex = aHit.vertex;
    }

    mEditor.recomputeSelectionWeights();
    selection.pivotManual = false;
    mEditor.updateSelectionPivot(false);
    notify();
}

void DragMode::applyPolygonSelection(
    const QVector<QVector2D>& aWorldPolygon, Qt::KeyboardModifiers aModifiers
) {
    if (aWorldPolygon.size() < 3)
        return;
    SelectionState& selection = mEditor.selection();
    const bool shift = aModifiers.testFlag(Qt::ShiftModifier);
    const bool ctrl = aModifiers.testFlag(Qt::ControlModifier);

    bool anySelectedInside = false;
    if (ctrl) {
        for (int ti = 0; ti < selection.targets.size() && ti < mTargets.size(); ++ti) {
            const SelectionTarget& st = selection.targets.at(ti);
            for (int vi = 0; vi < st.selected.size(); ++vi) {
                if (!st.selected.at(vi))
                    continue;
                const QVector2D world = vertexWorld(ti, vi);
                if (pointInPolygon(aWorldPolygon, world)) {
                    anySelectedInside = true;
                    break;
                }
            }
            if (anySelectedInside)
                break;
        }
    }

    if (!shift && !ctrl) {
        selection.clearGeometry();
    }
    if (ctrl && anySelectedInside) {
        for (int ti = 0; ti < selection.targets.size() && ti < mTargets.size(); ++ti) {
            SelectionTarget& st = selection.targets[ti];
            if (st.selected.size() != st.vertexCount) st.selected.fill(0, st.vertexCount);
            if (st.muted.size() != st.vertexCount) st.muted.fill(0, st.vertexCount);
            for (int vi = 0; vi < st.vertexCount; ++vi) {
                if (!pointInPolygon(aWorldPolygon, vertexWorld(ti, vi)))
                    continue;
                st.selected[vi] = 0;
                st.muted[vi] = 1;
                for (int i = selection.pointSources.size() - 1; i >= 0; --i) {
                    if (selection.pointSources.at(i) == VertexRef{ti, vi})
                        selection.pointSources.removeAt(i);
                }
            }
        }
    } else {
        PolygonSource source;
        source.world = aWorldPolygon;
        selection.polygons.push_back(source);
        for (int ti = 0; ti < selection.targets.size() && ti < mTargets.size(); ++ti) {
            SelectionTarget& st = selection.targets[ti];
            if (st.selected.size() != st.vertexCount) st.selected.fill(0, st.vertexCount);
            if (st.muted.size() != st.vertexCount) st.muted.fill(0, st.vertexCount);
            for (int vi = 0; vi < st.vertexCount; ++vi) {
                if (!pointInPolygon(aWorldPolygon, vertexWorld(ti, vi)))
                    continue;
                st.selected[vi] = 1;
                st.muted[vi] = 0;
            }
        }
    }

    // Active layer: the first target with any selected point (or the first target).
    selection.activeVertex = -1;
    selection.activeTarget = selection.targets.isEmpty() ? -1 : 0;
    for (int ti = 0; ti < selection.targets.size(); ++ti) {
        const SelectionTarget& st = selection.targets.at(ti);
        bool any = false;
        for (quint8 s : st.selected) {
            if (s) { any = true; break; }
        }
        if (any) { selection.activeTarget = ti; break; }
    }
    mEditor.recomputeSelectionWeights();
    selection.pivotManual = false;
    mEditor.updateSelectionPivot(false);
    notify();
}

void DragMode::updateHud(
    const QVector2D& aDelta, double aAngle, double aScale, bool aAxisLock,
    bool aSnap, bool aIsRotate, bool aIsScale
) {
    QString text;
    if (aIsRotate) {
        text = QStringLiteral("Δ %1°").arg(compactNumber(aAngle));
    } else if (aIsScale) {
        text = QStringLiteral("Scale %1x").arg(compactNumber(aScale));
    } else {
        text = QStringLiteral("Δx %1 px  Δy %2 px")
                   .arg(compactNumber(aDelta.x()), compactNumber(aDelta.y()));
    }
    if (aAxisLock)
        text += mShiftAxisX ? QStringLiteral("  [X]") : QStringLiteral("  [Y]");
    if (aSnap)
        text += QStringLiteral("  [snap]");
    mHudText = text;
}

void DragMode::computeAfterPositions(
    const core::CameraInfo& aCamera, const QPointF& aScreenPos,
    Qt::KeyboardModifiers aModifiers, QVector<QVector<gl::Vector3>>& aAfter
) {
    aAfter.clear();
    aAfter.reserve(mTargets.size());
    for (int ti = 0; ti < mTargets.size(); ++ti) {
        if (ti < mBasePositions.size())
            aAfter.push_back(mBasePositions.at(ti));
        else
            aAfter.push_back(QVector<gl::Vector3>());
    }
    if (mTouched.isEmpty())
        return;

    const Focus effectiveFocus = (mState == State_PointDrag) ? Focus_FrameBody : mFocus;
    const bool isMove = effectiveFocus == Focus_FrameBody;
    const bool isRotate = effectiveFocus == Focus_Rotate;
    const bool isScale = !isMove && !isRotate
        && (effectiveFocus == Focus_CornerTL || effectiveFocus == Focus_CornerTR
            || effectiveFocus == Focus_CornerBL || effectiveFocus == Focus_CornerBR
            || effectiveFocus == Focus_EdgeTop || effectiveFocus == Focus_EdgeBottom
            || effectiveFocus == Focus_EdgeLeft || effectiveFocus == Focus_EdgeRight);

    const bool shift = aModifiers.testFlag(Qt::ShiftModifier);
    const bool ctrl = aModifiers.testFlag(Qt::ControlModifier);

    QVector2D moveWorldDelta;
    double scaleX = 1.0;
    double scaleY = 1.0;
    double rotateRadians = 0.0;

    if (isMove) {
        QVector2D worldDelta;
        if (shift) {
            const QVector2D screenDelta = QVector2D(aScreenPos - mPressScreen);
            mShiftAxisX = std::fabs(screenDelta.x()) >= std::fabs(screenDelta.y());
            QVector2D locked = screenDelta;
            if (mShiftAxisX)
                locked.setY(0.0f);
            else
                locked.setX(0.0f);
            worldDelta = aCamera.toWorldVector(locked);
            mAxisLocked = true;
        } else {
            worldDelta = aCamera.toWorldPos(QVector2D(aScreenPos)) - mPressWorld;
            mAxisLocked = false;
        }
        mSnapped = ctrl;
        if (ctrl) {
            // Ctrl snaps the WORLD/document delta to whole document pixels,
            // independent of each target's local scale/rotation.
            worldDelta.setX(float(std::round(worldDelta.x())));
            worldDelta.setY(float(std::round(worldDelta.y())));
        }
        moveWorldDelta = worldDelta;
        mLastWorldDelta = worldDelta;
        updateHud(worldDelta, 0.0, 1.0, mAxisLocked, mSnapped, false, false);
    } else if (isRotate) {
        const QVector2D curVec(aScreenPos - mPivotScreen);
        if (curVec.length() > 1.0f && mRotateLastVec.length() > 1.0f) {
            const float cross = mRotateLastVec.x() * curVec.y() - mRotateLastVec.y() * curVec.x();
            const float dot = QVector2D::dotProduct(mRotateLastVec, curVec);
            mRotateAccum += double(std::atan2(cross, dot));
            mRotateLastVec = curVec;
        }
        double angle = mRotateAccum;
        if (shift) {
            const double step = M_PI / 12.0; // 15 degrees
            angle = std::round(angle / step) * step;
        }
        rotateRadians = angle;
        updateHud(QVector2D(), angle * 180.0 / M_PI, 1.0, false, shift, true, false);
    } else if (isScale) {
        const QPointF curVec = aScreenPos - mPivotScreen;
        const double pressX = mScalePressVec.x();
        const double pressY = mScalePressVec.y();
        double fx = 1.0;
        double fy = 1.0;
        if (effectiveFocus == Focus_EdgeLeft || effectiveFocus == Focus_EdgeRight) {
            fx = safeRatio(float(curVec.x()), float(pressX));
            if (shift) fy = fx;
        } else if (effectiveFocus == Focus_EdgeTop || effectiveFocus == Focus_EdgeBottom) {
            fy = safeRatio(float(curVec.y()), float(pressY));
            if (shift) fx = fy;
        } else {
            const double pressLen = std::hypot(pressX, pressY);
            const double curLen = std::hypot(curVec.x(), curVec.y());
            const double factor = pressLen > 1.0e-4 ? std::max(0.02, curLen / pressLen) : 1.0;
            fx = factor;
            fy = factor;
        }
        scaleX = fx;
        scaleY = fy;
        const double shownScale = (effectiveFocus == Focus_EdgeLeft || effectiveFocus == Focus_EdgeRight)
            ? scaleX : (effectiveFocus == Focus_EdgeTop || effectiveFocus == Focus_EdgeBottom)
                           ? scaleY : scaleX;
        updateHud(QVector2D(), 0.0, shownScale, false, shift, false, true);
    }

    for (int ti : mTouched) {
        if (ti < 0 || ti >= mTargets.size() || ti >= mBasePositions.size())
            continue;
        Target* target = mTargets.at(ti);
        if (!target || !target->space)
            continue;
        WorldSpace* space = target->space.get();
        const QVector<gl::Vector3>& base = mBasePositions.at(ti);
        const QVector<float>& weights = mGestureWeights.value(ti);
        QVector<gl::Vector3>& after = aAfter[ti];
        for (int vi = 0; vi < base.size() && vi < weights.size(); ++vi) {
            const float w = weights.at(vi);
            if (w <= 0.0f)
                continue;
            const gl::Vector3& p0 = base.at(vi);
            const QVector2D w0 = space->worldPoint(vi, p0);
            QVector2D delta;
            if (isMove) {
                delta = moveWorldDelta * w;
            } else {
                const QPointF s0 = aCamera.toScreenPos(w0).toPointF();
                QPointF s1;
                if (isRotate) {
                    s1 = rotatePoint(s0, mPivotScreen, rotateRadians);
                } else {
                    const QPointF d = s0 - mPivotScreen;
                    s1 = mPivotScreen + QPointF(d.x() * scaleX, d.y() * scaleY);
                }
                const QVector2D w1 = aCamera.toWorldPos(QVector2D(s1));
                delta = (w1 - w0) * w;
            }
            QVector2D contentDelta;
            if (!space->worldDeltaToContent(vi, delta, contentDelta))
                continue;
            after[vi].x = p0.x + contentDelta.x();
            after[vi].y = p0.y + contentDelta.y();
            after[vi].z = p0.z;
        }
    }
    mHudPos = aScreenPos;
}

void DragMode::ensureCommand(const QVector<QVector<gl::Vector3>>& aAfter) {
    if (mTouched.isEmpty())
        return;
    // Do not create a command or key just to write identical positions.
    bool changed = false;
    for (int ti : mTouched) {
        if (ti >= mBasePositions.size() || ti >= aAfter.size())
            continue;
        const QVector<gl::Vector3>& before = mBasePositions.at(ti);
        const QVector<gl::Vector3>& after = aAfter.at(ti);
        if (before.size() != after.size()) { changed = true; break; }
        for (int vi = 0; vi < before.size(); ++vi) {
            if (before.at(vi).x != after.at(vi).x || before.at(vi).y != after.at(vi).y
                || before.at(vi).z != after.at(vi).z) {
                changed = true;
                break;
            }
        }
        if (changed)
            break;
    }
    if (!changed)
        return;

    cmnd::Stack& stack = mProject.commandStack();
    const int frame = mEditor.currentFrame();
    bool anyOwned = false;
    for (int ti : mTouched) {
        if (ti >= 0 && ti < mTargets.size() && mTargets.at(ti)
            && mTargets.at(ti)->keyOwner.owns()) {
            anyOwned = true;
        }
    }

    {
        cmnd::ScopedMacro macro(
            stack, mState == State_Transform && (mFocus == Focus_Rotate)
                       ? CmndName::tr("Rotate FFD points")
                   : mState == State_Transform
                       ? CmndName::tr("Scale FFD points")
                       : CmndName::tr("Move FFD points")
        );
        auto* notifier = new TimeLineUtil::Notifier(mProject);
        notifier->event().setType(anyOwned ? core::TimeLineEvent::Type_PushKey
                                           : core::TimeLineEvent::Type_ChangeKeyValue);
        for (int ti : mTouched) {
            Target* target = mTargets.at(ti);
            if (target && target->node && target->node->timeLine()) {
                notifier->event().pushTarget(*target->node, core::TimeKeyType_FFD, frame);
            }
        }
        macro.grabListener(notifier);

        mOwnedTargets.clear();
        for (int ti : mTouched) {
            Target* target = mTargets.at(ti);
            if (!target || !target->node || !target->node->timeLine())
                continue;
            if (target->keyOwner.owns()) {
                target->keyOwner.pushOwnsKey(stack, *target->node->timeLine(), frame);
                mOwnedTargets.push_back(ti);
            }
        }

        auto* command = new PositionsCommand();
        for (int ti : mTouched) {
            Target* target = mTargets.at(ti);
            if (!target || !target->keyOwner.key)
                continue;
            command->add(*target->keyOwner.key, mBasePositions.at(ti), aAfter.at(ti));
        }
        if (command->count() == 0) {
            delete command;
            mCommandStarted = false;
            return;
        }
        stack.push(command);
        mCommand = command;
        mCommandStarted = true;
    }
    notify();
}

void DragMode::applyGesture(
    const core::CameraInfo& aCamera, const QPointF& aScreenPos,
    Qt::KeyboardModifiers aModifiers
) {
    QVector<QVector<gl::Vector3>> after;
    computeAfterPositions(aCamera, aScreenPos, aModifiers, after);
    cmnd::Stack& stack = mProject.commandStack();
    if (!mCommand) {
        ensureCommand(after);
        return;
    }
    if (!stack.isModifiable(mCommand)) {
        // An external history change broke the edit: do not resurrect it.
        mCommand = nullptr;
        mCommandStarted = false;
        return;
    }
    for (int entry = 0; entry < mTouched.size() && entry < mCommand->count(); ++entry) {
        const int ti = mTouched.at(entry);
        if (ti >= 0 && ti < after.size())
            mCommand->modify(entry, after.at(ti));
    }
    const int frame = mEditor.currentFrame();
    core::TimeLineEvent event;
    event.setType(core::TimeLineEvent::Type_ChangeKeyValue);
    for (int ti : mTouched) {
        Target* target = mTargets.at(ti);
        if (target && target->node && target->node->timeLine())
            event.pushTarget(*target->node, core::TimeKeyType_FFD, frame);
    }
    if (event.targets().size())
        mProject.onTimeLineModified(event, false);
}

void DragMode::discardCommand(bool aRestoreSelection) {
    const bool hadCommand = mCommandStarted;
    mCommand = nullptr;
    mCommandStarted = false;
    if (hadCommand && mProject.commandStack().discardLastCommand()) {
        const int frame = mEditor.currentFrame();
        for (int ti : mOwnedTargets) {
            if (ti < 0 || ti >= mTargets.size())
                continue;
            Target* target = mTargets.at(ti);
            if (!target || !target->node || !target->node->timeLine())
                continue;
            core::TimeLine* line = target->node->timeLine();
            core::LayerMesh* mesh = line->current().ffdMesh();
            core::TimeKey* areaKey = line->current().ffdMeshParent();
            if (!mesh || !areaKey || mesh->vertexCount() <= 0)
                continue;
            target->keyOwner.createKey(*line, *mesh, areaKey, frame);
            // createKey copies line->current().ffd(), which can be a stale
            // post-frame blend of the cancelled drag. Restore the press-time
            // displayed shape into the temporary owned key explicitly.
            core::FFDKey* key = target->keyOwner.key;
            if (key && ti < mBasePositions.size()
                && key->data().count() == mBasePositions.at(ti).size()
                && !mBasePositions.at(ti).isEmpty()) {
                std::memcpy(
                    key->data().positions(), mBasePositions.at(ti).constData(),
                    sizeof(gl::Vector3) * size_t(mBasePositions.at(ti).size())
                );
            }
        }
    }
    mOwnedTargets.clear();
    if (aRestoreSelection) {
        mEditor.selection() = mPreSelection;
        mEditor.recomputeSelectionWeights();
    } else {
        mEditor.recomputeSelectionWeights();
        if (!mEditor.selection().pivotManual)
            mEditor.updateSelectionPivot(false);
    }
}

void DragMode::finishGesture(bool aCommit) {
    if (!aCommit) {
        discardCommand(true);
        clearState();
        notify();
        return;
    }
    if (mCommandStarted) {
        // A drag whose final shape equals the press shape (net zero within
        // float noise, e.g. a rotate/scale detour back to the press point)
        // leaves no command and no key.
        bool changed = false;
        if (mCommand) {
            for (int i = 0; i < mCommand->count(); ++i) {
                const QVector<gl::Vector3>& before = mCommand->beforeAt(i);
                const QVector<gl::Vector3>& after = mCommand->afterAt(i);
                if (before.size() != after.size()) {
                    changed = true;
                    break;
                }
                for (int vi = 0; vi < before.size(); ++vi) {
                    if (std::fabs(before.at(vi).x - after.at(vi).x) > 1.0e-5f
                        || std::fabs(before.at(vi).y - after.at(vi).y) > 1.0e-5f
                        || std::fabs(before.at(vi).z - after.at(vi).z) > 1.0e-5f) {
                        changed = true;
                        break;
                    }
                }
                if (changed)
                    break;
            }
        }
        if (!changed) {
            discardCommand(false);
        } else {
            mEditor.recomputeSelectionWeights();
            if (!mEditor.selection().pivotManual)
                mEditor.updateSelectionPivot(false);
        }
    }
    clearState();
    notify();
}

bool DragMode::cancelEdit() {
    if (mState == State_Idle)
        return false;
    if (mState == State_Pivot) {
        mEditor.selection().pivotWorld = mPreSelection.pivotWorld;
        mEditor.selection().hasPivot = mPreSelection.hasPivot;
        mEditor.selection().pivotManual = mPreSelection.pivotManual;
        clearState();
        notify();
        return true;
    }
    if (mState == State_PointDrag || mState == State_Transform) {
        discardCommand(true);
        clearState();
        notify();
        return true;
    }
    // Click / marquee: the selection was either changed on press or not applied
    // yet; restore the pre-press selection exactly.
    mEditor.selection() = mPreSelection;
    mEditor.recomputeSelectionWeights();
    clearState();
    notify();
    return true;
}

bool DragMode::updateCursor(
    const core::CameraInfo& aCamera, const core::AbstractCursor& aCursor
) {
    const QPointF screenPos = aCursor.screenPos().toPointF();
    const QVector2D worldPos = aCursor.worldPos();
    mCurrentScreen = screenPos;
    mCurrentWorld = worldPos;

    auto stateChanged = [](const HitPoint& aPrev, const HitPoint& aNext) {
        return aPrev.target != aNext.target || aPrev.vertex != aNext.vertex;
    };

    if (mState == State_Idle) {
        const HitPoint prevHover = mHover;
        const Focus prevHoverFocus = mHoverFocus;
        mHover = HitPoint();
        mHoverFocus = Focus_None;

        if (aCursor.emitsLeftPressedEvent()) {
            mPressModifiers = aCursor.modifiers();
            mPressScreen = screenPos;
            mPressWorld = worldPos;
            mPreSelection = mEditor.selection();

            const FrameInfo frame = computeFrame(aCamera);
            Focus frameFocus = hitFrame(frame, screenPos);
            HitPoint hit = findNearestPoint(aCamera, screenPos);

            // Explicit corner/edge/rotation handles win over nearby points (they
            // sit a few pixels outside the bounds, so the vertex itself remains
            // distinguishable). The frame body and the pivot sit inside the
            // selection: a selected point under the pointer starts a point drag,
            // and with Shift/Ctrl the pivot never steals a selection toggle.
            if (frameFocus == Focus_FrameBody && hit.valid())
                frameFocus = Focus_None;
            if (frameFocus == Focus_Pivot) {
                const qreal pivotDistance = QLineF(frame.pivot, screenPos).length();
                if ((mPressModifiers & (Qt::ShiftModifier | Qt::ControlModifier))
                    || (hit.valid() && mEditor.selection().isSelected(hit.target, hit.vertex)
                        && double(hit.distance) <= pivotDistance + 0.75)) {
                    // A selected point under the pointer (or a selection-modified
                    // click) wins over the pivot; clicking the pivot itself still
                    // moves the pivot even when an unselected/selected vertex sits
                    // within the pick radius nearby.
                    frameFocus = Focus_None;
                }
            }

            if (frameFocus != Focus_None) {
                if (frameFocus == Focus_Pivot) {
                    mPivotWorld = mEditor.selection().hasPivot
                        ? mEditor.selection().pivotWorld
                        : aCamera.toWorldPos(QVector2D(frame.pivot));
                    mPivotScreen = frame.pivot;
                    mFocus = Focus_Pivot;
                    mState = State_Pivot;
                    return true;
                }
                if (frameFocus == Focus_FrameBody || frameFocus == Focus_CornerTL
                    || frameFocus == Focus_CornerTR || frameFocus == Focus_CornerBL
                    || frameFocus == Focus_CornerBR || frameFocus == Focus_EdgeTop
                    || frameFocus == Focus_EdgeBottom || frameFocus == Focus_EdgeLeft
                    || frameFocus == Focus_EdgeRight || frameFocus == Focus_Rotate) {
                    mFocus = frameFocus;
                    mPressFrame = frame;
                    mPivotWorld = mEditor.selection().hasPivot
                        ? mEditor.selection().pivotWorld : QVector2D();
                    if (!mEditor.selection().hasPivot) {
                        QVector2D centroid;
                        if (selectionCentroid(mEditor.selection(), mTargets, centroid))
                            mPivotWorld = centroid;
                        mEditor.selection().pivotWorld = mPivotWorld;
                        mEditor.selection().hasPivot = true;
                    }
                    mPivotScreen = frame.hasPivot ? frame.pivot
                                                  : aCamera.toScreenPos(mPivotWorld).toPointF();
                    mScalePressVec = screenPos - mPivotScreen;
                    mRotateLastVec = QVector2D(screenPos - mPivotScreen);
                    mRotateAccum = 0.0;
                    snapshotGesture();
                    mState = State_Transform;
                    mHudText.clear();
                    return true;
                }
            }

            if (hit.valid()) {
                const bool shift = mPressModifiers.testFlag(Qt::ShiftModifier);
                const bool ctrl = mPressModifiers.testFlag(Qt::ControlModifier);
                if (shift || ctrl) {
                    selectPointClick(aCamera, hit, mPressModifiers);
                    mState = State_Click;
                    return true;
                }
                SelectionState& selection = mEditor.selection();
                const bool wasSelected = selection.isSelected(hit.target, hit.vertex);
                if (!wasSelected) {
                    selection.clearGeometry();
                    SelectionTarget& st = selection.targets[hit.target];
                    if (st.selected.size() != st.vertexCount) st.selected.fill(0, st.vertexCount);
                    if (st.muted.size() != st.vertexCount) st.muted.fill(0, st.vertexCount);
                    st.selected[hit.vertex] = 1;
                    st.muted[hit.vertex] = 0;
                    selection.pointSources.push_back(VertexRef{hit.target, hit.vertex});
                    selection.activeTarget = hit.target;
                    selection.activeVertex = hit.vertex;
                    mEditor.recomputeSelectionWeights();
                    selection.pivotManual = false;
                    mEditor.updateSelectionPivot(false);
                    notify();
                } else {
                    selection.activeTarget = hit.target;
                    selection.activeVertex = hit.vertex;
                    notify();
                }
                mActiveHit = hit;
                mFocus = Focus_FrameBody;
                snapshotGesture();
                mState = State_PointDrag;
                mHudText.clear();
                return true;
            }

            // Empty canvas: begin a box/lasso marquee.
            mMarqueeStart = screenPos;
            mMarqueeCurrent = screenPos;
            mMarqueePoints.clear();
            mMarqueePoints.push_back(screenPos);
            mState = State_Marquee;
            mHudText.clear();
            return true;
        }

        // Hover (no button): nearest candidate across all layers, and the
        // transform-frame handle under the pointer if there is a frame.
        const FrameInfo frame = computeFrame(aCamera);
        mHoverFocus = hitFrame(frame, screenPos);
        if (mHoverFocus == Focus_FrameBody)
            mHoverFocus = Focus_None;
        mHover = findNearestPoint(aCamera, screenPos);
        const bool changed = stateChanged(prevHover, mHover) || prevHoverFocus != mHoverFocus;
        return changed;
    }

    if (mState == State_Click) {
        if (aCursor.emitsLeftReleasedEvent()) {
            clearState();
            return true;
        }
        return false;
    }

    if (mState == State_Marquee) {
        if (aCursor.emitsLeftDraggedEvent() || aCursor.emitsLeftReleasedEvent()) {
            mMarqueeCurrent = screenPos;
            const QPointF last = mMarqueePoints.isEmpty() ? mMarqueeStart : mMarqueePoints.last();
            if (QLineF(last, screenPos).length() >= 1.5)
                mMarqueePoints.push_back(screenPos);
        }
        if (aCursor.emitsLeftReleasedEvent()) {
            const float travel = float(QLineF(mMarqueeStart, screenPos).length());
            const Qt::KeyboardModifiers mods = mPressModifiers;
            if (travel <= kClickThreshold) {
                if ((mods & (Qt::ShiftModifier | Qt::ControlModifier)) == Qt::NoModifier)
                    mEditor.clearPointSelection();
                clearState();
                return true;
            }
            QVector<QVector2D> worldPolygon;
            if (mParam.selectionShape == FFDParam::Selection_Box) {
                const double x0 = std::min(mMarqueeStart.x(), screenPos.x());
                const double x1 = std::max(mMarqueeStart.x(), screenPos.x());
                const double y0 = std::min(mMarqueeStart.y(), screenPos.y());
                const double y1 = std::max(mMarqueeStart.y(), screenPos.y());
                const QPointF screenPts[4] = {
                    QPointF(x0, y0), QPointF(x1, y0), QPointF(x1, y1), QPointF(x0, y1)
                };
                for (const QPointF& p : screenPts)
                    worldPolygon.push_back(aCamera.toWorldPos(QVector2D(p)));
            } else {
                if (mMarqueePoints.size() < 3) {
                    clearState();
                    return true;
                }
                for (const QPointF& p : mMarqueePoints)
                    worldPolygon.push_back(aCamera.toWorldPos(QVector2D(p)));
            }
            applyPolygonSelection(worldPolygon, mods);
            clearState();
            return true;
        }
        return true;
    }

    if (mState == State_Pivot) {
        if (aCursor.emitsLeftDraggedEvent()) {
            const QVector2D delta = worldPos - mPressWorld;
            mEditor.selection().pivotWorld = mPivotWorld + delta;
            mEditor.selection().hasPivot = true;
            mEditor.selection().pivotManual = true;
            notify();
            return true;
        }
        if (aCursor.emitsLeftReleasedEvent()) {
            clearState();
            notify();
            return true;
        }
        return false;
    }

    // State_PointDrag / State_Transform
    if (aCursor.emitsLeftReleasedEvent()) {
        const float travel = float(QLineF(mPressScreen, screenPos).length());
        if (mCommandStarted || travel > kClickThreshold)
            applyGesture(aCamera, screenPos, aCursor.modifiers());
        finishGesture(true);
        return true;
    }
    if (aCursor.emitsLeftDraggedEvent()) {
        const float travel = float(QLineF(mPressScreen, screenPos).length());
        if (mCommandStarted || travel > kClickThreshold) {
            applyGesture(aCamera, screenPos, aCursor.modifiers());
            return true;
        }
    }
    return false;
}

Qt::CursorShape DragMode::cursorShape() const {
    if (mState == State_PointDrag || mState == State_Transform
        || (mState == State_Idle && (mHover.valid() || mHoverFocus == Focus_FrameBody))) {
        if (mState == State_Transform) {
            switch (mFocus) {
            case Focus_CornerTL:
            case Focus_CornerBR: return Qt::SizeFDiagCursor;
            case Focus_CornerTR:
            case Focus_CornerBL: return Qt::SizeBDiagCursor;
            case Focus_EdgeLeft:
            case Focus_EdgeRight: return Qt::SizeHorCursor;
            case Focus_EdgeTop:
            case Focus_EdgeBottom: return Qt::SizeVerCursor;
            case Focus_Rotate: return Qt::CrossCursor;
            default: break;
            }
        }
        return Qt::SizeAllCursor;
    }
    if (mState == State_Idle) {
        if (mHoverFocus == Focus_CornerTL || mHoverFocus == Focus_CornerBR) return Qt::SizeFDiagCursor;
        if (mHoverFocus == Focus_CornerTR || mHoverFocus == Focus_CornerBL) return Qt::SizeBDiagCursor;
        if (mHoverFocus == Focus_EdgeLeft || mHoverFocus == Focus_EdgeRight) return Qt::SizeHorCursor;
        if (mHoverFocus == Focus_EdgeTop || mHoverFocus == Focus_EdgeBottom) return Qt::SizeVerCursor;
    }
    return Qt::CrossCursor;
}

void DragMode::renderQt(const core::RenderInfo& aInfo, QPainter& aPainter) {
    const core::CameraInfo& camera = aInfo.camera;
    const theme::Colors& colors = theme::Colors::current();
    aPainter.setRenderHint(QPainter::Antialiasing, true);
    aPainter.setBrush(Qt::NoBrush);

    // Hover candidate ring.
    if (mState == State_Idle && mHover.valid()) {
        const QPointF p = vertexScreen(camera, mHover.target, mHover.vertex);
        aPainter.setPen(QPen(withAlpha(colors.base, 0.95f), 2.6));
        aPainter.drawEllipse(p, 5.8, 5.8);
        aPainter.setPen(QPen(withAlpha(colors.accentBright, 0.95f), 1.5));
        aPainter.drawEllipse(p, 5.8, 5.8);
    }

    // Active/grabbed ring and falloff footprint.
    const SelectionState& selection = mEditor.selection();
    HitPoint ringPoint = mActiveHit;
    if (ringPoint.target < 0 && mState == State_Idle && mHover.valid())
        ringPoint = mHover;
    if (ringPoint.target < 0 && selection.activeTarget >= 0 && selection.activeVertex >= 0)
        ringPoint = HitPoint{selection.activeTarget, selection.activeVertex, 0.0f};
    if (ringPoint.target >= 0 && ringPoint.target < mTargets.size()) {
        const QPointF p = vertexScreen(camera, ringPoint.target, ringPoint.vertex);
        if (mState == State_PointDrag || mState == State_Transform || mState == State_Pivot) {
            aPainter.setPen(QPen(withAlpha(colors.base, 0.95f), 2.8));
            aPainter.drawEllipse(p, 6.2, 6.2);
            aPainter.setPen(QPen(withAlpha(colors.accentBright, 0.95f), 1.6));
            aPainter.drawEllipse(p, 6.2, 6.2);
        }
        if (mParam.falloff && mParam.falloffRadius > kFalloffRingDefaultMin
            && mParam.type == FFDParam::Type_Drag) {
            const QVector2D world = vertexWorld(ringPoint.target, ringPoint.vertex);
            const QPointF center = camera.toScreenPos(world).toPointF();
            const float radius = camera.toScreenLength(mParam.falloffRadius);
            const float core = radius * std::max(0.0f, std::min(1.0f, mParam.falloffHardness));
            aPainter.setPen(QPen(withAlpha(colors.base, 0.65f), 2.4));
            aPainter.drawEllipse(center, radius, radius);
            aPainter.setPen(QPen(withAlpha(colors.accentBright, 0.78f), 1.2));
            aPainter.drawEllipse(center, radius, radius);
            if (core > 1.0f && core < radius - 0.5f) {
                aPainter.setPen(QPen(withAlpha(colors.accentBright, 0.42f), 1.0, Qt::DotLine));
                aPainter.drawEllipse(center, core, core);
            }
        }
    }

    // Polygon source footprint boundaries (feather context) for the current
    // selection, kept quiet; the marquee is drawn separately below.
    for (const PolygonSource& source : selection.polygons) {
        if (source.world.size() < 3)
            continue;
        QPainterPath path;
        for (int i = 0; i < source.world.size(); ++i) {
            const QPointF p = camera.toScreenPos(source.world.at(i)).toPointF();
            if (i == 0) path.moveTo(p); else path.lineTo(p);
        }
        path.closeSubpath();
        aPainter.setPen(QPen(withAlpha(colors.accentBright, 0.42f), 1.0, Qt::DashLine));
        aPainter.drawPath(path);
    }

    // Box/lasso marquee in flight.
    if (mState == State_Marquee) {
        if (mParam.selectionShape == FFDParam::Selection_Box) {
            const QRectF rect = QRectF(mMarqueeStart, mMarqueeCurrent).normalized();
            aPainter.setPen(QPen(withAlpha(colors.base, 0.7f), 3.0));
            aPainter.drawRect(rect);
            aPainter.setPen(QPen(withAlpha(colors.accentBright, 0.95f), 1.2));
            aPainter.setBrush(withAlpha(colors.accentBright, 0.09f));
            aPainter.drawRect(rect);
            aPainter.setBrush(Qt::NoBrush);
        } else if (mMarqueePoints.size() >= 2) {
            QPainterPath path;
            path.moveTo(mMarqueePoints.first());
            for (int i = 1; i < mMarqueePoints.size(); ++i)
                path.lineTo(mMarqueePoints.at(i));
            aPainter.setPen(QPen(withAlpha(colors.base, 0.7f), 3.0));
            aPainter.drawPath(path);
            aPainter.setPen(QPen(withAlpha(colors.accentBright, 0.95f), 1.2));
            aPainter.drawPath(path);
        }
    }

    // Selection transform frame for two or more explicit selected points.
    const FrameInfo frame = computeFrame(camera);
    if (frame.valid && mParam.type == FFDParam::Type_Drag) {
        const QRectF rect = QRectF(frame.min, frame.max).normalized();
        aPainter.setPen(QPen(withAlpha(colors.base, 0.8f), 2.6));
        aPainter.drawRect(rect);
        aPainter.setPen(QPen(withAlpha(colors.accentBright, 0.95f), 1.0));
        aPainter.drawRect(rect);

        // Rotation link + knob.
        aPainter.setPen(QPen(withAlpha(colors.accentBright, 0.75f), 1.0));
        aPainter.drawLine(frame.topMid, frame.knob);
        aPainter.setPen(QPen(withAlpha(colors.base, 0.85f), 2.2));
        aPainter.setBrush(withAlpha(colors.accentBright, 0.95f));
        aPainter.drawEllipse(frame.knob, 4.0, 4.0);

        // Corner + edge handles, just outside the bounds so they never cover
        // the vertices being edited.
        const QPointF corners[4] = {frame.topLeft, frame.topRight,
                                    frame.bottomRight, frame.bottomLeft};
        for (const QPointF& c : corners) {
            const QRectF h(c.x() - 3.2, c.y() - 3.2, 6.4, 6.4);
            aPainter.setPen(QPen(withAlpha(colors.base, 0.9f), 1.6));
            aPainter.setBrush(withAlpha(colors.accentBright, 0.95f));
            aPainter.drawRect(h);
        }
        const QPointF edges[4] = {frame.topEdge, frame.bottomEdge, frame.leftEdge, frame.rightEdge};
        for (const QPointF& e : edges) {
            const QRectF h(e.x() - 2.6, e.y() - 2.6, 5.2, 5.2);
            aPainter.setPen(QPen(withAlpha(colors.base, 0.9f), 1.4));
            aPainter.setBrush(withAlpha(colors.text, 0.9f));
            aPainter.drawRect(h);
        }

        // Pivot cross/pin.
        if (frame.hasPivot) {
            const QPointF p = frame.pivot;
            aPainter.setPen(QPen(withAlpha(colors.base, 0.9f), 2.0));
            aPainter.drawLine(p + QPointF(-6.0, 0.0), p + QPointF(6.0, 0.0));
            aPainter.drawLine(p + QPointF(0.0, -6.0), p + QPointF(0.0, 6.0));
            aPainter.setPen(QPen(withAlpha(colors.accentBright, 0.95f), 1.3));
            aPainter.drawLine(p + QPointF(-6.0, 0.0), p + QPointF(6.0, 0.0));
            aPainter.drawLine(p + QPointF(0.0, -6.0), p + QPointF(0.0, 6.0));
            aPainter.setBrush(withAlpha(colors.accentBright, 0.95f));
            aPainter.setPen(QPen(withAlpha(colors.base, 0.9f), 1.0));
            aPainter.drawEllipse(p, 2.2, 2.2);
        }
        aPainter.setBrush(Qt::NoBrush);
    }

    // Compact delta HUD.
    if (!mHudText.isEmpty()
        && (mState == State_PointDrag || mState == State_Transform)) {
        const QFontMetrics metrics(aPainter.font());
        const QPointF at = mHudPos + QPointF(16.0, 18.0);
        const QRectF box(at, QSizeF(metrics.horizontalAdvance(mHudText) + 12.0,
                                    metrics.height() + 6.0));
        aPainter.setPen(Qt::NoPen);
        aPainter.setBrush(QColor(23, 23, 23, 216));
        aPainter.drawRect(box);
        aPainter.setPen(QColor(245, 245, 245));
        aPainter.drawText(box.adjusted(6.0, 0.0, -6.0, 0.0), Qt::AlignCenter, mHudText);
    }
}

} // namespace ffd
} // namespace ctrl
