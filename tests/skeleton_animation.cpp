// Rest-rig animation contract: one skeleton, per-bone channel tracks, a sampled
// pose, and the timeline's slot addressing.
//
// Pinned here:
//   1 two bones can be keyed at different frames with different easings;
//   2 a rotation channel is a DELTA from the rest bone's own rotate;
//   3 translation moves the bone and its children;
//   4 the root's pose rotation is applied (the old Bone2 ignored it);
//   5 a legacy BoneKey + PoseKey converts to the same sampled pose;
//   6 the timeline addresses a bone channel by a slot whose keys are real
//     ChannelKeys, so the timeline selection machinery can use it.
//
// harness: Qt Test (QTEST_GUILESS_MAIN: skeletons, channels, a stream and the
// graph models; no widget, window or GL context). One slot per numbered section;
// each builds the rig it needs.
#include <QTest>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <sstream>

#include <QCoreApplication>
#include <QVersionNumber>

#include "XCAssert.h"
#include "gui/AudioPlaybackWidget.h"
#include "core/BoneKey.h"
#include "core/ChannelKey.h"
#include "core/Deserializer.h"
#include "core/FolderNode.h"
#include "core/PoseKey.h"
#include "core/PosePalette.h"
#include "core/Serializer.h"
#include "core/Skeleton.h"
#include "core/TimeInfo.h"
#include "core/TimeKeyType.h"
#include "core/TimeLine.h"
#include "ctrl/bone/bone_WeightTargets.h"
#include "ctrl/graph/graph_Channel.h"
#include "ctrl/graph/graph_Curve.h"
#include "ctrl/pose/pose_SkeletonCommand.h"
#include "gl/DeviceInfo.h"
#include "util/Easing.h"
#include "util/IProgressReporter.h"
#include "util/Range.h"
#include "util/StreamWriter.h"

namespace {

class HarnessAssertHandler: public XCAssertHandler {
public:
    void failure() const override { std::abort(); }
};

class HarnessErrorHandler: public XCErrorHandler {
public:
    void critical(const QString&, const QString&, const QString&) const override { std::abort(); }
};

HarnessAssertHandler gAssertHandler;
HarnessErrorHandler gErrorHandler;

int failures = 0;

// Non-fatal, like the old reporter: a section reports every check it can.
void check(bool aOk, const char* aWhat) {
    if (!aOk) {
        ++failures;
    }
    QTest::qVerify(aOk, aWhat, "", __FILE__, __LINE__);
}

bool near(float aLhs, float aRhs, float aEpsilon = 1e-4f) {
    return std::fabs(aLhs - aRhs) <= aEpsilon;
}

core::TimeInfo info(int aFrame, int aMin = 0, int aMax = 30, bool aLoop = false) {
    core::TimeInfo time;
    time.frame = core::Frame(aFrame);
    time.frameRange = util::Range(aMin, aMax);
    time.loop = aLoop;
    return time;
}

struct Rig {
    core::Skeleton skeleton;
    core::Bone2* root = nullptr;
    core::Bone2* child = nullptr;

