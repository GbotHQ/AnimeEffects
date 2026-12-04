#include "util/MathUtil.h"
#include "core/Constant.h"
#include "gui/theme/Colors.h"
#include "ctrl/bone/bone_Renderer.h"
#include <algorithm>
#include <cmath>
#include <QHash>
#include <QPainterPath>

using namespace core;

namespace ctrl {
namespace bone {

namespace {
QPainterPath polygonPath(const std::array<QPointF, 4>& aQuad) {
    QPainterPath path;
    path.moveTo(aQuad[0]);
    path.lineTo(aQuad[1]);
    path.lineTo(aQuad[2]);
    path.lineTo(aQuad[3]);
    path.closeSubpath();
    return path;
}
} // namespace

    Renderer::Renderer(QPainter& aPainter, const RenderInfo& aInfo):
        mPainter(aPainter), mInfo(aInfo), mTargetMtx(), mIsShadow(false), mShadowOpacity(75.0f / 255.0f), mFocusConnector(false), mConstraintsVisible(true) {}

    std::array<QPointF, 4> Renderer::getBoneQuad(const QPointF& aFrom, const QPointF& aTo) {
        std::array<QPointF, 4> quad;

        const QVector2D dir(aTo - aFrom);
        const float length = dir.length();
        const float width = std::max(0.08f * length, 3.0f);
        const QVector2D wing(width * QVector2D(dir.y(), -dir.x()).normalized());
        const QVector2D center(QVector2D(aFrom) + 0.20f * dir);

        quad[0] = aFrom;
        quad[2] = aTo;
        quad[1] = (center + wing).toPointF();
        quad[3] = (center - wing).toPointF();

        return quad;
    }

    void Renderer::setAntialiasing(bool aFlag) { mPainter.setRenderHint(QPainter::Antialiasing, aFlag); }

    void Renderer::setShadow(bool aIsShadow) { mIsShadow = aIsShadow; }

    void Renderer::setShadowOpacity(float aOpacity) {
        mShadowOpacity = std::max(0.0f, std::min(1.0f, aOpacity));
    }

    void Renderer::setFocusConnector(bool aFocus) { mFocusConnector = aFocus; }

    void Renderer::setConstraintsVisible(bool aVisible) { mConstraintsVisible = aVisible; }

    void Renderer::setTargetMatrix(const QMatrix4x4& aMtx) { mTargetMtx = aMtx; }

    QPointF Renderer::getScreenPointF(const QVector2D& aBonePos) const {
        return mInfo.camera.toScreenPos(mTargetMtx.map(QVector3D(aBonePos))).toPointF();
    }

    void Renderer::renderBones(const Bone2* aBone) {
        if (!aBone || aBone->isHidden())
            return;

        const Qt::PenStyle penStyle = mIsShadow ? Qt::DashLine : Qt::SolidLine;
        const QPointF pos = getScreenPointF(aBone->worldPos());
        const theme::Colors& colors = theme::Colors::current();

        for (const Bone2* child : aBone->children()) {
            if (child->isHidden()) {
                continue;
            }
            const QColor color = mFocusConnector
                ? boneColor(child->isSelected(), child->isFocused()) : boneColor(false, false);
            const QPointF cpos = getScreenPointF(child->worldPos());
            const float length = QVector2D(cpos - pos).length();

            if (length > 0.0f) {
                const auto quad = getBoneQuad(pos, cpos);
                const QPainterPath path = polygonPath(quad);
                QColor fill = color;
                fill.setAlpha(mIsShadow ? int(28.0f * mShadowOpacity * 255.0f / 75.0f) : 52);
                mPainter.setPen(Qt::NoPen);
                mPainter.setBrush(fill);
                mPainter.drawPath(path);

                // A dark/light under-stroke keeps the rig readable over both pale
                // and inked artwork; the inner stroke carries hierarchy state.
                mPainter.setPen(QPen(colors.base, mIsShadow ? 2.4 : 3.2, penStyle,
                                     Qt::RoundCap, Qt::RoundJoin));
                mPainter.setBrush(Qt::NoBrush);
                mPainter.drawPath(path);
                mPainter.setPen(QPen(color, mIsShadow ? 1.0 : 1.35, penStyle,
                                     Qt::RoundCap, Qt::RoundJoin));
                mPainter.drawPath(path);
            }

            renderBones(child);
        }

        renderJoint(*aBone);
    }

