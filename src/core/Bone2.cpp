#include "qjsonarray.h"
#include "qjsonobject.h"
#include <algorithm>
#include <limits>
#include "util/MathUtil.h"
#include "core/Bone2.h"

#include "BoneKey.h"
#include "ObjectNode.h"

namespace {

// Same shape as TimeKey's identity counter: ids start at 1 so 0 can mean
// "no id" in a stored stream, and the counter saturates instead of overflowing.
int sNextBoneId = 1;

constexpr int kBoneTranslateScaleVersion = 3;
constexpr int kBoneIkVersion = 4;
constexpr int kBoneIkPoleVersion = 11;
constexpr int kBoneNameVersion = 5;
constexpr int kBoneRotateLimitVersion = 6;
constexpr int kBoneCopyRotationVersion = 7;

int takeNextBoneId() {
    const int id = sNextBoneId;
    if (sNextBoneId < std::numeric_limits<int>::max()) {
        ++sNextBoneId;
    }
    return id;
}


} // namespace

namespace core {

Bone2::Bone2():
    TreeNodeBase(this),
    mOrigin(),
    mBoneId(takeNextBoneId()),
    mLocalPos(),
    mLocalAngle(),
    mRange(),
    mShape(),
    mBindingNodes(),
    mWorldPos(),
    mWorldAngle(),
    mWorldLinear(),
    mWorldScaled(false),
    mRotate(),
    mTranslate(),
    mScale(1.0f, 1.0f),
    mIkTargetBoneId(0),
    mIkChainLength(0),
    mIkPoleTargetBoneId(0),
    mName(),
    mRotateLimitEnabled(false),
    mRotateLimitMin(-3.14159265f),
    mRotateLimitMax(3.14159265f),
    mCopyRotationTargetBoneId(0),
    mCopyRotationWeight(1.0f),
    mCopyRotationOffset(0.0f),
    mHidden(false),
    mLocked(false),
    mIkWeightRuntime(1.0f),
    mFocus(),
    mSelect() {}

Bone2::Bone2(const Bone2& aRhs):
    TreeNodeBase(this),
    mOrigin(aRhs.mOrigin),
    mBoneId(aRhs.mBoneId),
    mLocalPos(aRhs.mLocalPos),
    mLocalAngle(aRhs.mLocalAngle),
    mRange(aRhs.mRange),
    mShape(aRhs.mShape),
    mBindingNodes(aRhs.mBindingNodes),
    mWorldPos(aRhs.mWorldPos),
    mWorldAngle(aRhs.mWorldAngle),
    mWorldLinear(aRhs.mWorldLinear),
    mWorldScaled(aRhs.mWorldScaled),
    mRotate(aRhs.mRotate),
    mTranslate(aRhs.mTranslate),
    mScale(aRhs.mScale),
    mIkTargetBoneId(aRhs.mIkTargetBoneId),
    mIkChainLength(aRhs.mIkChainLength),
    mIkPoleTargetBoneId(aRhs.mIkPoleTargetBoneId),
    mName(aRhs.mName),
    mRotateLimitEnabled(aRhs.mRotateLimitEnabled),
    mRotateLimitMin(aRhs.mRotateLimitMin),
    mRotateLimitMax(aRhs.mRotateLimitMax),
    mCopyRotationTargetBoneId(aRhs.mCopyRotationTargetBoneId),
    mCopyRotationWeight(aRhs.mCopyRotationWeight),
    mCopyRotationOffset(aRhs.mCopyRotationOffset),
    mHidden(false),
    mLocked(false),
    mIkWeightRuntime(1.0f),
    mFocus(),
    mSelect() {}

Bone2::~Bone2() { qDeleteAll(children().begin(), children().end()); }

void Bone2::reserveBoneId(int aValue) {
    if (aValue <= 0 || aValue < sNextBoneId) {
        return;
    }
    if (aValue == std::numeric_limits<int>::max()) {
        sNextBoneId = aValue;
    } else {
        sNextBoneId = aValue + 1;
    }
}

bool Bone2::hasSameAuthoredGeometry(const Bone2& aRhs) const {
    // Parent presence is part of the field: the build skips a parentless bone
    // entirely, so a same-id bone that gained or lost its parent is a
    // different envelope even when the rest matches.
    if (bool(parent()) != bool(aRhs.parent())) {
        return false;
    }
    if (localPos() != aRhs.localPos() || localAngle() != aRhs.localAngle()) {
        return false;
    }
    for (int i = 0; i < 2; ++i) {
        if (range(i) != aRhs.range(i)) {
            return false;
        }
    }
    return shape().hasSameAuthoredGeometry(aRhs.shape());
}

void Bone2::setWorldPos(const QVector2D& aWorldPos, const Bone2* aParent) {
    XC_ASSERT(!mOrigin);

    if (aParent) {
        const QVector2D dir = aWorldPos - aParent->worldPos();
        mLocalPos = QVector2D(dir.length(), 0.0f);
        mLocalAngle =
            util::MathUtil::getAngleDifferenceRad(aParent->worldAngle(), util::MathUtil::getAngleRad(dir)) - mRotate;
        // The rest editor writes the rest geometry; a runtime translation is a
        // pose field and is not part of that geometry.
        mTranslate = QVector2D();
    } else {
        mLocalPos = aWorldPos;
        mLocalAngle = 0.0f - mRotate;
        mTranslate = QVector2D();
    }
}

void Bone2::setLocalGeometry(const QVector2D& aLocalPos, float aLocalAngle) {
    XC_ASSERT(!mOrigin);
    mLocalPos = aLocalPos;
    mLocalAngle = aLocalAngle;
}

void Bone2::setShape(const BoneShape& aShape) {
    XC_ASSERT(!mOrigin);
    mShape = aShape;
}

const BoneShape& Bone2::shape() const { return mOrigin ? mOrigin->mShape : mShape; }

QList<ObjectNode*>& Bone2::bindingNodes() {
    XC_ASSERT(!mOrigin);
    return mBindingNodes;
}
const QList<ObjectNode*>& Bone2::bindingNodes() const {
    XC_ASSERT(!mOrigin);
    return mBindingNodes;
}

bool Bone2::isBinding(const ObjectNode& aNode) const {
    for (const auto node : mBindingNodes) {
        if (node == &aNode)
            return true;
    }
    return false;
}

void Bone2::setRotate(float aRotate) { mRotate = aRotate; }

float Bone2::rotate() const { return mRotate; }

void Bone2::setTranslate(const QVector2D& aTranslate) { mTranslate = aTranslate; }

const QVector2D& Bone2::translate() const { return mTranslate; }

void Bone2::setScale(const QVector2D& aScale) { mScale = aScale; }

const QVector2D& Bone2::scale() const { return mScale; }

void Bone2::setIkConstraint(int aTargetBoneId, int aChainLength) {
    XC_ASSERT(!mOrigin);
    mIkTargetBoneId = aTargetBoneId > 0 ? aTargetBoneId : 0;
    mIkChainLength = aTargetBoneId > 0 ? std::max(0, aChainLength) : 0;
}

int Bone2::ikTargetBoneId() const { return mOrigin ? mOrigin->mIkTargetBoneId : mIkTargetBoneId; }

int Bone2::ikChainLength() const { return mOrigin ? mOrigin->mIkChainLength : mIkChainLength; }

bool Bone2::hasIkConstraint() const { return ikTargetBoneId() > 0 && ikChainLength() >= 1; }

bool Bone2::ikTargetReachable(const Bone2& aTarget) const {
    if (!hasIkConstraint() || &aTarget == this || aTarget.boneId() != ikTargetBoneId()) {
        return false;
    }
    constexpr float kTolerance = 0.5f;
    float reach = 0.0f;
    const Bone2* base = this;
    for (int i = 0; i < ikChainLength() && base->parent(); ++i) {
        reach += (base->worldPos() - base->parent()->worldPos()).length();
        base = base->parent();
    }
    return (aTarget.worldPos() - base->worldPos()).length() <= reach + kTolerance;
}

void Bone2::setIkPoleTarget(int aTargetBoneId) {
    XC_ASSERT(!mOrigin);
    mIkPoleTargetBoneId = aTargetBoneId > 0 ? aTargetBoneId : 0;
}

int Bone2::ikPoleTargetBoneId() const {
    return mOrigin ? mOrigin->mIkPoleTargetBoneId : mIkPoleTargetBoneId;
}

bool Bone2::hasIkPoleTarget() const { return ikPoleTargetBoneId() > 0; }

void Bone2::setName(const QString& aName) {
    XC_ASSERT(!mOrigin);
    mName = aName;
}

const QString& Bone2::name() const { return mOrigin ? mOrigin->mName : mName; }

void Bone2::setRotateLimit(bool aEnabled, float aMin, float aMax) {
    XC_ASSERT(!mOrigin);
    mRotateLimitEnabled = aEnabled;
    mRotateLimitMin = std::min(aMin, aMax);
    mRotateLimitMax = std::max(aMin, aMax);
}

bool Bone2::hasRotateLimit() const {
    const Bone2& source = mOrigin ? *mOrigin : *this;
    return source.mRotateLimitEnabled;
}

float Bone2::rotateLimitMin() const { return mOrigin ? mOrigin->mRotateLimitMin : mRotateLimitMin; }

float Bone2::rotateLimitMax() const { return mOrigin ? mOrigin->mRotateLimitMax : mRotateLimitMax; }

void Bone2::setCopyRotation(int aTargetBoneId, float aWeight, float aOffset) {
    XC_ASSERT(!mOrigin);
    mCopyRotationTargetBoneId = aTargetBoneId > 0 ? aTargetBoneId : 0;
    mCopyRotationWeight = std::max(0.0f, std::min(1.0f, aWeight));
    mCopyRotationOffset = aOffset;
    if (mCopyRotationTargetBoneId == 0) {
        mCopyRotationWeight = 1.0f;
        mCopyRotationOffset = 0.0f;
    }
}

int Bone2::copyRotationTargetBoneId() const {
    return mOrigin ? mOrigin->mCopyRotationTargetBoneId : mCopyRotationTargetBoneId;
}

float Bone2::copyRotationWeight() const {
    return mOrigin ? mOrigin->mCopyRotationWeight : mCopyRotationWeight;
}

float Bone2::copyRotationOffset() const {
    return mOrigin ? mOrigin->mCopyRotationOffset : mCopyRotationOffset;
}

bool Bone2::hasCopyRotation() const {
    return copyRotationTargetBoneId() > 0 && copyRotationWeight() > 0.0f;
}

const QVector2D& Bone2::localPos() const { return mOrigin ? mOrigin->mLocalPos : mLocalPos; }

float Bone2::localAngle() const { return mOrigin ? mOrigin->mLocalAngle : mLocalAngle; }

void Bone2::setRange(int aIndex, const QVector2D& aRange) {
    XC_ASSERT(!mOrigin);
    XC_ASSERT(0 <= aIndex && aIndex < 2);
    mRange.at(aIndex) = aRange;
}

const QVector2D& Bone2::range(int aIndex) const {
    XC_ASSERT(0 <= aIndex && aIndex < 2);
    return mOrigin ? mOrigin->mRange.at(aIndex) : mRange.at(aIndex);
}

bool Bone2::hasValidRange() const {
    return mOrigin ? mOrigin->hasValidRange() : (!mRange[0].isNull() || !mRange[1].isNull());
}

QVector2D Bone2::blendedRange(float aRate) const {
    return mOrigin ? mOrigin->blendedRange(aRate) : (mRange[0] * (1.0f - aRate) + mRange[1] * aRate);
}

void Bone2::updateWorldTransform() {
    const bool ownScale = mScale.x() != 1.0f || mScale.y() != 1.0f;
    if (parent()) {
        mWorldAngle = parent()->worldAngle() + localAngle() + mRotate;
        mWorldScaled = parent()->mWorldScaled || ownScale;
        if (mWorldScaled) {
            // The general form: the parent's full linear part places and spans
            // this bone's frame, so an ancestor's scale stretches the whole
            // subtree exactly (including the shear a non-uniform scale produces
            // under a rotation).
            const Linear2 relative =
                Linear2::rotation(localAngle() + mRotate) * Linear2::scaling(mScale);
            mWorldLinear = parent()->mWorldLinear * relative;
            mWorldPos = parent()->worldPos() + mWorldLinear.map(localPos() + mTranslate);
        } else {
            // The exact expression the skeleton has always used. An unscaled
            // bone must keep it bit for bit: a rotation composed from matrices
            // rounds differently from one built from the summed angle.
            mWorldLinear = Linear2::rotation(mWorldAngle);
            const QVector2D local = localPos() + mTranslate;
            const QVector2D dir = util::MathUtil::getRotateVectorRad(local, mWorldAngle);
            mWorldPos = parent()->worldPos() + dir;
        }
    } else {
        // The root has no parent to inherit an angle from; its own pose rotation
        // is the rig's root rotation. The old code dropped it, which made the
        // first bone the one bone the pose editor could not rotate.
        mWorldAngle = localAngle() + mRotate;
        mWorldScaled = ownScale;
        mWorldLinear = ownScale
            ? Linear2::rotation(mWorldAngle) * Linear2::scaling(mScale)
            : Linear2::rotation(mWorldAngle);
        // Its own scale grows the frame the children hang from, never the root's
        // own origin.
        mWorldPos = localPos() + mTranslate;
    }

    for (auto child : children()) {
        child->updateWorldTransform();
    }
}

const QVector2D& Bone2::worldPos() const { return mWorldPos; }

float Bone2::worldAngle() const { return mWorldAngle; }

const Linear2& Bone2::worldLinear() const { return mWorldLinear; }

QMatrix4x4 Bone2::transformationMatrix(const QVector2D& aToPos, float aToAngle) const {
    static constexpr QVector3D kRotateAxis(0.0f, 0.0f, 1.0f);
    const float rotate = util::MathUtil::getDegreeFromRadian(aToAngle - worldAngle());

    QMatrix4x4 mtx;
    mtx.translate(aToPos.x(), aToPos.y());
    mtx.rotate(rotate, kRotateAxis);
    mtx.translate(-worldPos().x(), -worldPos().y());
    return mtx;
}

QMatrix4x4 Bone2::transformationMatrix(const Bone2& aTo) const {
    return transformationMatrix(aTo.worldPos(), aTo.worldAngle());
}

QMatrix4x4 Bone2::transformationMatrix(const QMatrix4x4& aToMtx) const {
    QMatrix4x4 myInvMtx;
    {
        static constexpr QVector3D kRotateAxis(0.0f, 0.0f, 1.0f);
        myInvMtx.rotate(-util::MathUtil::getDegreeFromRadian(worldAngle()), kRotateAxis);
        myInvMtx.translate(-worldPos().x(), -worldPos().y());
    }

    return aToMtx * myInvMtx;
}

Bone2* Bone2::createShadow() const {
    if (mOrigin) {
        return mOrigin->createShadow();
    }

    Bone2* shadow = new Bone2(*this);

    if (shadow) {
        shadow->mOrigin = this;
        shadow->mFocus = util::LifeLink::Node();
        shadow->mSelect = util::LifeLink::Node();

        // recursive
        for (auto child : children()) {
            Bone2* childShadow = child->createShadow();
            if (childShadow) {
                shadow->children().pushBack(childShadow);
            }
        }
    }
    return shadow;
}

bool Bone2::serialize(Serializer& aOut, int aAnimationVersion) const {
    aOut.writeID(this);
    aOut.writeID(mOrigin);

    aOut.write(mLocalPos);
    aOut.write(mLocalAngle);
    aOut.write(mRange[0]);
    aOut.write(mRange[1]);

    if (!mShape.serialize(aOut)) {
        return false;
    }

    aOut.write(static_cast<int>(mBindingNodes.count()));
    for (const auto node : mBindingNodes) {
        aOut.writeID(node);
    }

    aOut.write(mWorldPos);
    aOut.write(mWorldAngle);
    aOut.write(mRotate);
    if (aAnimationVersion >= kBoneTranslateScaleVersion) {
        aOut.write(mTranslate);
        aOut.write(mScale);
    }
    if (aAnimationVersion >= kBoneIkVersion) {
        aOut.write(mIkTargetBoneId);
        aOut.write(mIkChainLength);
    }
    if (aAnimationVersion >= kBoneIkPoleVersion) {
        aOut.write(mIkPoleTargetBoneId);
    }
    if (aAnimationVersion >= kBoneNameVersion) {
        aOut.write(mName);
    }
    if (aAnimationVersion >= kBoneRotateLimitVersion) {
        aOut.write(mRotateLimitEnabled);
        aOut.write(mRotateLimitMin);
        aOut.write(mRotateLimitMax);
    }
    if (aAnimationVersion >= kBoneCopyRotationVersion) {
        aOut.write(mCopyRotationTargetBoneId);
        aOut.write(mCopyRotationWeight);
        aOut.write(mCopyRotationOffset);
    }

    // Format 0.22: the stable identity the authored weights address. Written
    // after the historical fields so a 0.21 reader's layout is untouched; the
    // reader gates on the version.
    aOut.write(boneId());

    return aOut.checkStream();
}

template<typename vec2d>
static void addVecToJson(vec2d vector, QJsonObject* json, QString varName) {
    json->insert(varName + QStringLiteral("X"), vector.x());
    json->insert(varName + QStringLiteral("Y"), vector.y());
}

static QVector2D objToVec(QJsonObject obj, const QString& varName) {
    return {static_cast<float>(obj[varName + QStringLiteral("X")].toDouble()), static_cast<float>(obj[varName + QStringLiteral("Y")].toDouble())};
}

static ObjectNode* getChild(ObjectNode* aNode, const QString& aName) {
    for (const auto child : aNode->children()) {
        if (child->name() == aName) { return child; }
        if (!child->children().empty()) {
            if (const auto recChild = getChild(child, aName)) { return recChild; }
        }
    }
    return nullptr;
}

static ObjectNode* getNode(Project* aProject, const QString& aName) {
    auto curNode = aProject->objectTree().topNode();
    if (curNode->name() == aName) { return curNode; }
    while (curNode) {
        if (const auto recChild = getChild(curNode, aName)) { return recChild; }
        curNode = curNode->nextSib();
    }
    return nullptr;
}

void Bone2::deserializeFromJson(QJsonObject json, Project* aProject, const Bone2* origin) {
    // Maybe I'll handle this at some point but since by necessity the caches will be wiped i don't see the point
    json = json[QStringLiteral("Bone")].toObject();
   [[maybe_unused]]const sint32 originId = json[QStringLiteral("OriginID")].toInt();
    mOrigin = origin;
    // A key pasted within the project keeps the ids its baked weights address;
    // an older clipboard has none and keeps the fresh constructor id.
    const int storedBoneId = json[QStringLiteral("StableBoneId")].toInt();
    if (storedBoneId > 0) {
        reserveBoneId(storedBoneId);
        mBoneId = storedBoneId;
    }
    mLocalPos = objToVec(json, QStringLiteral("LocalPos"));
    mLocalAngle = static_cast<float>(json[QStringLiteral("LocalAngle")].toDouble());
    mRange[0] = objToVec(json, QStringLiteral("Range0"));
    mRange[1] = objToVec(json, QStringLiteral("Range1"));
    mShape.deserializeFromJson(json);
    mWorldPos = objToVec(json, QStringLiteral("WorldPos"));
    mWorldAngle = static_cast<float>(json[QStringLiteral("WorldAngle")].toDouble());
    mRotate = static_cast<float>(json[QStringLiteral("Rotate")].toDouble());
    mTranslate = objToVec(json, QStringLiteral("Translate"));
    // A clipboard from before the scale field carries none: one is the rest
    // scale, so the pasted pose is the same as the copied one.
    mScale = QVector2D(
        static_cast<float>(json[QStringLiteral("ScaleX")].toDouble(1.0)),
        static_cast<float>(json[QStringLiteral("ScaleY")].toDouble(1.0))
    );
    mIkTargetBoneId = json[QStringLiteral("IkTarget")].toInt(0);
    mIkChainLength = json[QStringLiteral("IkChain")].toInt(0);
    mIkPoleTargetBoneId = json[QStringLiteral("IkPoleTarget")].toInt(0);
    mName = json[QStringLiteral("Name")].toString();
    mRotateLimitEnabled = json[QStringLiteral("RotateLimit")].toBool();
    mRotateLimitMin = static_cast<float>(json[QStringLiteral("RotateLimitMin")].toDouble(-M_PI));
    mRotateLimitMax = static_cast<float>(json[QStringLiteral("RotateLimitMax")].toDouble(M_PI));
    mCopyRotationTargetBoneId = json[QStringLiteral("CopyRotationTarget")].toInt(0);
    mCopyRotationWeight = static_cast<float>(json[QStringLiteral("CopyRotationWeight")].toDouble(1.0));
    mCopyRotationOffset = static_cast<float>(json[QStringLiteral("CopyRotationOffset")].toDouble(0.0));
    // TODO: Testing
    const int bindCount = json[QStringLiteral("Nodes")].toInt();
    if (bindCount < 0) {
        for (int i = 0; i < bindCount; ++i) {
            const QString nodeName = json[QStringLiteral("Nodes")].toArray()[i].toString();
            if (auto* node = getNode(aProject, nodeName)) {
                mBindingNodes.push_back(node);
            }
        }
    }
    const int childCount = json[QStringLiteral("ChildCount")].toInt();
    // iterate children
    for (int i = 0; i < childCount; ++i) {
        auto* child = new Bone2();
        this->children().pushBack(child);
        child->deserializeFromJson(json[QStringLiteral("Children")].toArray()[i].toObject(), aProject, nullptr);
    }
}

QJsonObject Bone2::serializeToJson() {
    QJsonObject bone;
    const auto id = boneIDAssigner.getId(this);
    bone[QStringLiteral("BoneID")] = id;
    bone[QStringLiteral("StableBoneId")] = boneId();
    bone[QStringLiteral("OriginID")] = boneIDAssigner.getId(mOrigin);
    addVecToJson(mLocalPos, &bone, QStringLiteral("LocalPos"));
    bone[QStringLiteral("LocalAngle")] = mLocalAngle;
    addVecToJson(mRange.at(0), &bone, QStringLiteral("Range0"));
    addVecToJson(mRange.at(1), &bone, QStringLiteral("Range1"));
    bone[QStringLiteral("Shape")] = mShape.serializeToJson();
    addVecToJson(mWorldPos, &bone, QStringLiteral("WorldPos"));
    bone[QStringLiteral("WorldAngle")] = mWorldAngle;
    bone[QStringLiteral("Rotate")] = mRotate;
    addVecToJson(mTranslate, &bone, QStringLiteral("Translate"));
    addVecToJson(mScale, &bone, QStringLiteral("Scale"));
    bone[QStringLiteral("IkTarget")] = mIkTargetBoneId;
    bone[QStringLiteral("IkChain")] = mIkChainLength;
    bone[QStringLiteral("IkPoleTarget")] = mIkPoleTargetBoneId;
    bone[QStringLiteral("Name")] = mName;
    bone[QStringLiteral("RotateLimit")] = mRotateLimitEnabled;
    bone[QStringLiteral("RotateLimitMin")] = mRotateLimitMin;
    bone[QStringLiteral("RotateLimitMax")] = mRotateLimitMax;
    bone[QStringLiteral("CopyRotationTarget")] = mCopyRotationTargetBoneId;
    bone[QStringLiteral("CopyRotationWeight")] = mCopyRotationWeight;
    bone[QStringLiteral("CopyRotationOffset")] = mCopyRotationOffset;
    bone[QStringLiteral("NodeSize")] = mBindingNodes.size();
    QJsonArray nodes;
    for (const auto node : mBindingNodes) {
        nodes.append(node->name());
    }
    bone[QStringLiteral("Nodes")] = nodes;
    bone[QStringLiteral("ChildCount")] = static_cast<int>(children().size());
    QJsonArray boneArray;
    for (const auto child : children()) {
        QJsonObject childBone;
        childBone[QStringLiteral("Bone")] = child->serializeToJson();
        boneArray.append(childBone);
    }
    bone[QStringLiteral("Children")] = boneArray;
    return bone;
}

bool Bone2::deserialize(Deserializer& aIn, int aAnimationVersion) {
    mHidden = false;
    mLocked = false;
    mIkWeightRuntime = 1.0f;
    if (!aIn.bindIDData(this)) {
        return aIn.errored(QStringLiteral("failed to bind reference id"));
    }

    // order to write a pointer later
    {
        auto solver = [=](void* aPtr) { this->mOrigin = (Bone2*)aPtr; };
        if (!aIn.orderIDData(solver)) {
            return aIn.errored(QStringLiteral("invalid reference id"));
        }
    }

    aIn.read(mLocalPos);
    aIn.read(mLocalAngle);
    aIn.read(mRange[0]);
    aIn.read(mRange[1]);

    if (!mShape.deserialize(aIn)) {
        return false;
    }

    {
        int bindCount = 0;
        aIn.read(bindCount);
        if (bindCount < 0)
            return false;

        for (int i = 0; i < bindCount; ++i) {
            auto solver = [=](void* aPtr) {
                if (aPtr) {
                    this->mBindingNodes.push_back((ObjectNode*)aPtr);
                }
            };
            if (!aIn.orderIDData(solver)) {
                return aIn.errored(QStringLiteral("invalid reference id"));
            }

            if (aIn.failure()) {
                return aIn.errored(QStringLiteral("stream error"));
            }
        }
    }

    aIn.read(mWorldPos);
    aIn.read(mWorldAngle);
    aIn.read(mRotate);
    if (aAnimationVersion >= kBoneTranslateScaleVersion) {
        aIn.read(mTranslate);
        aIn.read(mScale);
    }
    if (aAnimationVersion >= kBoneIkVersion) {
        aIn.read(mIkTargetBoneId);
        aIn.read(mIkChainLength);
        if (mIkTargetBoneId < 0 || mIkChainLength < 0) {
            return aIn.errored(QStringLiteral("invalid IK constraint"));
        }
    }
    if (aAnimationVersion >= kBoneIkPoleVersion) {
        aIn.read(mIkPoleTargetBoneId);
        if (mIkPoleTargetBoneId < 0) {
            return aIn.errored(QStringLiteral("invalid IK pole target"));
        }
    }
    if (aAnimationVersion >= kBoneNameVersion) {
        aIn.read(mName, 256);
    }
    if (aAnimationVersion >= kBoneRotateLimitVersion) {
        aIn.read(mRotateLimitEnabled);
        aIn.read(mRotateLimitMin);
        aIn.read(mRotateLimitMax);
        if (mRotateLimitMin > mRotateLimitMax) {
            std::swap(mRotateLimitMin, mRotateLimitMax);
        }
    }
    if (aAnimationVersion >= kBoneCopyRotationVersion) {
        aIn.read(mCopyRotationTargetBoneId);
        aIn.read(mCopyRotationWeight);
        aIn.read(mCopyRotationOffset);
        if (mCopyRotationTargetBoneId < 0 || mCopyRotationWeight < 0.0f || 1.0f < mCopyRotationWeight) {
            return aIn.errored(QStringLiteral("invalid copy rotation"));
        }
    }

    // Format 0.22: the stable identity (see boneId()). A 0.21 file has no id
    // and keeps the fresh one the constructor assigned; every later save writes
    // it, so an old rig gains stable identity without a migration pass.
    if (aIn.version().majorVersion() == 0 && aIn.version().minorVersion() >= 22) {
        int id = 0;
        aIn.read(id);
        if (id <= 0) {
            return aIn.errored(QStringLiteral("invalid bone id"));
        }
        reserveBoneId(id);
        mBoneId = id;
    }

    return aIn.checkStream();
}

} // namespace core
