#ifndef CTRL_BONE_RENDERER_H
#define CTRL_BONE_RENDERER_H

#include <array>
#include <QPainter>
#include <QMatrix4x4>
#include "util/Circle.h"
#include "ctrl/BrushRing.h"
#include "core/RenderInfo.h"
#include "core/Bone2.h"

namespace ctrl {
namespace bone {

    class Renderer {
    public:
        Renderer(QPainter& aPainter, const core::RenderInfo& aInfo);

        void setAntialiasing(bool aFlag);
        void setShadow(bool aIsShadow);
        void setShadowOpacity(float aOpacity);
        void setTargetMatrix(const QMatrix4x4& aMtx);
        void setFocusConnector(bool aFocus);
        void setConstraintsVisible(bool aVisible);
        void renderBones(const core::Bone2* aTopBone);
        void renderBones(const QList<core::Bone2*>& aTopBones);
        void renderJoint(const core::Bone2& aBone);
        void renderInfluence(const core::Bone2* aTopBone);
        // THE BRUSH RING, one item with two states (ctrl/BrushRing.h): the footprint at
        // rest, the hard core (radius * aHardness) while the size/hardness dial runs. The
        // bone and pose brushes draw through the same function as the raster ones, so the
        // four painting tools cannot read as two different cursors.
        void renderBrush(
            const util::Circle& aBrush, bool aPressed, float aHardness, bool aDotted = false
        );

        static std::array<QPointF, 4> getBoneQuad(const QPointF& aFrom, const QPointF& aTo);

    private:
        // void drawFan(const QVector2D& aCenter, const QVector2D& aSwing, float aRadian, float aVScale);
        void drawOneInfluence(const core::Bone2& aParent, const core::Bone2& aChild);
        void renderConstraints(const QList<core::Bone2*>& aTopBones);
        void renderIkConstraint(const core::Bone2& aEffector, const QHash<int, const core::Bone2*>& aBones);
        void renderFollowConstraint(const core::Bone2& aBone, const core::Bone2& aTarget);
        void renderRotateLimit(const core::Bone2& aBone);
        void drawConstraintLine(const QPointF& aFrom, const QPointF& aTo, const QColor& aColor,
                                Qt::PenStyle aStyle = Qt::DashLine);
        void drawTargetRing(const QPointF& aPos, const QColor& aColor, bool aPole = false);
        QColor boneColor(bool aIsSelected, bool aIsFocused) const;
        QColor edgeColor(bool aIsSelected, bool aIsFocused) const;
        QPointF getScreenPointF(const QVector2D& aBonePos) const;

        QPainter& mPainter;
        const core::RenderInfo& mInfo;
        QMatrix4x4 mTargetMtx;
        bool mIsShadow;
        float mShadowOpacity = 75.0f / 255.0f;
        bool mFocusConnector;
        bool mConstraintsVisible = true;
    };

} // namespace bone
} // namespace ctrl

#endif // CTRL_BONE_RENDERER_H