    void Renderer::renderBones(const QList<Bone2*>& aTopBones) {
        if (mConstraintsVisible && !mIsShadow) {
            renderConstraints(aTopBones);
        }
        for (const Bone2* top : aTopBones) {
            renderBones(top);
        }
    }

    void Renderer::renderConstraints(const QList<Bone2*>& aTopBones) {
        QHash<int, const Bone2*> bones;
        QList<const Bone2*> ordered;
        for (const Bone2* top : aTopBones) {
            for (Bone2::ConstIterator itr(top); itr.hasNext();) {
                const Bone2* bone = itr.next();
                if (bone->isHidden()) {
                    continue;
                }
                bones.insert(bone->boneId(), bone);
                ordered.push_back(bone);
            }
        }
        for (const Bone2* bone : ordered) {
            if (bone->hasIkConstraint()) {
                renderIkConstraint(*bone, bones);
            }
            if (bone->hasCopyRotation()) {
                if (const Bone2* target = bones.value(bone->copyRotationTargetBoneId())) {
                    renderFollowConstraint(*bone, *target);
                }
            }
            if (bone->hasRotateLimit()) {
                renderRotateLimit(*bone);
            }
        }
    }

    void Renderer::renderIkConstraint(const Bone2& aEffector, const QHash<int, const Bone2*>& aBones) {
        const Bone2* target = aBones.value(aEffector.ikTargetBoneId());
        if (!target) {
            return;
        }
        const theme::Colors& colors = theme::Colors::current();
        const Bone2* base = &aEffector;
        for (int i = 1; i < aEffector.ikChainLength() && base->parent(); ++i) {
            base = base->parent();
        }

        const bool unreachable = !aEffector.ikTargetReachable(*target);
        QColor color = unreachable ? colors.warning : colors.accentBright;
        const float weight = std::max(0.0f, std::min(1.0f, aEffector.ikWeightRuntime()));
        const float activity = 0.35f + 0.65f * weight;
        color.setAlpha(int((aEffector.isSelected() || aEffector.isFocused() ? 220 : 155) * activity));
        const QPointF effectorPos = getScreenPointF(aEffector.worldPos());
        const QPointF targetPos = getScreenPointF(target->worldPos());
        drawConstraintLine(effectorPos, targetPos, color);
        drawTargetRing(targetPos, color);

        if (aEffector.hasIkPoleTarget()) {
            if (const Bone2* pole = aBones.value(aEffector.ikPoleTargetBoneId())) {
                const QVector2D midpoint = base
                    ? (base->worldPos() + target->worldPos()) * 0.5f
                    : aEffector.worldPos();
                QColor poleColor = colors.warning;
                poleColor.setAlpha(aEffector.isSelected() || aEffector.isFocused() ? 205 : 135);
                const QPointF polePos = getScreenPointF(pole->worldPos());
                drawConstraintLine(polePos, getScreenPointF(midpoint), poleColor, Qt::DotLine);
                drawTargetRing(polePos, poleColor, true);
            }
        }
    }

    void Renderer::renderFollowConstraint(const Bone2& aBone, const Bone2& aTarget) {
        const QPointF from = getScreenPointF(aBone.worldPos());
        const QPointF to = getScreenPointF(aTarget.worldPos());
        const QVector2D delta(to - from);
        const float length = delta.length();
        if (length < 1.0f) {
            return;
        }
        const QVector2D normal(-delta.y(), delta.x());
        const QVector2D bend = normal.normalized() * std::min(length * 0.22f, 36.0f);
        const QPointF controlA = from + bend.toPointF();
        const QPointF controlB = to + bend.toPointF();
        QPainterPath path(from);
        path.cubicTo(controlA, controlB, to);

        QColor color = theme::Colors::current().textMuted;
        const float weight = std::max(0.0f, std::min(1.0f, aBone.copyRotationWeight()));
        color.setAlpha(int((85.0f + 115.0f * weight) * (aBone.isSelected() ? 1.35f : 1.0f)));
        mPainter.setPen(QPen(theme::Colors::current().base, 3.0, Qt::DotLine, Qt::RoundCap));
        mPainter.setBrush(Qt::NoBrush);
        mPainter.drawPath(path);
        mPainter.setPen(QPen(color, 1.2, Qt::DotLine, Qt::RoundCap));
        mPainter.drawPath(path);
        drawTargetRing(to, color);
    }