    Rig() {
        root = new core::Bone2();
        root->setWorldPos(QVector2D(100.0f, 100.0f), nullptr);
        root->updateWorldTransform();
        skeleton.topBones().push_back(root);

        child = new core::Bone2();
        child->setWorldPos(QVector2D(200.0f, 100.0f), root);
        root->children().pushBack(child);
        root->updateWorldTransform();
    }
};

// ---------------------------------------------------------------------------
// 1. Independent per-bone channels and translation.
// ---------------------------------------------------------------------------
void sectionChannels() {
    Rig rig;
    const int rootId = rig.root->boneId();
    const int childId = rig.child->boneId();

    core::ChannelTrack& rootRot = rig.skeleton.ensureTrack(rootId, core::Skeleton::Channel_Rotate);
    rootRot.insertKey(0, 0.0f);
    rootRot.insertKey(10, 0.5f);

    core::ChannelTrack& childRot = rig.skeleton.ensureTrack(childId, core::Skeleton::Channel_Rotate);
    childRot.insertKey(5, 0.25f);
    childRot.insertKey(15, -0.25f);

    check(rig.skeleton.ensureTrack(rootId, core::Skeleton::Channel_TranslateX).isEmpty(),
          "an untouched channel is empty");

    core::PoseKey::Data pose;
    rig.skeleton.samplePose(info(5), pose);
    check(pose.topBones().size() == 1, "one top bone in the sampled pose");
    check(near(pose.topBones().at(0)->rotate(), 0.25f),
          "root rotation interpolates its own keys");
    check(near((**pose.topBones().at(0)->children().at(0)).rotate(), 0.25f),
          "child rotation is sampled at its own exact key, independent of the root's");

    check(near(pose.topBones().at(0)->worldAngle(), 0.25f),
          "root pose rotation reaches the world angle");
    check(near((**pose.topBones().at(0)->children().at(0)).worldAngle(), 0.5f),
          "child world angle is parent + child pose");

    core::ChannelTrack& rootX = rig.skeleton.ensureTrack(rootId, core::Skeleton::Channel_TranslateX);
    rootX.insertKey(0, 0.0f);
    rootX.insertKey(10, 10.0f);
    rig.skeleton.samplePose(info(10), pose);
    check(near(pose.topBones().at(0)->rotate(), 0.5f), "root reaches its second key");
    check(near(pose.topBones().at(0)->worldPos().x(), 110.0f), "translation moves the root");
    const float childX = 110.0f + 100.0f * std::cos(0.5f);
    check(near((**pose.topBones().at(0)->children().at(0)).worldPos().x(), childX),
          "translation carries the subtree through the parent rotation");

    check(rig.skeleton.authoredTrackCount() == 3, "three authored channels");
    std::printf("[1] independent bone channels, root rotation and translation ok\n");
}

// ---------------------------------------------------------------------------
// 2. A rest rotate is the channel's baseline, not a value to erase.
// ---------------------------------------------------------------------------
void sectionRestOffset() {
    Rig rig;
    rig.root->setRotate(0.2f);
    rig.root->updateWorldTransform();
    const int rootId = rig.root->boneId();

    core::PoseKey::Data pose;
    rig.skeleton.samplePose(info(0), pose);
    check(near(pose.topBones().at(0)->rotate(), 0.2f),
          "an unauthored rotation reproduces the rest offset");

    rig.skeleton.ensureTrack(rootId, core::Skeleton::Channel_Rotate).insertKey(0, 0.3f);
    rig.skeleton.samplePose(info(0), pose);
    check(near(pose.topBones().at(0)->rotate(), 0.3f),
          "an authored channel is absolute (the rest offset is already in the tree)");

    std::printf("[2] rest rotation baseline ok\n");
}

// ---------------------------------------------------------------------------
// 3. Legacy BoneKey + PoseKey converts to the same pose.
// ---------------------------------------------------------------------------
void sectionLegacy() {
    core::BoneKey rest;
    auto* root = new core::Bone2();
    root->setWorldPos(QVector2D(100.0f, 100.0f), nullptr);
    root->updateWorldTransform();
    rest.data().topBones().push_back(root);

    auto* child = new core::Bone2();
    child->setWorldPos(QVector2D(200.0f, 100.0f), root);
    root->children().pushBack(child);
    root->updateWorldTransform();

    core::PoseKey poseKey;
    poseKey.setFrame(12);
    poseKey.data().createBonesBy(rest);
    poseKey.data().topBones().at(0)->setRotate(0.4f);
    (**poseKey.data().topBones().at(0)->children().at(0)).setRotate(0.9f);

    QMap<int, core::TimeKey*> poses;
    poses.insert(12, &poseKey);
    QString error;
    auto converted = core::Skeleton::fromLegacy(rest, poses, &error);
    check(converted != nullptr, "legacy conversion returns a skeleton");

    if (converted) {
        check(converted->authoredTrackCount() == 2, "one rotation channel per posed bone");
        core::PoseKey::Data pose;
        converted->samplePose(info(12), pose);
        check(near(pose.topBones().at(0)->rotate(), 0.4f), "legacy root rotation survives");
        check(near((**pose.topBones().at(0)->children().at(0)).rotate(), 0.9f),
              "legacy child rotation survives");
        check(converted->findBone(root->boneId()) != nullptr,
              "legacy bone id is the converted bone id");
    }

    std::printf("[3] legacy BoneKey + PoseKey conversion ok\n");
}

// ---------------------------------------------------------------------------
// 4. A pose gesture writes/undoes one channel key per touched bone.
// ---------------------------------------------------------------------------
void sectionCommand() {
    Rig rig;
    const int rootId = rig.root->boneId();

    // The scratch pose is the EDITOR's view and dies with it; the command must
    // address the document by boneId, never hold a Bone2* into that scratch (an
    // undo after the editor closed would dangle).
    ctrl::pose::SkeletonPoseCommand::Edit edit;
    {
        core::PoseKey::Data scratch;
        rig.skeleton.samplePose(info(5), scratch);
        edit = ctrl::pose::SkeletonPoseCommand::capture(
            rig.skeleton, *scratch.topBones().at(0), 5, core::Skeleton::Channel_Rotate, 0.7f
        );
    }
    ctrl::pose::SkeletonPoseCommand command(
        rig.skeleton, 5, QVector<ctrl::pose::SkeletonPoseCommand::Edit>{ edit }
    );

    command.redo();
    const core::ChannelKey* key = rig.skeleton.ensureTrack(rootId, core::Skeleton::Channel_Rotate).keyAt(5);
    check(key != nullptr, "the pose command creates a channel key");
    check(key && near(key->value(), 0.7f), "the key carries the absolute pose rotation");

    command.undo();
    check(!rig.skeleton.ensureTrack(rootId, core::Skeleton::Channel_Rotate).hasKey(5),
          "undo removes the key the gesture created (there was no previous key)");

    command.redo();
    command.modifyValue(0.9f);
    key = rig.skeleton.ensureTrack(rootId, core::Skeleton::Channel_Rotate).keyAt(5);
    check(key && near(key->value(), 0.9f), "a continuing drag rewrites the same key");

    std::printf("[4] pose channel command, undo/redo and drag rewrite ok\n");
}

// ---------------------------------------------------------------------------
// 5. A duplicated rig gets the rest tree and every authored channel.
// ---------------------------------------------------------------------------
void sectionCopy() {
    Rig rig;
    const int rootId = rig.root->boneId();
    const int childId = rig.child->boneId();
    rig.skeleton.ensureTrack(rootId, core::Skeleton::Channel_Rotate)
        .insertKey(2, 0.4f);
    rig.skeleton.ensureTrack(childId, core::Skeleton::Channel_TranslateX)
        .insertKey(7, 12.0f);

    core::Skeleton copy;
    copy.copyFrom(rig.skeleton);
    check(copy.findBone(rootId) != nullptr, "a copied rig keeps bone ids");
    check(copy.authoredTrackCount() == 2, "a copied rig carries every authored channel");

    core::PoseKey::Data pose;
    copy.samplePose(info(2), pose);
    check(near(pose.topBones().at(0)->rotate(), 0.4f), "the copied root channel samples");
    copy.samplePose(info(7), pose);
    check(near((**pose.topBones().at(0)->children().at(0)).translate().x(), 12.0f),
          "the copied child translation samples");

    // The copy's channels are independent objects.
    copy.ensureTrack(rootId, core::Skeleton::Channel_Rotate).setKeyValue(2, 0.9f);
    rig.skeleton.samplePose(info(2), pose);
    check(near(pose.topBones().at(0)->rotate(), 0.4f), "editing the copy does not reach the source");
    copy.samplePose(info(2), pose);
    check(near(pose.topBones().at(0)->rotate(), 0.9f), "the copy sees its own edit");

    std::printf("[5] rig copy: ids, channels and independence ok\n");
}

// ---------------------------------------------------------------------------
// 6. The graph reads and writes a skeleton channel as an ordinary ChannelKey.
// ---------------------------------------------------------------------------
void sectionGraphChannel() {
    core::TimeLine line;
    core::Skeleton& skeleton = line.ensureSkeleton();
    auto* root = new core::Bone2();
    root->setWorldPos(QVector2D(0.0f, 0.0f), nullptr);
    skeleton.topBones().push_back(root);
    root->updateWorldTransform();
    skeleton.ensureTrack(root->boneId(), core::Skeleton::Channel_Rotate)
        .insertKey(3, 0.5f);
    const int slot = skeleton.slotFor(root->boneId(), core::Skeleton::Channel_Rotate);

    const ctrl::graph::Channel channel(core::TimeKeyType_Skeleton, slot);
    check(channel.isInterpolated(), "a skeleton channel is eased");
    const core::ChannelKey* key = line.channelKey(core::TimeKeyType_Skeleton, slot, 3);
    check(key != nullptr, "the graph channel resolves its key");
    if (!key) {
        return;
    }
    check(near(channel.value(*key), 0.5f), "the graph reads a skeleton key");
    check(channel.writeValue(*const_cast<core::ChannelKey*>(key), 0.7f),
          "the graph writes a skeleton key");
    check(near(key->value(), 0.7f), "the write reaches the ChannelKey");

    const ctrl::graph::Curve curve(line, channel);
    check(curve.keys().size() == 1, "the curve sees the skeleton key");
    check(near(curve.sample(core::Frame(3)), 0.7f), "the curve samples the skeleton value");
    check(ctrl::graph::Curve::easingOf(*key, core::TimeKeyType_Skeleton, slot) != nullptr,
          "the key's easing is reachable through the one bridge");

    std::printf("[6] graph channel/curve skeleton support ok\n");
}

// ---------------------------------------------------------------------------
// 7. A nested rest rig is its own owner for the selection/weight walk.
// ---------------------------------------------------------------------------
void sectionNestedOwner() {
    // A FolderNode owns its children (its destructor deletes them), so the tree
    // is heap-built and the root releases it once.
    auto* outer = new core::FolderNode(QStringLiteral("outer"));
    auto* inner = new core::FolderNode(QStringLiteral("inner"));
    auto* target = new core::FolderNode(QStringLiteral("target"));
    outer->children().pushBack(inner);
    inner->children().pushBack(target);

    auto* outerBone = new core::Bone2();
    outerBone->setWorldPos(QVector2D(0.0f, 0.0f), nullptr);
    outer->timeLine()->ensureSkeleton().topBones().push_back(outerBone);
    auto* innerBone = new core::Bone2();
    innerBone->setWorldPos(QVector2D(1.0f, 0.0f), nullptr);
    inner->timeLine()->ensureSkeleton().topBones().push_back(innerBone);

    const core::TimeInfo time = info(0);
    check(ctrl::bone::rigOwnerOf(*target, time) == inner,
          "the nearest non-empty rest rig owns a descendant, not the outer rig");
    const QVector<core::ObjectNode*> selection{ target };
    check(ctrl::bone::commonRigOwner(selection, time) == inner,
          "a layer selection resolves to its nested rest rig");

    // An empty skeleton is a tool state, not a boundary.
    outer->timeLine()->clearSkeleton();
    check(ctrl::bone::rigOwnerOf(*target, time) == inner,
          "an empty outer skeleton does not steal the inner owner");

    // Detach before releasing: a FolderNode's destructor deletes its children,
    // and the tree is released explicitly in a known order here.
    outer->children().clear();
    inner->children().clear();
    delete target;
    delete inner;
    delete outer;
    std::printf("[7] nested rest-rig ownership ok\n");
}

// ---------------------------------------------------------------------------
// 8. Per-bone scale: sampled, composed through the tree, and skinned by matrix.
// ---------------------------------------------------------------------------
void sectionScale() {
    Rig rig;
    const int rootId = rig.root->boneId();
    const int childId = rig.child->boneId();
    rig.root->setRotate(0.0f);
    rig.root->updateWorldTransform();

    // An unauthored scale is the rest scale, and the whole tree stays on the
    // rigid (rotation-only) path.
    core::PoseKey::Data pose;
    rig.skeleton.samplePose(info(0), pose);
    check(near(pose.topBones().at(0)->scale().x(), 1.0f)
          && near(pose.topBones().at(0)->scale().y(), 1.0f),
          "an unauthored scale samples as one");
    check(!pose.topBones().at(0)->worldScaled(), "an unscaled pose takes the rigid path");

    core::PosePalette rigidPalette;
    {
        core::PosePalette::KeyPair pair = { &rig.skeleton.restKey().data(), &pose };
        core::PosePalette::KeyPairs pairs;
        pairs.push_back(pair);
        rigidPalette.build(pairs);
    }
    check(!rigidPalette.hasScale(), "a rotation-only palette reports no scale");

    // Root scale X 2: the whole subtree stretches away from the root, and the
    // root's own origin does not move.
    rig.skeleton.findBone(rootId)->setName(QStringLiteral("Hip"));
    rig.skeleton.findBone(rootId)->setRotateLimit(true, -0.75f, 0.5f);
    rig.skeleton.findBone(rootId)->setCopyRotation(
        rig.skeleton.findBone(rig.child->boneId())->boneId(), 0.5f, 0.25f
    );
    rig.skeleton.ensureTrack(rootId, core::Skeleton::Channel_ScaleX).insertKey(0, 2.0f);
    rig.skeleton.samplePose(info(0), pose);
    check(near(pose.topBones().at(0)->worldPos().x(), 100.0f)
          && near(pose.topBones().at(0)->worldPos().y(), 100.0f),
          "a root's own scale does not move the root");
    const core::Bone2* poseChild = *pose.topBones().at(0)->children().at(0);
    check(near(poseChild->worldPos().x(), 300.0f) && near(poseChild->worldPos().y(), 100.0f),
          "a root's scale stretches its child's offset");
    check(pose.topBones().at(0)->worldScaled() && poseChild->worldScaled(),
          "the scale flag reaches the subtree");

    // The matrix palette is the skinning form: it maps the rest head/tail to the
    // posed head/tail for every bone, scale included.
    core::PosePalette scaledPalette;
    {
        core::PosePalette::KeyPair pair = { &rig.skeleton.restKey().data(), &pose };
        core::PosePalette::KeyPairs pairs;
        pairs.push_back(pair);
        scaledPalette.build(pairs);
    }
    check(scaledPalette.hasScale(), "a scaled palette reports its scale");
    check(scaledPalette.usedCount() == 2, "the palette carries both bones");

    // The upload form is 16 contiguous floats per bone. QMatrix4x4 is 68 bytes
    // in Qt 6, so its own storage cannot be the upload; the packed array is what
    // makes the std140 block line up.
    const auto packed = scaledPalette.packedMatrices();
    check(packed.count() == 2 * 16, "the matrix palette packs 16 floats per bone");
    for (int i = 0; i < scaledPalette.usedCount(); ++i) {
        bool same = true;
        for (int f = 0; f < 16; ++f) {
            same = same && packed.array()[i * 16 + f] == scaledPalette.matrices()[i].data()[f];
        }
        check(same, "a packed entry is its matrix's 16 floats");
    }

    const QMatrix4x4 childMtx = scaledPalette.matrices()[1];
    const QVector2D restHead(100.0f, 100.0f);
    const QVector2D restTail(200.0f, 100.0f);
    const QVector2D posedHead = childMtx.map(QVector3D(restHead)).toVector2D();
    const QVector2D posedTail = childMtx.map(QVector3D(restTail)).toVector2D();
    check(near(posedHead.x(), 100.0f) && near(posedHead.y(), 100.0f),
          "the skin matrix keeps the child's head at the parent's tail");
    check(near(posedTail.x(), 300.0f) && near(posedTail.y(), 100.0f),
          "the skin matrix carries the child's scale");

    // A child's own non-uniform scale is composed through its rotation: with a
    // 90-degree child and a root scaled X 2, the child's axis is world Y and is
    // NOT stretched (the root's X scale is perpendicular to it).
    rig.skeleton.ensureTrack(childId, core::Skeleton::Channel_Rotate)
        .insertKey(0, float(M_PI) * 0.5f);
    rig.skeleton.samplePose(info(0), pose);
    poseChild = *pose.topBones().at(0)->children().at(0);
    check(near(poseChild->worldPos().x(), 100.0f) && near(poseChild->worldPos().y(), 200.0f),
          "a rotated child's offset uses the parent's full linear part");
    const core::Linear2& childLinear = poseChild->worldLinear();
    const QVector2D childAxis = childLinear.map(QVector2D(1.0f, 0.0f));
    check(near(childAxis.x(), 0.0f) && near(childAxis.y(), 1.0f),
          "the child's world linear maps its axis to world Y, unstretched");

    std::printf("[8] per-bone scale: sampling, composition and skin matrix ok\n");
}

// ---------------------------------------------------------------------------
// 9. A scale gesture keys both channels as ONE command, and the channels
//    round-trip through the skeleton block.
// ---------------------------------------------------------------------------
class NullReporter: public util::IProgressReporter {
public:
    void setSection(const QString&) override {}
    void setMaximum(int) override {}
    void setProgress(int) override {}
    bool wasCanceled() const override { return false; }
};

gl::DeviceInfo makeDeviceInfo() {
    gl::DeviceInfo device;
    device.vender = "test";
    device.renderer = "test";
    device.version = "5";
    device.maxTextureSize = 16384;
    device.maxRenderBufferSize = 16384;
    return device;
}

void writeVersionedBone(core::Serializer& aOut, const core::Bone2& aBone, int aVersion) {
    aOut.write(static_cast<int>(aBone.children().size()));
    if (!aBone.serialize(aOut, aVersion)) {
        std::abort();
    }
    for (const core::Bone2* child : aBone.children()) {
        writeVersionedBone(aOut, *child, aVersion);
    }
}

std::string versionedSkeletonBytes(const core::Skeleton& aSkeleton, int aVersion) {
    std::stringstream stream;
    util::StreamWriter writer(stream);
    core::Serializer out(writer);
    out.write(aVersion);
    out.write(aSkeleton.bindFrame());
    if (aVersion >= 9) {
        out.write(1);
        if (aVersion >= 10) {
            out.write(aSkeleton.variantId(0));
        }
        out.write(QStringLiteral("Base"));
    }
    out.write(static_cast<int>(aSkeleton.topBones().size()));
    for (const core::Bone2* top : aSkeleton.topBones()) {
        writeVersionedBone(out, *top, aVersion);
    }
    out.write(0); // channel-bone count
    if (aVersion >= 8) {
        out.write(0); // pose-preset count
    }
    if (aVersion >= 9) {
        if (!aSkeleton.variantTrack().serialize(out)) {
            std::abort();
        }
    }
    if (aVersion >= 12) {
        out.write(0); // bone display count
    }
    return stream.str();
}

void sectionBlockVersionCompatibility() {
    Rig rig;
    auto* target = new core::Bone2();
    target->setWorldPos(QVector2D(50.0f, 50.0f), nullptr);
    rig.skeleton.topBones().push_back(target);
    target->updateWorldTransform();

    rig.root->setTranslate(QVector2D(3.0f, 4.0f));
    rig.root->setScale(QVector2D(1.25f, 0.75f));
    rig.root->setName(QStringLiteral("Root"));
    rig.root->setRotateLimit(true, -0.4f, 0.6f);
    rig.root->setIkConstraint(target->boneId(), 1);
    rig.root->setIkPoleTarget(target->boneId());
    rig.root->setCopyRotation(target->boneId(), 0.35f, 0.2f);

    static gl::DeviceInfo device = makeDeviceInfo();
    NullReporter reporter;
    for (int version = core::Skeleton::kOldestBlockVersion;
         version <= core::Skeleton::kCurrentBlockVersion; ++version) {
        const std::string bytes = versionedSkeletonBytes(rig.skeleton, version);
        std::istringstream input(bytes);
        util::LEStreamReader reader(input);
        core::Deserializer::IDSolverType solver;
        core::Deserializer in(
            reader, solver, bytes.size(), QVersionNumber(0, 27), device, reporter, 0
        );
        core::Skeleton loaded;
        const bool read = loaded.deserialize(in);
        const bool solved = solver.solve();
        check(read && solved && in.checkStream() && in.remainingBytes() == 0,
              "each historical skeleton block layout reads to its exact end");
        const core::Bone2* root = loaded.findBone(rig.root->boneId());
        check(root != nullptr, "the historical layout keeps the stable bone id");
        check(loaded.variantCount() == 1, "every pre-variant layout loads as one base variant");
        if (!root) {
            continue;
        }
        check(root->translate() == QVector2D(3.0f, 4.0f)
              && root->scale() == QVector2D(1.25f, 0.75f),
              "version 3 and later preserve translation and scale");
        check((root->ikTargetBoneId() == target->boneId()) == (version >= 4),
              "IK is present exactly from version 4");
        check((root->ikPoleTargetBoneId() == target->boneId()) == (version >= 11),
              "the IK pole is present exactly from version 11");
        check((root->name() == QStringLiteral("Root")) == (version >= 5),
              "the bone name is present exactly from version 5");
        check(root->hasRotateLimit() == (version >= 6),
              "the rotation limit is present exactly from version 6");
        check((root->copyRotationTargetBoneId() == target->boneId()) == (version >= 7),
              "copy rotation is present exactly from version 7");
        if (version >= 7) {
            check(near(root->copyRotationWeight(), 0.35f)
                  && near(root->copyRotationOffset(), 0.2f),
                  "the copy-rotation values survive their introducing version");
        }
    }

    for (int version : { 1, 2, core::Skeleton::kCurrentBlockVersion + 1 }) {
        const std::string bytes = versionedSkeletonBytes(rig.skeleton, version);
        std::istringstream input(bytes);
        util::LEStreamReader reader(input);
        core::Deserializer::IDSolverType solver;
        core::Deserializer in(
            reader, solver, bytes.size(), QVersionNumber(0, 27), device, reporter, 0
        );
        core::Skeleton loaded;
        check(!loaded.deserialize(in), "an unsupported skeleton block version is refused");
    }

    std::printf("[15] skeleton block versions 3-13 read their own layouts ok\n");
}

std::unique_ptr<core::Skeleton> loadSkeletonBytes(const std::string& aBytes, bool* aOk) {
    static gl::DeviceInfo device = makeDeviceInfo();
    NullReporter reporter;
    std::istringstream input(aBytes);
    util::LEStreamReader reader(input);
    core::Deserializer::IDSolverType solver;
    core::Deserializer in(
        reader, solver, aBytes.size(), QVersionNumber(0, 27), device, reporter, 0
    );
    auto loaded = std::make_unique<core::Skeleton>();
    const bool read = loaded->deserialize(in);
    const bool solved = solver.solve();
    *aOk = read && solved && in.checkStream() && in.remainingBytes() == 0;
    return loaded;
}

void sectionRigVariants() {
    Rig rig;
    const int rootId = rig.root->boneId();
    rig.root->setName(QStringLiteral("Hip"));
    rig.skeleton.ensureTrack(rootId, core::Skeleton::Channel_Rotate).insertKey(0, 0.0f);
    rig.skeleton.ensureTrack(rootId, core::Skeleton::Channel_Rotate).insertKey(10, 0.5f);

    core::BoneKey::Data wide = rig.skeleton.rest();
    wide.topBones().at(0)->setWorldPos(QVector2D(300.0f, 100.0f), nullptr);
    wide.topBones().at(0)->updateWorldTransform();
    check(rig.skeleton.insertVariant(1, QStringLiteral("Wide"), wide),
          "a named rest variant can be inserted");
    check(!rig.skeleton.insertVariant(2, QStringLiteral("Wide"), wide),
          "variant names are unique");
    check(rig.skeleton.variantNames() == QStringList({QStringLiteral("Base"), QStringLiteral("Wide")}),
          "the library keeps base first and preserves insertion order");
    check(!rig.skeleton.removeVariant(0), "the base variant cannot be removed");
    const int wideId = rig.skeleton.variantId(1);

    rig.skeleton.variantTrack().insertKey(0, float(rig.skeleton.variantId(0)));
    rig.skeleton.variantTrack().insertKey(10, float(rig.skeleton.variantId(1)));
    check(rig.skeleton.variantIndexAt(info(5)) == 0, "the variant switch is step-held");
    check(rig.skeleton.variantIndexAt(info(10)) == 1, "the second key selects the second variant");
    check(rig.skeleton.isVariantSlot(core::Skeleton::kVariantSlot), "slot zero is the variant switch");
    check(rig.skeleton.slotLabel(core::Skeleton::kVariantSlot) == QStringLiteral("Rig Variant"),
          "the variant switch has its own graph label");
    check(rig.skeleton.authoredSlots().contains(core::Skeleton::kVariantSlot),
          "the summary lane includes variant keys");

    core::PoseKey::Data basePose;
    rig.skeleton.samplePose(info(10), basePose);
    check(near(basePose.topBones().at(0)->worldPos().x(), 300.0f),
          "runtime sampling uses the selected variant's rest geometry");
    check(near(basePose.topBones().at(0)->rotate(), 0.5f),
          "the same bone-id channel animates the selected variant");
    check(rig.skeleton.runtimeVariant() == 1, "sampling publishes the runtime variant");

    core::PoseKey::Data reusedPose;
    rig.skeleton.samplePose(info(0), reusedPose);
    check(near(reusedPose.topBones().at(0)->worldPos().x(), 100.0f),
          "a reused pose cache first samples base");
    rig.skeleton.samplePose(info(10), reusedPose);
    check(near(reusedPose.topBones().at(0)->worldPos().x(), 300.0f)
          && reusedPose.topBones().at(0)->origin()
                 == rig.skeleton.variantKey(1).data().topBones().at(0),
          "switching variants rebuilds same-id pose shadows from the new rest origin");

    check(rig.skeleton.setAuthoringVariant(1), "the Bone tool can open another variant");
    check(near(rig.skeleton.rest().topBones().at(0)->worldPos().x(), 300.0f),
          "authoring addresses that variant's rest tree");
    check(rig.skeleton.renameVariant(1, QStringLiteral("Wide stance")), "a variant can be renamed");
    check(!rig.skeleton.renameVariant(0, QStringLiteral("Wide stance")), "rename refuses a duplicate");
    check(rig.skeleton.setAuthoringVariant(0), "authoring can return to base");

    std::stringstream stream;
    util::StreamWriter writer(stream);
    core::Serializer serializer(writer);
    check(rig.skeleton.serialize(serializer), "a variant rig serializes");
    bool ok = false;
    auto loaded = loadSkeletonBytes(stream.str(), &ok);
    check(ok, "the variant block reads back to its exact end");
    check(loaded->variantCount() == 2, "both variants survive the round trip");
    check(loaded->variantName(1) == QStringLiteral("Wide stance"), "and the authored name");
    check(loaded->variantIndexAt(info(10)) == 1, "and the keyable switch");
    core::PoseKey::Data loadedPose;
    loaded->samplePose(info(10), loadedPose);
    check(near(loadedPose.topBones().at(0)->worldPos().x(), 300.0f)
          && near(loadedPose.topBones().at(0)->rotate(), 0.5f),
          "the loaded rig samples geometry and shared channels together");

    core::Skeleton copied;
    copied.copyFrom(rig.skeleton);
    check(copied.variantCount() == 2 && copied.variantName(1) == QStringLiteral("Wide stance"),
          "a node duplicate copies every variant");
    check(copied.variantTrack().keyAt(10)
          && copied.variantTrack().keyAt(10)->value() == float(wideId),
          "and the variant switch keys");
    core::PoseKey::Data copyPose;
    copied.samplePose(info(10), copyPose);
    check(near(copyPose.topBones().at(0)->worldPos().x(), 300.0f),
          "the copied rig evaluates independently");

    core::BoneKey::Data thirdData = rig.skeleton.variantKey(1).data();
    check(rig.skeleton.insertVariant(2, QStringLiteral("Third"), thirdData),
          "a variant can be inserted in the middle of the library");
    const int thirdId = rig.skeleton.variantId(2);
    rig.skeleton.variantTrack().setKeyValue(10, float(thirdId));
    core::BoneKey::Data detachedMiddle;
    check(rig.skeleton.removeVariant(1, &detachedMiddle), "a middle variant can be removed");
    check(rig.skeleton.variantIdAt(info(10)) == thirdId
          && rig.skeleton.variantIndexAt(info(10)) == 1,
          "removing a middle entry does not retarget its stable switch id");
    check(rig.skeleton.insertVariant(1, QStringLiteral("Wide stance"), detachedMiddle, wideId),
          "undo can restore the detached variant with the same id");
    check(rig.skeleton.variantIndexAt(info(10)) == 2
          && rig.skeleton.variantId(2) == thirdId,
          "restoring the middle entry keeps the switch on the third variant");
    rig.skeleton.variantTrack().setKeyValue(10, float(wideId));
    rig.skeleton.removeVariant(2);

    core::BoneKey::Data removed;
    check(rig.skeleton.removeVariant(1, &removed), "a non-base variant can be removed");
    check(near(removed.topBones().at(0)->worldPos().x(), 300.0f),
          "remove carries the detached value for undo");
    check(rig.skeleton.variantTrack().keyAt(10)->value() == float(wideId)
          && rig.skeleton.variantIndexAt(info(10)) == 0,
          "removing the selected variant preserves the key and evaluates the remaining base");

    std::printf("[16] rig variants: library, step switch, sampling, copy and round trip ok\n");
}

void sectionScaleCommandAndRoundtrip() {
    Rig rig;
    const int rootId = rig.root->boneId();
    rig.skeleton.findBone(rootId)->setName(QStringLiteral("Hip"));
    rig.skeleton.findBone(rootId)->setRotateLimit(true, -0.75f, 0.5f);
    rig.skeleton.findBone(rootId)->setCopyRotation(
        rig.skeleton.findBone(rig.child->boneId())->boneId(), 0.5f, 0.25f
    );
    rig.child->setIkPoleTarget(rootId);

    core::PoseKey::Data scratch;
    rig.skeleton.samplePose(info(4), scratch);
    auto x = ctrl::pose::SkeletonPoseCommand::capture(
        rig.skeleton, *scratch.topBones().at(0), 4, core::Skeleton::Channel_ScaleX, 1.5f
    );
    auto y = ctrl::pose::SkeletonPoseCommand::capture(
        rig.skeleton, *scratch.topBones().at(0), 4, core::Skeleton::Channel_ScaleY, 0.5f
    );
    ctrl::pose::SkeletonPoseCommand command(
        rig.skeleton, 4, QVector<ctrl::pose::SkeletonPoseCommand::Edit>{ x, y }
    );
    command.redo();
    check(rig.skeleton.ensureTrack(rootId, core::Skeleton::Channel_ScaleX).hasKey(4),
          "a scale gesture keys Scale X");
    check(rig.skeleton.ensureTrack(rootId, core::Skeleton::Channel_ScaleY).hasKey(4),
          "a scale gesture keys Scale Y in the same command");
    command.undo();
    check(!rig.skeleton.ensureTrack(rootId, core::Skeleton::Channel_ScaleX).hasKey(4)
          && !rig.skeleton.ensureTrack(rootId, core::Skeleton::Channel_ScaleY).hasKey(4),
          "one undo removes both scale channels");
    command.redo();
    check(near(rig.skeleton.ensureTrack(rootId, core::Skeleton::Channel_ScaleX).keyAt(4)->value(), 1.5f)
          && near(rig.skeleton.ensureTrack(rootId, core::Skeleton::Channel_ScaleY).keyAt(4)->value(), 0.5f),
          "redo restores both scale values");

    // The authored block round-trips the scale channel and the bone field.
    std::stringstream stream;
    util::StreamWriter writer(stream);
    core::Serializer serializer(writer);
    check(rig.skeleton.addPosePreset(
              rig.skeleton.capturePosePreset(QStringLiteral("Rest"), info(4))
          ),
          "a preset enters the library before the save");
    check(rig.skeleton.serialize(serializer), "the skeleton serializes");
    const std::string bytes = stream.str();

    static gl::DeviceInfo device = makeDeviceInfo();
    NullReporter reporter;
    std::istringstream input(bytes);
    util::LEStreamReader reader(input);
    core::Deserializer::IDSolverType solver;
    core::Deserializer deserializer(
        reader, solver, bytes.size(), QVersionNumber(0, 27), device, reporter, 0
    );
    core::Skeleton loaded;
    const bool read = loaded.deserialize(deserializer);
    const bool solved = solver.solve();
    check(read && solved && deserializer.checkStream(), "the skeleton reads back");

    core::PoseKey::Data pose;
    loaded.samplePose(info(4), pose);
    check(pose.topBones().size() == 1, "the loaded rig has its rest tree");
    if (!pose.topBones().isEmpty()) {
        check(near(pose.topBones().at(0)->scale().x(), 1.5f)
              && near(pose.topBones().at(0)->scale().y(), 0.5f),
              "the scale channel survives the round trip");
        check(loaded.findBone(rootId) != nullptr, "the loaded rig keeps its bone ids");
        const int presetIndex = loaded.posePresetIndex(QStringLiteral("Rest"));
        check(presetIndex >= 0, "the pose preset survives the round trip");
        check(presetIndex >= 0 && loaded.posePresets().at(presetIndex).bones.size() == 2,
              "and keeps every captured bone");
        check(presetIndex >= 0
              && near(loaded.posePresets().at(presetIndex).bones.value(rootId).scale.x(), 1.5f),
              "and its values");
        check(loaded.findBone(rootId) && loaded.findBone(rootId)->name() == QStringLiteral("Hip"),
              "the authored bone name survives the round trip");
        check(loaded.boneLabel(rootId) == QStringLiteral("Hip"),
              "the loaded rig's label is the authored name");
        check(loaded.findBone(rootId) && loaded.findBone(rootId)->copyRotationWeight() == 0.5f
              && near(loaded.findBone(rootId)->copyRotationOffset(), 0.25f),
              "the copy-rotation link survives the round trip");
        check(loaded.findBone(rootId) && loaded.findBone(rootId)->hasRotateLimit()
              && near(loaded.findBone(rootId)->rotateLimitMin(), -0.75f)
              && near(loaded.findBone(rootId)->rotateLimitMax(), 0.5f),
              "the rotation limit survives the round trip");
        check(loaded.findBone(rig.child->boneId())
              && loaded.findBone(rig.child->boneId())->ikPoleTargetBoneId() == rootId,
              "the IK pole target survives the round trip");
    }

    std::printf("[9] scale command (one undo for two channels) and block round trip ok\n");
}

// ---------------------------------------------------------------------------
// 10. IK: the tail reaches the target, the FK channels stay untouched, and an
//     invalid target is refused by the same predicate the authoring mode uses.
// ---------------------------------------------------------------------------
void sectionIk() {
    // root -> a -> b -> c, each segment 10 long, all along +X.
    Rig rig;
    rig.root->setWorldPos(QVector2D(0.0f, 0.0f), nullptr);
    rig.root->updateWorldTransform();
    auto* a = new core::Bone2();
    a->setWorldPos(QVector2D(10.0f, 0.0f), rig.root);
    rig.root->children().pushBack(a);
    rig.root->updateWorldTransform();
    auto* b = new core::Bone2();
    b->setWorldPos(QVector2D(20.0f, 0.0f), a);
    a->children().pushBack(b);
    rig.root->updateWorldTransform();
    auto* c = new core::Bone2();
    c->setWorldPos(QVector2D(30.0f, 0.0f), b);
    b->children().pushBack(c);
    rig.root->updateWorldTransform();

    // A control bone in its own branch; the tail of c is solved onto it.
    auto* target = new core::Bone2();
    target->setWorldPos(QVector2D(20.0f, 20.0f), nullptr);
    rig.skeleton.topBones().push_back(target);
    target->updateWorldTransform();

    check(rig.skeleton.ikChain(*c).size() == 0, "a bone without a constraint has no chain");
    check(rig.skeleton.boneLabel(c->boneId()) == QStringLiteral("Bone 5"),
          "an unnamed bone's label is its pre-order number");
    c->setName(QStringLiteral("Foot"));
    check(rig.skeleton.boneLabel(c->boneId()) == QStringLiteral("Foot"),
          "an authored name replaces the number");
    c->setIkConstraint(target->boneId(), 3);
    check(c->hasIkConstraint(), "three bones and a target form a chain");
    check(rig.skeleton.ikChain(*c).size() == 3, "the chain walks up the requested length");
    check(rig.skeleton.ikTargetIsValid(*c, *target), "a sibling base is a valid target");
    check(!rig.skeleton.ikTargetIsValid(*c, *c), "the effector is not its own target");
    check(!rig.skeleton.ikTargetIsValid(*c, *a), "a chain member is not a target");
    auto* d = new core::Bone2();
    d->setWorldPos(QVector2D(40.0f, 0.0f), c);
    c->children().pushBack(d);
    rig.root->updateWorldTransform();
    check(!rig.skeleton.ikTargetIsValid(*c, *d), "a descendant is not a target");
    check(rig.skeleton.isIkDriven(c->boneId()), "the effector is IK-driven");
    check(rig.skeleton.isIkDriven(a->boneId()), "a chain ancestor is IK-driven");
    check(!rig.skeleton.isIkDriven(rig.root->boneId()), "the bone above the chain is not");

    // A rotation key on the effector is the FK animation; the solve may change
    // the POSE, never the channel.
    core::ChannelTrack& cRot = rig.skeleton.ensureTrack(c->boneId(), core::Skeleton::Channel_Rotate);
    cRot.insertKey(0, 0.1f);

    core::PoseKey::Data pose;
    rig.skeleton.samplePose(info(0), pose);
    const auto* poseTarget = pose.topBones().at(1);
    const core::Bone2* poseC = nullptr;
    for (core::Bone2::ConstIterator itr(pose.topBones().at(0)); itr.hasNext();) {
        const core::Bone2* bone = itr.next();
        if (bone->boneId() == c->boneId()) {
            poseC = bone;
        }
    }
    check(poseC != nullptr, "the sampled pose carries the effector");
    if (poseC) {
        check(near(poseC->worldPos().x(), poseTarget->worldPos().x(), 1.0e-2f)
              && near(poseC->worldPos().y(), poseTarget->worldPos().y(), 1.0e-2f),
              "the effector's tail reaches the target");
        check(near(cRot.keyAt(0)->value(), 0.1f), "the FK rotation channel is untouched by the solve");

        core::PoseKey::Data again;
        rig.skeleton.samplePose(info(0), again);
        const core::Bone2* poseCAgain = nullptr;
        for (core::Bone2::ConstIterator itr(again.topBones().at(0)); itr.hasNext();) {
            const core::Bone2* bone = itr.next();
            if (bone->boneId() == c->boneId()) {
                poseCAgain = bone;
            }
        }
        check(poseCAgain && near(poseCAgain->rotate(), poseC->rotate(), 1.0e-6f),
              "the solve is deterministic");
    }

    // Turning the constraint off returns the FK pose exactly.
    c->setIkConstraint(0, 0);
    check(!rig.skeleton.isIkDriven(c->boneId()), "clearing the constraint releases the chain");
    core::PoseKey::Data fk;
    rig.skeleton.samplePose(info(0), fk);
    const core::Bone2* fkC = nullptr;
    for (core::Bone2::ConstIterator topItr(fk.topBones().at(0)); topItr.hasNext();) {
        const core::Bone2* bone = topItr.next();
        if (bone->boneId() == c->boneId()) {
            fkC = bone;
        }
    }
    check(fkC && near(fkC->worldPos().x(), 20.0f + 10.0f * std::cos(0.1f), 1.0e-2f)
          && near(fkC->worldPos().y(), 10.0f * std::sin(0.1f), 1.0e-2f),
          "the FK pose is the unmodified chain");

    // A one-segment chain is the AIM case: c's head stays on b's tail and its
    // own tail turns toward the target (unreachable at 20 units, so it points
    // straight up and sits one segment length away).
    c->setIkConstraint(target->boneId(), 1);
    check(c->hasIkConstraint(), "a one-segment chain is an active aim constraint");
    core::PoseKey::Data aim;
    rig.skeleton.samplePose(info(0), aim);
    const core::Bone2* aimC = nullptr;
    for (core::Bone2::ConstIterator itr(aim.topBones().at(0)); itr.hasNext();) {
        const core::Bone2* bone = itr.next();
        if (bone->boneId() == c->boneId()) {
            aimC = bone;
        }
    }
    check(aimC && near(aimC->worldPos().x(), 20.0f, 1.0e-2f)
          && near(aimC->worldPos().y(), 10.0f, 1.0e-2f),
          "the aim constraint points the one segment at the target");

    // An animatable effector weight blends the solved WORLD rotation from FK
    // to IK. Zero is exact FK; one keeps the historical solve bit-for-bit.
    core::ChannelTrack& weight = rig.skeleton.ensureTrack(
        c->boneId(), core::Skeleton::Channel_IkWeight
    );
    weight.setBaseValue(0.0f);
    core::PoseKey::Data noIk;
    rig.skeleton.samplePose(info(0), noIk);
    const core::Bone2* noIkC = nullptr;
    for (core::Bone2::ConstIterator itr(noIk.topBones().at(0)); itr.hasNext();) {
        const core::Bone2* bone = itr.next();
        if (bone->boneId() == c->boneId()) noIkC = bone;
    }
    check(noIkC && fkC && near(noIkC->rotate(), fkC->rotate(), 1.0e-6f)
          && near(noIkC->worldPos().x(), fkC->worldPos().x(), 1.0e-6f)
          && near(noIkC->worldPos().y(), fkC->worldPos().y(), 1.0e-6f),
          "IK weight zero restores the exact FK pose");
    check(!rig.skeleton.isIkDriven(c->boneId(), info(0)),
          "a zero-weight constraint does not own the FK channel");
    weight.setBaseValue(0.5f);
    core::PoseKey::Data halfIk;
    rig.skeleton.samplePose(info(0), halfIk);
    const core::Bone2* halfIkC = nullptr;
    for (core::Bone2::ConstIterator itr(halfIk.topBones().at(0)); itr.hasNext();) {
        const core::Bone2* bone = itr.next();
        if (bone->boneId() == c->boneId()) halfIkC = bone;
    }
    check(halfIkC && fkC && aimC
          && near(halfIkC->rotate(), 0.5f * (fkC->rotate() + aimC->rotate()), 1.0e-3f),
          "IK weight one half blends halfway between FK and IK rotation");
    check(halfIkC && near(halfIkC->ikWeightRuntime(), 0.5f),
          "the sampled effector carries its evaluated IK weight");
    weight.setBaseValue(1.0f);
    core::PoseKey::Data fullIk;
    rig.skeleton.samplePose(info(0), fullIk);
    const core::Bone2* fullIkC = nullptr;
    for (core::Bone2::ConstIterator itr(fullIk.topBones().at(0)); itr.hasNext();) {
        const core::Bone2* bone = itr.next();
        if (bone->boneId() == c->boneId()) fullIkC = bone;
    }
    check(fullIkC && aimC && near(fullIkC->rotate(), aimC->rotate(), 1.0e-6f),
          "IK weight one preserves the full solved rotation");
    weight.clearKeys();
    weight.setBaseValue(1.0f);
    weight.insertKey(0, 0.0f);
    weight.insertKey(10, 1.0f);
    check(!rig.skeleton.isIkDriven(c->boneId(), info(0))
          && rig.skeleton.isIkDriven(c->boneId(), info(10)),
          "keyed IK weight switches FK/IK ownership over time");
    core::PoseKey::Data keyedHalf;
    rig.skeleton.samplePose(info(5), keyedHalf);
    const core::Bone2* keyedHalfC = nullptr;
    for (core::Bone2::ConstIterator itr(keyedHalf.topBones().at(0)); itr.hasNext();) {
        const core::Bone2* bone = itr.next();
        if (bone->boneId() == c->boneId()) keyedHalfC = bone;
    }
    check(keyedHalfC && near(keyedHalfC->ikWeightRuntime(), 0.5f),
          "the IK weight channel interpolates like every other bone channel");
    {
        std::stringstream stream;
        util::StreamWriter writer(stream);
        core::Serializer serializer(writer);
        check(rig.skeleton.serialize(serializer), "an IK-weight rig serializes");
        bool ok = false;
        auto loaded = loadSkeletonBytes(stream.str(), &ok);
        check(ok, "the IK-weight block reads back to its exact end");
        core::PoseKey::Data loadedPose;
        loaded->samplePose(info(5), loadedPose);
        const core::Bone2* loadedC = nullptr;
        for (core::Bone2::ConstIterator itr(loadedPose.topBones().at(0)); itr.hasNext();) {
            const core::Bone2* bone = itr.next();
            if (bone->boneId() == c->boneId()) loadedC = bone;
        }
        check(loadedC && near(loadedC->ikWeightRuntime(), 0.5f),
              "the keyed IK weight survives the block round trip");
    }
    weight.setBaseValue(1.0f);
    weight.clearKeys();

    auto* poleLow = new core::Bone2();
    poleLow->setWorldPos(QVector2D(20.0f, -20.0f), nullptr);
    rig.skeleton.topBones().push_back(poleLow);
    poleLow->updateWorldTransform();
    auto* poleHigh = new core::Bone2();
    poleHigh->setWorldPos(QVector2D(20.0f, 40.0f), nullptr);
    rig.skeleton.topBones().push_back(poleHigh);
    poleHigh->updateWorldTransform();
    c->setIkConstraint(target->boneId(), 3);
    check(rig.skeleton.ikPoleTargetIsValid(*c, *poleLow), "a sibling pole is valid");
    check(!rig.skeleton.ikPoleTargetIsValid(*c, *target), "the IK target cannot also be the pole");
    check(!rig.skeleton.ikPoleTargetIsValid(*c, *a), "a chain member cannot be the pole");
    check(!rig.skeleton.ikPoleTargetIsValid(*c, *d), "an effector descendant cannot be the pole");

    const auto bendSide = [&](const core::PoseKey::Data& aSolved) {
        const core::Bone2* posedB = nullptr;
        for (core::Bone2::ConstIterator itr(aSolved.topBones().at(0)); itr.hasNext();) {
            const core::Bone2* bone = itr.next();
            if (bone->boneId() == b->boneId()) {
                posedB = bone;
            }
        }
        if (!posedB) {
            return 0.0f;
        }
        const QVector2D axis = target->worldPos() - rig.root->worldPos();
        const QVector2D offset = posedB->worldPos() - rig.root->worldPos();
        return axis.x() * offset.y() - axis.y() * offset.x();
    };

    c->setIkPoleTarget(poleLow->boneId());
    core::PoseKey::Data lowBend;
    rig.skeleton.samplePose(info(0), lowBend);
    check(bendSide(lowBend) < -1.0e-3f, "the low pole chooses the negative bend branch");
    c->setIkPoleTarget(poleHigh->boneId());
    core::PoseKey::Data highBend;
    rig.skeleton.samplePose(info(0), highBend);
    check(bendSide(highBend) > 1.0e-3f, "the opposite pole flips to the positive bend branch");
    const core::Bone2* highC = nullptr;
    for (core::Bone2::ConstIterator itr(highBend.topBones().at(0)); itr.hasNext();) {
        const core::Bone2* bone = itr.next();
        if (bone->boneId() == c->boneId()) {
            highC = bone;
        }
    }
    check(highC && near(highC->worldPos().x(), target->worldPos().x(), 1.0e-2f)
          && near(highC->worldPos().y(), target->worldPos().y(), 1.0e-2f),
          "pole branch selection preserves the IK target reach");
    c->setIkPoleTarget(0);

    std::printf("[10] IK: reach, FK preservation, determinism, poles and target validity ok\n");
}

// ---------------------------------------------------------------------------
// 11. A rotation limit is a hard pose clamp, including after the IK solve.
// ---------------------------------------------------------------------------
void sectionRotateLimits() {
    Rig rig;
    const int childId = rig.child->boneId();
    rig.skeleton.ensureTrack(childId, core::Skeleton::Channel_Rotate).insertKey(0, 1.0f);
    rig.child->setRotateLimit(true, -0.5f, 0.5f);

    core::PoseKey::Data pose;
    rig.skeleton.samplePose(info(0), pose);
    const core::Bone2* posedChild = *pose.topBones().at(0)->children().at(0);
    check(near(posedChild->rotate(), 0.5f), "a limit clamps an over-range FK rotation");
    check(near(posedChild->worldAngle(), 0.5f), "and the clamped pose updates its world angle");

    // A limit narrower than what the solve wants: the pose stops at the limit and
    // the effector cannot reach - the honest result of a hard constraint.
    rig.child->setRotateLimit(true, 0.25f, 0.25f);
    auto* ikTarget = new core::Bone2();
    ikTarget->setWorldPos(QVector2D(10.0f, 60.0f), nullptr);
    rig.skeleton.topBones().push_back(ikTarget);
    ikTarget->updateWorldTransform();
    rig.child->setIkConstraint(ikTarget->boneId(), 1);
    rig.skeleton.samplePose(info(0), pose);
    posedChild = *pose.topBones().at(0)->children().at(0);
    check(near(posedChild->rotate(), 0.25f), "the limit also clamps the solved rotation");
    check(!near(posedChild->worldPos().x(), ikTarget->worldPos().x(), 0.5f),
          "and the effector honestly misses the target");

    // A disabled limit leaves the clamp off.
    rig.child->setIkConstraint(0, 0);
    rig.child->setRotateLimit(false, -0.5f, 0.5f);
    rig.skeleton.samplePose(info(0), pose);
    posedChild = *pose.topBones().at(0)->children().at(0);
    check(near(posedChild->rotate(), 1.0f), "a disabled limit does not clamp");

    std::printf("[11] rotation limits: FK clamp, post-IK clamp and disable ok\n");
}

// ---------------------------------------------------------------------------
// 12. Copy rotation: a bone's WORLD rotation follows a target, with weight,
//     offset and no cycles.
// ---------------------------------------------------------------------------
void sectionCopyRotation() {
    Rig rig;
    auto* target = new core::Bone2();
    target->setWorldPos(QVector2D(50.0f, 50.0f), nullptr);
    rig.skeleton.topBones().push_back(target);
    target->updateWorldTransform();
    rig.skeleton.ensureTrack(target->boneId(), core::Skeleton::Channel_Rotate)
        .insertKey(0, 0.6f);

    check(rig.skeleton.copyRotationTargetIsValid(*rig.child, *target),
          "a sibling base is a valid follow target");
    check(!rig.skeleton.copyRotationTargetIsValid(*rig.child, *rig.child),
          "a bone cannot follow itself");
    auto* tip = new core::Bone2();
    tip->setWorldPos(QVector2D(30.0f, 10.0f), rig.child);
    rig.child->children().pushBack(tip);
    rig.root->updateWorldTransform();
    check(!rig.skeleton.copyRotationTargetIsValid(*rig.child, *tip),
          "a descendant moves with the bone and is not a target");
    rig.child->children().popBack();
    delete tip;
    rig.root->updateWorldTransform();

    rig.child->setCopyRotation(target->boneId(), 1.0f, 0.0f);
    core::PoseKey::Data pose;
    rig.skeleton.samplePose(info(0), pose);
    const core::Bone2* posedChild = *pose.topBones().at(0)->children().at(0);
    check(near(posedChild->worldAngle(), 0.6f, 1.0e-3f),
          "a full-weight follow copies the target's world angle");

    rig.child->setCopyRotation(target->boneId(), 0.5f, 0.0f);
    rig.skeleton.samplePose(info(0), pose);
    posedChild = *pose.topBones().at(0)->children().at(0);
    check(near(posedChild->worldAngle(), 0.3f, 1.0e-3f), "weight blends toward the target");

    rig.child->setCopyRotation(target->boneId(), 1.0f, 0.2f);
    rig.skeleton.samplePose(info(0), pose);
    posedChild = *pose.topBones().at(0)->children().at(0);
    check(near(posedChild->worldAngle(), 0.8f, 1.0e-3f), "the offset adds to the target angle");

    // The parent's pose does not change the copied WORLD angle.
    rig.skeleton.ensureTrack(rig.root->boneId(), core::Skeleton::Channel_Rotate)
        .insertKey(0, 0.4f);
    rig.skeleton.samplePose(info(0), pose);
    posedChild = *pose.topBones().at(0)->children().at(0);
    check(near(posedChild->worldAngle(), 0.8f, 1.0e-3f),
          "a followed world angle survives a posed parent");

    // A cycle: the target follows the child.
    rig.child->setCopyRotation(target->boneId(), 1.0f, 0.0f);
    check(!rig.skeleton.copyRotationTargetIsValid(*target, *rig.child),
          "a mutual follow is refused");
    target->setCopyRotation(target->boneId(), 1.0f, 0.0f);
    check(!rig.skeleton.copyRotationTargetIsValid(*rig.child, *target),
          "a target already inside a cycle is refused");
    target->setCopyRotation(0, 1.0f, 0.0f);

    // A limit clamps the followed rotation.
    rig.child->setRotateLimit(true, -0.1f, 0.1f);
    rig.skeleton.samplePose(info(0), pose);
    posedChild = *pose.topBones().at(0)->children().at(0);
    check(near(posedChild->rotate(), 0.1f), "the rotation limit clamps the followed value");
    rig.child->setRotateLimit(false, -3.0f, 3.0f);

    std::printf("[12] copy rotation: world follow, weight, offset and cycles ok\n");
}

// ---------------------------------------------------------------------------
// 13. Pose presets: capture the evaluated pose, edit the library, round-trip.
// ---------------------------------------------------------------------------
void sectionPosePresets() {
    Rig rig;
    const int rootId = rig.root->boneId();
    const int childId = rig.child->boneId();
    rig.skeleton.ensureTrack(childId, core::Skeleton::Channel_Rotate).insertKey(3, 0.4f);
    rig.skeleton.ensureTrack(rootId, core::Skeleton::Channel_ScaleY).insertKey(3, 1.5f);
    rig.skeleton.ensureTrack(rootId, core::Skeleton::Channel_TranslateX).insertKey(3, 7.0f);
    rig.skeleton.ensureTrack(childId, core::Skeleton::Channel_IkWeight).setBaseValue(0.35f);

    const core::Skeleton::PosePreset preset = rig.skeleton.capturePosePreset(
        QStringLiteral("Wave"), info(3)
    );
    check(preset.name == QStringLiteral("Wave"), "the preset keeps its name");
    check(preset.bones.size() == 2, "the preset covers every bone of the rig");
    check(near(preset.bones.value(childId).rotate, 0.4f),
          "the captured child rotation is the evaluated value");
    check(near(preset.bones.value(rootId).scale.y(), 1.5f),
          "the captured scale is the evaluated value");
    check(near(preset.bones.value(rootId).translate.x(), 7.0f),
          "the captured translation is the evaluated value");
    check(near(preset.bones.value(childId).ikWeight, 0.35f),
          "the captured pose includes the evaluated IK weight");

    check(rig.skeleton.addPosePreset(preset), "a named preset enters the library");
    check(rig.skeleton.posePresetIndex(QStringLiteral("Wave")) == 0, "and is found by name");
    check(!rig.skeleton.addPosePreset(preset), "a duplicate name is refused");
    check(rig.skeleton.removePosePreset(0) && rig.skeleton.posePresets().isEmpty(),
          "a preset can be removed");
    check(rig.skeleton.insertPosePreset(0, preset) && rig.skeleton.posePresets().size() == 1,
          "and re-inserted at its slot (the undo path)");
    check(!rig.skeleton.insertPosePreset(0, preset), "the insert refuses a duplicate too");

    // Update the VALUES of the existing preset: the name is kept, the old capture
    // is replaced, and another preset's name cannot be taken over.
    core::Skeleton::PosePreset updated = preset;
    updated.bones[childId].rotate = 0.75f;
    check(rig.skeleton.replacePosePreset(0, updated), "a preset's values can be replaced");
    check(near(rig.skeleton.posePresets().at(0).bones.value(childId).rotate, 0.75f),
          "the replacement is the stored value");
    check(rig.skeleton.posePresets().at(0).name == QStringLiteral("Wave"),
          "and the name stays");
    core::Skeleton::PosePreset other = preset;
    other.name = QStringLiteral("Other");
    check(rig.skeleton.addPosePreset(other), "a second preset can be added");
    check(!rig.skeleton.replacePosePreset(0, other),
          "a replacement cannot take another preset's name");
    rig.skeleton.removePosePreset(1);
    {
        std::stringstream stream;
        util::StreamWriter writer(stream);
        core::Serializer serializer(writer);
        check(rig.skeleton.serialize(serializer), "a preset with IK weight serializes");
        bool ok = false;
        auto loaded = loadSkeletonBytes(stream.str(), &ok);
        check(ok && loaded->posePresetIndex(QStringLiteral("Wave")) == 0,
              "the weighted preset reads back");
        const int index = loaded->posePresetIndex(QStringLiteral("Wave"));
        check(index >= 0 && near(loaded->posePresets().at(index).bones.value(childId).ikWeight, 0.35f),
              "the preset IK weight survives the block round trip");
    }

    std::printf("[13] pose presets: capture, library rules and slot insert ok\n");
}

// ---------------------------------------------------------------------------
// 14. The timeline's slot addressing and key identity.
// ---------------------------------------------------------------------------
void sectionTimelineAddressing() {
    core::TimeLine line;
    core::Skeleton& skeleton = line.ensureSkeleton();

    auto* root = new core::Bone2();
    root->setWorldPos(QVector2D(0.0f, 0.0f), nullptr);
    skeleton.topBones().push_back(root);
    root->updateWorldTransform();

    core::ChannelTrack& track = skeleton.ensureTrack(
        root->boneId(), core::Skeleton::Channel_Rotate
    );
    track.insertKey(3, 0.5f);
    const int slot = skeleton.slotFor(root->boneId(), core::Skeleton::Channel_Rotate);
    check(slot >= 0, "an authored bone channel has a slot");

    check(line.hasTimeKey(core::TimeKeyType_Skeleton, 3), "the timeline sees the skeleton key");
    check(!line.hasTimeKey(core::TimeKeyType_Skeleton, 4), "no key at an unkeyed frame");
    check(line.channelTrack(core::TimeKeyType_Skeleton, slot) == &track,
          "the timeline resolves the slot to its track");
    check(line.channelMap(core::TimeKeyType_Skeleton, slot).contains(3),
          "the channel map is the timeline-addressable key map");

    const auto* key = line.channelKey(core::TimeKeyType_Skeleton, slot, 3);
    check(key != nullptr, "a skeleton key is a ChannelKey");
    if (key) {
        check(key->type() == core::TimeKeyType_Skeleton, "the key names the skeleton type");
        check(key->component() == slot, "the key carries its slot component");
        check(near(key->value(), 0.5f), "the key carries its value");
    }
    check(line.channelLanes(core::TimeKeyType_Skeleton).size() == 1,
          "one authored channel lane");
    check(line.validChannelCount() == 1, "the timeline row height counts the skeleton lane");

    std::printf("[14] timeline slot addressing ok\n");
}

// ---------------------------------------------------------------------------
// 17. Read-only rig validation catches broken authored state.
// ---------------------------------------------------------------------------
void sectionValidation() {
    const auto severityCount = [](const QVector<core::Skeleton::ValidationIssue>& aIssues,
                                  core::Skeleton::IssueSeverity aSeverity) {
        int count = 0;
        for (const auto& issue : aIssues) {
            if (issue.severity == aSeverity) ++count;
        }
        return count;
    };
    const auto hasBoneIssue = [](const QVector<core::Skeleton::ValidationIssue>& aIssues,
                                 int aBoneId, core::Skeleton::IssueSeverity aSeverity) {
        for (const auto& issue : aIssues) {
            if (issue.boneId == aBoneId && issue.severity == aSeverity) return true;
        }
        return false;
    };

    {
        Rig rig;
        rig.child->setIkConstraint(rig.root->boneId(), 1);
        rig.child->setCopyRotation(rig.root->boneId(), 0.5f, 0.1f);
        rig.root->setRotateLimit(true, -0.5f, 0.5f);
        check(rig.skeleton.validationIssues().isEmpty(), "a valid rig has no validation issues");
    }
    {
        Rig rig;
        rig.root->setIkConstraint(rig.root->boneId(), 2);
        check(hasBoneIssue(rig.skeleton.validationIssues(), rig.root->boneId(),
                           core::Skeleton::IssueSeverity::Error),
              "self IK is an error");
    }
    {
        Rig rig;
        rig.root->setIkConstraint(rig.child->boneId(), 1);
        check(hasBoneIssue(rig.skeleton.validationIssues(), rig.root->boneId(),
                           core::Skeleton::IssueSeverity::Error),
              "a descendant IK target is an error");
    }
    {
        Rig rig;
        rig.child->setIkConstraint(rig.root->boneId(), 1);
        rig.child->setIkPoleTarget(rig.root->boneId());
        check(hasBoneIssue(rig.skeleton.validationIssues(), rig.child->boneId(),
                           core::Skeleton::IssueSeverity::Error),
              "an IK pole cannot coincide with its target");
    }
    {
        Rig rig;
        rig.root->setCopyRotation(rig.child->boneId(), 1.0f, 0.0f);
        check(hasBoneIssue(rig.skeleton.validationIssues(), rig.root->boneId(),
                           core::Skeleton::IssueSeverity::Error),
              "a descendant follow target is an error");
    }
    {
        Rig rig;
        auto* target = new core::Bone2();
        target->setWorldPos(QVector2D(300.0f, 100.0f), nullptr);
        rig.skeleton.topBones().push_back(target);
        target->updateWorldTransform();
        rig.root->setIkConstraint(target->boneId(), 3);
        check(hasBoneIssue(rig.skeleton.validationIssues(), rig.root->boneId(),
                           core::Skeleton::IssueSeverity::Warning),
              "a chain shorter than requested is a warning");
    }
    {
        Rig rig;
        rig.skeleton.ensureTrack(999999, core::Skeleton::Channel_Rotate).insertKey(0, 0.5f);
        check(hasBoneIssue(rig.skeleton.validationIssues(), 999999,
                           core::Skeleton::IssueSeverity::Warning),
              "dormant channels for an absent bone are reported");
    }
    {
        Rig rig;
        rig.skeleton.variantTrack().setBaseValue(999999.0f);
        check(severityCount(rig.skeleton.validationIssues(),
                            core::Skeleton::IssueSeverity::Error) == 1,
              "a base selector naming a missing variant is an error");
    }
    {
        Rig rig;
        rig.skeleton.variantTrack().insertKey(2, 999999.0f);
        check(severityCount(rig.skeleton.validationIssues(),
                            core::Skeleton::IssueSeverity::Error) == 1,
              "a selector naming a missing variant is an error");
    }
    {
        Rig rig;
        rig.root->setName(QStringLiteral("Joint"));
        rig.child->setName(QStringLiteral("Joint"));
        check(severityCount(rig.skeleton.validationIssues(),
                            core::Skeleton::IssueSeverity::Warning) == 1,
              "duplicate bone names are a warning");
    }
    {
        Rig rig;
        core::Skeleton::PosePreset preset;
        preset.name = QStringLiteral("Old pose");
        preset.bones.insert(999999, core::Skeleton::PoseValue());
        rig.skeleton.addPosePreset(preset);
        check(hasBoneIssue(rig.skeleton.validationIssues(), 999999,
                           core::Skeleton::IssueSeverity::Warning),
              "a preset naming an absent bone is reported");
    }
    {
        Rig rig;
        core::ChannelKey& key = rig.skeleton.ensureTrack(
            rig.root->boneId(), core::Skeleton::Channel_Rotate
        ).insertKey(4, 0.5f);
        key.setValue(std::numeric_limits<float>::quiet_NaN());
        check(hasBoneIssue(rig.skeleton.validationIssues(), rig.root->boneId(),
                           core::Skeleton::IssueSeverity::Error),
              "a non-finite channel value is an error");
    }

    std::printf("[17] rig validation catches broken identities, constraints and data ok\n");
}

} // namespace

