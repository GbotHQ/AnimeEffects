// CROSS-RIG SOCKET: a node OUTSIDE the rig owner's subtree rigidly follows one
// of its bones. The binding matrix must be ownerWorld^-1 * nodeWorld (the owner
// is not an ancestor), and a rig with only bindings (no influence target) must
// still rebuild its binding caches. The gate computes the expected matrix from
// the palette and the two worlds and compares it to the blended outer matrix.
#include <QApplication>
#include <cmath>
#include <cstdio>

#include "XCAssert.h"
#include "core/Animator.h"
#include "core/Bone2.h"
#include "core/FolderNode.h"
#include "core/Project.h"
#include "core/Skeleton.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeLine.h"
#include "ctrl/Driver.h"
#include "ctrl/DriverResources.h"
#include "ctrl/GraphicStyle.h"
#include "ctrl/UILogger.h"
#include "gui/AudioPlaybackWidget.h"

// Project.cpp references this GUI entry point; this gate never loads a .aemus.
bool AudioPlaybackWidget::deserialize(const QJsonObject&, std::vector<audioConfig>*) { return false; }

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
void check(bool aOk, const char* aWhat) {
    std::printf("%s  %s\n", aOk ? "PASS" : "FAIL", aWhat);
    if (!aOk) {
        ++failures;
    }
}

class NullAnimator: public core::Animator {
public:
    core::Frame currentFrame() const override { return core::Frame(); }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }
};

class NullLogger: public ctrl::UILogger {
public:
    void pushLog(const QString&, ctrl::UILogType) override {}
};

class NullStyle: public ctrl::GraphicStyle {
public:
    QFont font() const override { return QFont(); }
    QRect boundingRect(const QString&) const override { return QRect(0, 0, 10, 10); }
    QIcon icon(const QString&) const override { return QIcon(); }
};

bool nearMatrix(const QMatrix4x4& aLhs, const QMatrix4x4& aRhs, float aTolerance = 1.0e-4f) {
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            if (std::abs(aLhs(i, j) - aRhs(i, j)) > aTolerance) {
                return false;
            }
        }
    }
    return true;
}

std::pair<core::Bone2*, core::Bone2*> makeRig(core::Skeleton& aSkeleton) {
    auto* root = new core::Bone2();
    root->setWorldPos(QVector2D(0.0f, 0.0f), nullptr);
    aSkeleton.topBones().push_back(root);
    root->updateWorldTransform();
    auto* bone = new core::Bone2();
    bone->setWorldPos(QVector2D(64.0f, 0.0f), root);
    root->children().pushBack(bone);
    root->updateWorldTransform();
    return {root, bone};
}

} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

int main(int argc, char** argv) {
    QApplication app(argc, argv);

    NullAnimator animator;
    core::Project project(QString(), animator, nullptr);
    auto* rootNode = new core::FolderNode(QStringLiteral("root"));
    project.objectTree().grabTopNode(rootNode);

    auto* owner = new core::FolderNode(QStringLiteral("rig"));
    rootNode->children().pushBack(owner);
    auto* prop = new core::FolderNode(QStringLiteral("prop"));
    rootNode->children().pushBack(prop);

    core::Skeleton& skeleton = owner->timeLine()->ensureSkeleton();
    skeleton.setBindFrame(0);
    const auto bones = makeRig(skeleton);
    const int boneId = bones.second->boneId();
    bones.first->setName(QStringLiteral("Root"));
    bones.second->setName(QStringLiteral("Arm"));

    // The prop sits away from the rig, and it is a SIBLING (outside the rig's
    // subtree). Move uses the channel base values, the unkeyed form.
    prop->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 0, 120.0f);
    prop->timeLine()->setChannelBaseValue(core::TimeKeyType_Move, 1, 50.0f);

    NullLogger logger;
    NullStyle style;
    ctrl::DriverResources resources;
    ctrl::Driver driver(project, resources, style, logger);

    driver.updateFrame();
    const QMatrix4x4 ownerWorld = owner->timeLine()->current().srt().worldCSRTMatrix();
    const QMatrix4x4 propWorld = prop->timeLine()->current().srt().worldCSRTMatrix();
    check(std::abs(propWorld(0, 3) - 120.0f) < 1e-3f,
          "the prop starts at its own placement");

    // ROTATE the bone, THEN bind the prop to it: the socket must follow the posed
    // bone, not the rest bone.
    skeleton.ensureTrack(boneId, core::Skeleton::Channel_Rotate).insertKey(0, 0.5f);
    skeleton.touch();
    bones.second->bindingNodes().push_back(prop);
    skeleton.resetCaches(project, *owner, project.currentTimeInfo());

    driver.updateFrame();
    const core::PosePalette& palette = owner->timeLine()->current().posePalette();
    check(palette.usedCount() == 2, "the rig's palette has both bones");
    const QMatrix4x4 ownerOuter = owner->timeLine()->current().bone().outerMatrix();
    const QMatrix4x4 binding = ownerWorld.inverted() * propWorld;
    const QMatrix4x4 expected = ownerOuter * palette.matrices()[1] * binding;
    const QMatrix4x4 actual = prop->timeLine()->current().bone().outerMatrix();
    check(nearMatrix(actual, expected),
          "the socketed sibling follows owner * bone * ownerWorld^-1 * propWorld");

    // The pose rotation actually moved it: with the bone rotated, the socketed
    // transform is not its unbound world.
    check(!nearMatrix(actual, propWorld), "the socket applies the bone's pose");

    // Unbind: the prop returns to its own placement.
    bones.second->bindingNodes().clear();
    skeleton.resetCaches(project, *owner, project.currentTimeInfo());
    driver.updateFrame();
    check(!prop->timeLine()->current().bone().isAffectedByBinding(),
          "unbinding takes the prop out of the bone's binding chain");
    check(nearMatrix(prop->timeLine()->current().srt().worldCSRTMatrix(), propWorld),
          "and the prop renders at its own world transform again");

    if (failures) {
        std::printf("bone_socket: %d failure(s)\n", failures);
        return 1;
    }
    std::printf("bone_socket: all checks passed\n");
    return 0;
}
