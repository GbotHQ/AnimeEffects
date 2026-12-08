// Pose onion skin samples neighboring evaluated poses through the real Skeleton,
// draws them as muted rig ghosts, and restores the current scratch afterward.
// harness: Qt Test (the gate constructs a QApplication and paints through
// QPainter; QTEST_MAIN does that), ONE case on purpose: every check continues
// the same rig/paint scene (ghosts on, off, variant, revision, zero counts) in
// order, so splitting it would invent an order contract.
#include <QTest>

#include <QApplication>
#include <QDir>
#include <QImage>
#include <QLinearGradient>
#include <QPainter>
#include <cmath>
#include <cstdio>

#include "XCAssert.h"
#include "core/Animator.h"
#include "core/Bone2.h"
#include "core/CameraInfo.h"
#include "core/FolderNode.h"
#include "core/Project.h"
#include "core/RenderInfo.h"
#include "core/Skeleton.h"
#include "ctrl/PoseEditor.h"
#include "ctrl/PoseParam.h"
#include "ctrl/UILogger.h"
#include "gui/AudioPlaybackWidget.h"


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

[[maybe_unused]] QByteArray aeCheckText(const char* aText) { return QByteArray(aText); }
[[maybe_unused]] QByteArray aeCheckText(const QString& aText) { return aText.toUtf8(); }

#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckText(what).constData(), __FILE__, __LINE__)

// The old main took an optional screenshot directory as argv[1]. Qt Test owns
// argv, and ctest appends its loggers (-o -,txt -o <xml>,junitxml), so the
// framework's options are filtered out in main and the remaining positional
// argument keeps its old meaning.
QStringList gTestArgs;
int differingPixels(const QImage& a, const QImage& b) {
    int count = 0;
    for (int y = 0; y < a.height() && y < b.height(); ++y) {
        for (int x = 0; x < a.width() && x < b.width(); ++x) {
            if (a.pixel(x, y) != b.pixel(x, y)) ++count;
        }
    }
    return count;
}
class NullAnimator: public core::Animator {
public:
    core::Frame currentFrame() const override { return mFrame; }
    void setFrame(int aFrame) { mFrame = core::Frame(aFrame); }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }
private:
    core::Frame mFrame;
};
class TestLogger: public ctrl::UILogger {
public:
    void pushLog(const QString&, ctrl::UILogType) override {}
};
} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