// The core library reads these two globals; they live outside the anonymous
// namespace so their external linkage satisfies XCAssert.h.
XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

// Project.cpp references the GUI audio-sidecar reader; this test never carries
// one, so the stub refuses it instead of pulling the widget into the link.

class TestSkeletonAnimation : public QObject {
    Q_OBJECT

private slots:
    void channels() { sectionChannels(); }
    void restOffset() { sectionRestOffset(); }
    void legacyConversion() { sectionLegacy(); }
    void poseCommand() { sectionCommand(); }
    void copy() { sectionCopy(); }
    void graphChannel() { sectionGraphChannel(); }
    void nestedOwner() { sectionNestedOwner(); }
    void scale() { sectionScale(); }
    void blockVersionCompatibility() { sectionBlockVersionCompatibility(); }
    void rigVariants() { sectionRigVariants(); }
    void scaleCommandAndRoundtrip() { sectionScaleCommandAndRoundtrip(); }
    void ik() { sectionIk(); }
    void rotateLimits() { sectionRotateLimits(); }
    void copyRotation() { sectionCopyRotation(); }
    void posePresets() { sectionPosePresets(); }
    void timelineAddressing() { sectionTimelineAddressing(); }
    void validation() { sectionValidation(); }
};

QTEST_GUILESS_MAIN(TestSkeletonAnimation)
#include "skeleton_animation.moc"
