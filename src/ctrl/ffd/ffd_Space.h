#ifndef CTRL_FFD_SPACE_H
#define CTRL_FFD_SPACE_H

#include <QMatrix4x4>
#include <QVector2D>
#include <QVector>
#include "gl/Vector3.h"

namespace core {
class ObjectNode;
class LayerMesh;
class BoneInfluenceMap;
class PosePalette;
}

namespace ctrl {
namespace ffd {

    // The content -> document/world mapping a target is drawn with, matching
    // LayerNode::transformShape / MeshTransformer::callGL exactly:
    //   * SRT (including nested parents and any shear from parent rotation +
    //     non-uniform scale);
    //   * rigid bone binding (outer * inner) or per-vertex skinned influence
    //     (outer * skin(vertex) * inner), including the mesh origin offset.
    // The FFD key stores positions BEFORE this mapping (raw mesh content space);
    // every world delta is mapped back through the vertex's own inverse linear
    // part so rotated, scaled, nested, sheared and skinned targets track the
    // pointer instead of drifting.
    class WorldSpace {
    public:
        WorldSpace(core::ObjectNode& aNode, const core::LayerMesh& aMesh, int aVertexCount);
        ~WorldSpace();

        bool isValid() const { return mValid; }
        bool skinned() const { return mUseInfluence; }

        // World position of one key vertex (raw FFD position, without origin offset).
        QVector2D worldPoint(int aIndex, const gl::Vector3& aContentPos);
        // World position of a content point using the vertex's linear map (same as worldPoint).
        QVector2D contentToWorld(int aIndex, const QVector2D& aContentPos);
        // Maps a WORLD delta to this vertex's raw content/mesh delta.
        bool worldDeltaToContent(int aIndex, const QVector2D& aWorldDelta, QVector2D& aContentDelta);
        // Linear world vector for a content vector at this vertex (for snapping/HUD).
        QVector2D contentVectorToWorld(int aIndex, const QVector2D& aContentVector);

    private:
        const QMatrix4x4& matrixFor(int aIndex);
        QMatrix4x4 skinMatrixFor(int aIndex) const;

        bool mValid = false;
        bool mUseInfluence = false;
        bool mAffectedByBinding = false;
        int mCount = 0;

        QMatrix4x4 mBase;   // unskinned: worldCSRT * T(originOffset)
        QMatrix4x4 mOuter;  // bone path
        QMatrix4x4 mInner;  // bone path, already includes T(originOffset)

        const core::BoneInfluenceMap* mInfluence = nullptr;
        const core::PosePalette* mPalette = nullptr;
        bool mUseDualQuaternion = false;

        QVector<QMatrix4x4> mMatrices;
        QVector<quint8> mMatrixValid;
    };

} // namespace ffd
} // namespace ctrl

#endif // CTRL_FFD_SPACE_H