class TestPoseOnionSkin : public QObject {
    Q_OBJECT

private slots:
    void ghostsSampleTheRealEvaluator() {

    NullAnimator animator;
    animator.setFrame(5);
    core::Project project(QString(), animator, nullptr);
    auto* owner = new core::FolderNode(QStringLiteral("owner"));
    project.objectTree().grabTopNode(owner);

    core::Skeleton& skeleton = owner->timeLine()->ensureSkeleton();
    skeleton.setBindFrame(0);
    auto* root = new core::Bone2();
    root->setWorldPos(QVector2D(60.0f, 60.0f), nullptr);
    skeleton.topBones().push_back(root);
    auto* child = new core::Bone2();
    child->setWorldPos(QVector2D(100.0f, 60.0f), root);
    root->children().pushBack(child);
    auto* tip = new core::Bone2();
    tip->setWorldPos(QVector2D(140.0f, 60.0f), child);
    child->children().pushBack(tip);
    root->updateWorldTransform();

    core::ChannelTrack& rotation = skeleton.ensureTrack(
        child->boneId(), core::Skeleton::Channel_Rotate);
    rotation.insertKey(0, 0.0f);
    rotation.insertKey(10, 1.0f);

    TestLogger logger;
    ctrl::PoseEditor editor(project, logger);
    check(editor.setTarget(owner), "the Pose editor targets the onion-skin rig");
    ctrl::PoseParam param;
    param.mode = ctrl::PoseEditMode_Move;
    param.onionSkin = true;
    param.onionSkinBefore = 1;
    param.onionSkinAfter = 1;
    editor.updateParam(param);

    core::CameraInfo camera;
    camera.reset(QSize(220, 180), 1.0, QSize(0, 0), QPoint(0, 0));
    core::RenderInfo info;
    info.camera = camera;
    const QColor background(32, 32, 32);

    QImage withGhosts(220, 180, QImage::Format_ARGB32_Premultiplied);
    withGhosts.fill(background);
    {
        QPainter painter(&withGhosts);
        editor.renderQt(info, painter);
    }
    param.onionSkin = false;
    editor.updateParam(param);
    QImage currentOnly(220, 180, QImage::Format_ARGB32_Premultiplied);
    currentOnly.fill(background);
    {
        QPainter painter(&currentOnly);
        editor.renderQt(info, painter);
    }
    check(withGhosts != currentOnly, "onion skin visibly adds neighboring pose rigs");
    check(differingPixels(withGhosts, currentOnly) > 30,
          "the ghost difference is real geometry, not a single antialiased pixel");

    core::PoseKey::Data restored;
    skeleton.samplePose(project.currentTimeInfo(), restored);
    const core::Bone2* restoredChild = nullptr;
    for (core::Bone2* top : restored.topBones()) {
        for (core::Bone2::Iterator itr(top); itr.hasNext();) {
            core::Bone2* bone = itr.next();
            if (bone->boneId() == child->boneId()) restoredChild = bone;
        }
    }
    check(restoredChild && std::abs(restoredChild->rotate() - 0.5f) < 1.0e-4f,
          "ghost sampling restores the current evaluated pose");
    check(rotation.keyCount() == 2, "onion skin authors no keys");

    core::BoneKey::Data wide = skeleton.rest();
    wide.topBones().at(0)->setWorldPos(QVector2D(80.0f, 60.0f), nullptr);
    wide.topBones().at(0)->updateWorldTransform();
    check(skeleton.insertVariant(1, QStringLiteral("Wide"), wide),
          "a second rest variant is available for ghost sampling");
    skeleton.variantTrack().insertKey(6, float(skeleton.variantId(1)));
    param.onionSkin = true;
    param.onionSkinBefore = 0;
    param.onionSkinAfter = 1;
    editor.updateParam(param);
    QImage variantGhost(220, 180, QImage::Format_ARGB32_Premultiplied);
    variantGhost.fill(background);
    {
        QPainter painter(&variantGhost);
        editor.renderQt(info, painter);
    }
    check(skeleton.runtimeVariant() == 0,
          "a ghost from another rest variant does not replace the current variant");
    {
        QImage repeatedGhost(220, 180, QImage::Format_ARGB32_Premultiplied);
        repeatedGhost.fill(background);
        QPainter painter(&repeatedGhost);
        editor.renderQt(info, painter);
        check(repeatedGhost == variantGhost,
              "a repeated paint reuses the evaluated ghost cache byte-exactly");
    }
    skeleton.variantTrack().setKeyValue(6, float(skeleton.variantId(0)));
    skeleton.touch();
    {
        QImage changedGhost(220, 180, QImage::Format_ARGB32_Premultiplied);
        changedGhost.fill(background);
        QPainter painter(&changedGhost);
        editor.renderQt(info, painter);
        check(changedGhost != variantGhost,
              "a rig revision invalidates and rebuilds the ghost cache");
    }
    skeleton.variantTrack().setKeyValue(6, float(skeleton.variantId(1)));
    skeleton.touch();

    param.onionSkin = true;
    param.onionSkinBefore = 0;
    param.onionSkinAfter = 0;
    editor.updateParam(param);
    QImage noGhosts(220, 180, QImage::Format_ARGB32_Premultiplied);
    noGhosts.fill(background);
    {
        QPainter painter(&noGhosts);
        editor.renderQt(info, painter);
    }
    check(noGhosts == currentOnly, "zero ghost counts leave the current rig untouched");

    if (!gTestArgs.isEmpty()) {
        QDir().mkpath(gTestArgs.first());
        param.onionSkin = true;
        param.onionSkinBefore = 2;
        param.onionSkinAfter = 2;
        editor.updateParam(param);
        QImage shot(420, 260, QImage::Format_ARGB32_Premultiplied);
        QLinearGradient gradient(QPointF(0, 0), QPointF(420, 260));
        gradient.setColorAt(0.0, QColor(38, 43, 54));
        gradient.setColorAt(1.0, QColor(18, 21, 27));
        QPainter painter(&shot);
        painter.fillRect(shot.rect(), gradient);
        painter.setPen(QPen(QColor(90, 98, 115), 1.0));
        painter.setBrush(QColor(202, 112, 72, 120));
        painter.drawRoundedRect(QRectF(90, 55, 250, 145), 24, 24);
        painter.end();
        core::CameraInfo shotCamera;
        shotCamera.reset(QSize(420, 260), 1.0, QSize(0, 0), QPoint(100, 40));
        core::RenderInfo shotInfo;
        shotInfo.camera = shotCamera;
        QPainter rig(&shot);
        editor.renderQt(shotInfo, rig);
        rig.end();
        const QString path = gTestArgs.first()
            + QStringLiteral("/01-onion-dark.png");
        shot.save(path);
        std::printf("SHOT %s\n", path.toLocal8Bit().constData());
    }
    }
};

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    for (int i = 1; i < argc; ++i) {
        const QString argument = QString::fromLocal8Bit(argv[i]);
        if (argument == QLatin1String("-o"))
            ++i;
        else if (!argument.startsWith(QLatin1Char('-')))
            gTestArgs << argument;
    }
    TestPoseOnionSkin test;
    return QTest::qExec(&test, argc, argv);
}
#include "pose_onion_skin.moc"
