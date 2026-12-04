// Folder bounds are the union of visible descendants mapped into the folder's
// own content space. The transform tool's box is only as correct as this answer,
// so it has its own headless gate instead of living inside a private helper.
#include <QCoreApplication>
#include <QRectF>
#include <cstdio>
#include <memory>

#include "core/FolderNode.h"
#include "core/TimeKeyBlender.h"
#include "core/TimeInfo.h"
#include "ctrl/srt/srt_ContentBounds.h"
#include "XCAssert.h"
#include "XCReport.h"

// Project.cpp references this GUI symbol only for the optional .aemus sidecar.
#include "gui/AudioPlaybackWidget.h"
bool AudioPlaybackWidget::deserialize(const QJsonObject&, std::vector<audioConfig>*) { return false; }

class HarnessAssertHandler : public XCAssertHandler {
public:
    void failure() const override { std::abort(); }
};
class HarnessErrorHandler : public XCErrorHandler {
public:
    void critical(const QString&, const QString&, const QString&) const override { std::abort(); }
};
HarnessAssertHandler gAssertHandler;
HarnessErrorHandler gErrorHandler;
XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

namespace {

int failures = 0;
void check(bool aOk, const char* aWhat) {
    std::printf("%s  %s\n", aOk ? "PASS" : "FAIL", aWhat);
    if (!aOk) ++failures;
}

bool near(const QRectF& aRect, const QRectF& aExpected, qreal aTolerance = 0.01) {
    return qAbs(aRect.x() - aExpected.x()) < aTolerance
        && qAbs(aRect.y() - aExpected.y()) < aTolerance
        && qAbs(aRect.width() - aExpected.width()) < aTolerance
        && qAbs(aRect.height() - aExpected.height()) < aTolerance;
}

void checkRect(const ctrl::srt::ContentBounds& aBounds, const QRectF& aExpected,
               const char* aWhat) {
    if (!aBounds.valid || !near(aBounds.rect, aExpected)) {
        std::printf("  measured %.2f,%.2f %.2fx%.2f expected %.2f,%.2f %.2fx%.2f\n",
                    aBounds.rect.x(), aBounds.rect.y(),
                    aBounds.rect.width(), aBounds.rect.height(),
                    aExpected.x(), aExpected.y(),
                    aExpected.width(), aExpected.height());
    }
    check(aBounds.valid && near(aBounds.rect, aExpected), aWhat);
}

void update(core::ObjectNode& aRoot) {
    core::TimeInfo time;
    time.frame = core::Frame(0);
    time.frameRange = util::Range(0, 24);
    time.fps = 24;
    core::TimeKeyBlender blender(aRoot, false);
    blender.updateCurrents(&aRoot, time);
}

std::unique_ptr<core::FolderNode> folder(const char* aName, const QVector2D& aPos,
                                         const QRect& aInitialRect = QRect()) {
    auto out = std::make_unique<core::FolderNode>(QString::fromLatin1(aName));
    out->setDefaultPosture(aPos);
    if (aInitialRect.isValid()) {
        out->setInitialRect(aInitialRect);
    }
    return out;
}

void testNestedFoldersUseLocalSpace() {
    auto root = folder("root", QVector2D(100.0f, 200.0f));
    auto child = folder("child", QVector2D(10.0f, 20.0f));
    auto leaf = folder("leaf", QVector2D(5.0f, 5.0f), QRect(0, 0, 20, 10));
    child->children().pushBack(leaf.release());
    root->children().pushBack(child.release());
    update(*root);

    const ctrl::srt::ContentBounds bounds = ctrl::srt::contentBoundsForNode(*root);
    checkRect(bounds, QRectF(15.0, 25.0, 20.0, 10.0),
              "nested folder bounds are expressed in the parent's content space");
}

void testRotationExpandsTheAabb() {
    auto root = folder("root", QVector2D(100.0f, 200.0f));
    auto child = folder("child", QVector2D(10.0f, 20.0f), QRect(0, 0, 100, 50));
    child->timeLine()->setChannelBaseValue(core::TimeKeyType_Rotate, 0, 3.14159265f / 2.0f);
    root->children().pushBack(child.release());
    update(*root);

    const ctrl::srt::ContentBounds bounds = ctrl::srt::contentBoundsForNode(*root);
    checkRect(bounds, QRectF(-40.0, 20.0, 50.0, 100.0),
              "a rotated child contributes its world-space AABB, not its unrotated rect");
}

void testVisibleUnionOverridesInitialRect() {
    auto root = folder("root", QVector2D(), QRect(0, 0, 5, 5));
    auto a = folder("a", QVector2D(10.0f, 0.0f), QRect(0, 0, 10, 10));
    auto b = folder("b", QVector2D(40.0f, 20.0f), QRect(0, 0, 10, 10));
    auto hidden = folder("hidden", QVector2D(200.0f, 200.0f), QRect(0, 0, 10, 10));
    hidden->setVisibility(false);
    root->children().pushBack(a.release());
    root->children().pushBack(b.release());
    root->children().pushBack(hidden.release());
    update(*root);

    const ctrl::srt::ContentBounds bounds = ctrl::srt::contentBoundsForNode(*root);
    checkRect(bounds, QRectF(10.0, 0.0, 40.0, 30.0),
              "a folder's box is the visible child union and ignores hidden nodes");
}

} // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    testNestedFoldersUseLocalSpace();
    testRotationExpandsTheAabb();
    testVisibleUnionOverridesInitialRect();
    if (failures) {
        std::printf("FAILED %d check(s)\n", failures);
        return 1;
    }
    std::printf("OK: folder content bounds use local transforms and visible children\n");
    return 0;
}