    void Renderer::renderRotateLimit(const Bone2& aBone) {
        float minAngle = aBone.rotateLimitMin();
        float maxAngle = aBone.rotateLimitMax();
        if (minAngle > maxAngle) {
            std::swap(minAngle, maxAngle);
        }
        if (maxAngle - minAngle >= 2.0f * M_PI - 0.001f) {
            return;
        }
        const bool active = aBone.isSelected() || aBone.isFocused();
        const float radius = mInfo.camera.toWorldLength(active ? 23.0f : 17.0f);
        const float baseAngle = aBone.worldAngle() - aBone.rotate();
        QPainterPath path;
        constexpr int kSegments = 24;
        for (int i = 0; i <= kSegments; ++i) {
            const float angle = minAngle + (maxAngle - minAngle) * i / float(kSegments);
            const QVector2D world = aBone.worldPos() + radius * QVector2D(
                std::cos(baseAngle + angle), std::sin(baseAngle + angle)
            );
            const QPointF screen = getScreenPointF(world);
            if (i == 0) {
                path.moveTo(screen);
            } else {
                path.lineTo(screen);
            }
        }
        QColor color = active ? theme::Colors::current().accentBright : theme::Colors::current().textMuted;
        color.setAlpha(active ? 210 : 125);
        mPainter.setPen(QPen(theme::Colors::current().base, 3.0, Qt::SolidLine, Qt::RoundCap));
        mPainter.setBrush(Qt::NoBrush);
        mPainter.drawPath(path);
        mPainter.setPen(QPen(color, 1.2, Qt::SolidLine, Qt::RoundCap));
        mPainter.drawPath(path);

        const QPointF center = getScreenPointF(aBone.worldPos());
        for (float angle : {minAngle, maxAngle}) {
            const QVector2D world = aBone.worldPos() + radius * QVector2D(
                std::cos(baseAngle + angle), std::sin(baseAngle + angle)
            );
            const QPointF end = getScreenPointF(world);
            const QVector2D inward(center - end);
            if (inward.lengthSquared() > 0.0f) {
                mPainter.drawLine(end, end + inward.normalized().toPointF() * 4.0);
            }
        }
    }

    void Renderer::drawConstraintLine(const QPointF& aFrom, const QPointF& aTo, const QColor& aColor,
                                      Qt::PenStyle aStyle) {
        mPainter.setPen(QPen(theme::Colors::current().base, 3.2, aStyle, Qt::RoundCap));
        mPainter.setBrush(Qt::NoBrush);
        mPainter.drawLine(aFrom, aTo);
        mPainter.setPen(QPen(aColor, 1.25, aStyle, Qt::RoundCap));
        mPainter.drawLine(aFrom, aTo);
    }

    void Renderer::drawTargetRing(const QPointF& aPos, const QColor& aColor, bool aPole) {
        mPainter.setBrush(Qt::NoBrush);
        mPainter.setPen(QPen(theme::Colors::current().base, 3.0));
        if (aPole) {
            const QPointF diamond[4] = {
                aPos + QPointF(0.0, -6.5), aPos + QPointF(6.5, 0.0),
                aPos + QPointF(0.0, 6.5), aPos + QPointF(-6.5, 0.0)
            };
            mPainter.drawConvexPolygon(diamond, 4);
            mPainter.setPen(QPen(aColor, 1.2));
            mPainter.drawConvexPolygon(diamond, 4);
        } else {
            mPainter.drawEllipse(aPos, 6.5, 6.5);
            mPainter.setPen(QPen(aColor, 1.2));
            mPainter.drawEllipse(aPos, 6.5, 6.5);
            mPainter.drawLine(aPos + QPointF(-3.0, 0.0), aPos + QPointF(3.0, 0.0));
            mPainter.drawLine(aPos + QPointF(0.0, -3.0), aPos + QPointF(0.0, 3.0));
        }
    }

    void Renderer::renderJoint(const Bone2& aBone) {
        if (aBone.isHidden()) {
            return;
        }
        const theme::Colors& colors = theme::Colors::current();
        const bool active = aBone.isSelected() || aBone.isFocused();
        const float range = active ? 4.6f : 3.6f;
        const QBrush brush(boneColor(aBone.isSelected(), aBone.isFocused()));
        const QPointF pos = getScreenPointF(aBone.worldPos());

        mPainter.setBrush(brush);
        mPainter.setPen(QPen(colors.base, active ? 2.4 : 2.0));
        if (!aBone.parent()) {
            // Parentless bones are control handles, not deformers. A diamond says
            // that without adding a second object type to the rig.
            const QPointF diamond[4] = {
                pos + QPointF(0.0f, -range - 1.2f), pos + QPointF(range + 1.2f, 0.0f),
                pos + QPointF(0.0f, range + 1.2f), pos + QPointF(-range - 1.2f, 0.0f)
            };
            mPainter.drawConvexPolygon(diamond, 4);
        } else {
            mPainter.drawEllipse(pos, range, range);
        }

        if (active) {
            mPainter.setPen(QPen(aBone.isSelected() ? colors.accentBright : colors.text, 1.1));
            mPainter.setBrush(Qt::NoBrush);
            mPainter.drawEllipse(pos, range + 3.0, range + 3.0);
        }
    }

    void Renderer::renderInfluence(const Bone2* aBone) {
        if (!aBone || aBone->isHidden())
            return;

        // each child
        for (const Bone2* child : aBone->children()) {
            if (child->isHidden()) {
                continue;
            }
            QColor fill = theme::Colors::current().boneKey;
            fill.setAlpha(mIsShadow ? 18 : 38);
            mPainter.setBrush(fill);
            mPainter.setPen(Qt::NoPen);

            // draw
            drawOneInfluence(*aBone, *child);

            // draw child
            renderInfluence(child);
        }
    }

    void Renderer::renderBrush(const util::Circle& aBrush, bool aPressed, float aHardness) {
        const theme::Colors& colors = theme::Colors::current();
        QColor idleColor = colors.accentBright;
        idleColor.setAlpha(180);
        const QColor focusColor = colors.text;

        QBrush brush(aPressed ? focusColor : idleColor);
        Qt::PenStyle style = Qt::SolidLine;
        mPainter.setPen(QPen(brush, 1.2f, style));
        mPainter.setBrush(Qt::NoBrush);

        auto center = mInfo.camera.toScreenPos(aBrush.center().toPointF());
        auto radius = mInfo.camera.toScreenLength(aBrush.radius());
        mPainter.drawEllipse(center, radius, radius);

        const float core = mInfo.camera.toScreenLength(aBrush.radius() * aHardness);
        if (core > 1.0f) {
            QColor coreColor = brush.color();
            coreColor.setAlpha(96);
            mPainter.setPen(QPen(QBrush(coreColor), 1.0f));
            mPainter.drawEllipse(center, core, core);
        }
    }

#if 0
void Renderer::drawFan(const QVector2D& aCenter, const QVector2D& aSwing, float aRadian, float aVScale)
{
    static const int divide = 16;
    const QVector2D h = aSwing.normalized();
    const QVector2D v = util::MathUtil::getRotateVector90Deg(h);

    QPointF p[divide + 2] = { aCenter.toPointF(), (aCenter + aSwing).toPointF() };

    for (int i = 0; i < divide; ++i)
    {
        const float rotate = aRadian * (i + 1) / (float)divide;
        const QVector2D swing = util::MathUtil::getRotateVectorRad(aSwing, rotate);
        const float hdot = QVector2D::dotProduct(h, swing);
        const float vdot = QVector2D::dotProduct(v, swing);
        p[i + 2] = (aCenter + hdot * h + aVScale * vdot * v).toPointF();
    }
    mPainter.drawConvexPolygon(p, divide + 2);
}

void Renderer::drawOneInfluence(const core::Bone2& aParent, const core::Bone2& aChild)
{
    using core::Constant;
    const QVector2D bgn = mInfo.camera.toScreenPos(aParent.worldPos());
    const QVector2D end = mInfo.camera.toScreenPos(aChild.worldPos());
    const QVector2D dir(end - bgn);
    const float len = dir.length();

    if (len > 0.0f)
    {
        const float wing0 = mInfo.camera.scaleByScreen(aChild.range(0).x());
        const float wing1 = mInfo.camera.scaleByScreen(aChild.range(1).x());
        const float yrange0 = mInfo.camera.scaleByScreen(aChild.range(0).y());
        const float yrange1 = mInfo.camera.scaleByScreen(aChild.range(1).y());
        const float vscale0 = xc_divide(yrange0, wing0, Constant::dividable(), 1.0f);
        const float vscale1 = xc_divide(yrange1, wing1, Constant::dividable(), 1.0f);

        const QPointF b = bgn.toPointF();
        const QPointF e = end.toPointF();
        const QPointF h = util::MathUtil::getRotateVector90Deg(dir).normalized().toPointF();
        const QPointF h0 = wing0 * h;
        const QPointF h1 = wing1 * h;
        QPointF p[4] = { b + h0, b - h0, e - h1, e + h1 };
        mPainter.drawConvexPolygon(p, 4);

        drawFan(bgn, QVector2D( h0), (float)M_PI, xc_clamp(vscale0, 0.0f, 1.0f));
        drawFan(end, QVector2D(-h1), (float)M_PI, xc_clamp(vscale1, 0.0f, 1.0f));
    }
}
#else
    void Renderer::drawOneInfluence(const core::Bone2& aParent, const core::Bone2& aChild) {
        if (!aChild.hasValidRange())
            return;

        using core::Constant;

        // polygon vertices
        static const int kFanDivide = 16;
        std::array<QPointF, (kFanDivide + 1) * 2> vertices;
        int vtxCount = 0;

        const QVector2D worldPos[2] = {aParent.worldPos(), aChild.worldPos()};
        const QVector2D dir(worldPos[1] - worldPos[0]);
        const float len = dir.length();

        if (len < Constant::normalizable())
            return;

        const QVector2D v = dir.normalized();
        const QVector2D h = util::MathUtil::getRotateVector90Deg(v);

        // make fan vertices
        QPointF prevPos;
        for (int t = 0; t < 2; ++t) {
            const QVector2D center = worldPos[t];
            const float wing = aChild.range(t).x();
            const float vrange = aChild.range(t).y();
            const float vscale = xc_divide(vrange, wing, Constant::dividable(), 1.0f);
            const QVector2D swing = (t == 0) ? (wing * h) : (-wing * h);

            for (int i = 0; i <= kFanDivide; ++i) {
                const float rotate = M_PI * i / (float)kFanDivide;
                const QVector2D offs = util::MathUtil::getRotateVectorRad(swing, rotate);
                const float hdot = QVector2D::dotProduct(h, offs);
                const float vdot = QVector2D::dotProduct(v, offs);
                const QPointF pos = (center + hdot * h + vscale * vdot * v).toPointF();

                if (vtxCount == 0 || prevPos != pos) {
                    vertices[vtxCount] = pos;
                    ++vtxCount;
                    prevPos = pos;
                }
            }
        }

        // convert to screen coord
        for (int i = 0; i < vtxCount; ++i) {
            vertices[i] = getScreenPointF(QVector2D(vertices[i]));
        }

        // draw
        mPainter.drawPolygon(vertices.data(), vtxCount);
    }
#endif

    QColor Renderer::boneColor(bool aIsSelected, bool aIsFocused) const {
        const theme::Colors& colors = theme::Colors::current();
        QColor color = aIsSelected ? colors.accentBright
            : aIsFocused              ? colors.text
                                       : colors.boneKey;
        if (mIsShadow) {
            color = colors.textMuted;
            color.setAlpha(int(75.0f * mShadowOpacity * 255.0f / 75.0f));
        }
        return color;
    }

    QColor Renderer::edgeColor(bool aIsSelected, bool aIsFocused) const {
        Q_UNUSED(aIsSelected);
        Q_UNUSED(aIsFocused);
        return theme::Colors::current().base;
    }

} // namespace bone
} // namespace ctrl
