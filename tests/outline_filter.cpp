// Outline filter product contract (widget-free): catalog/row labels and summary,
// content-space width/opacity/color editing, RGB as ONE undo command, keying,
// fixed-padding Amount mask rect, and timeline serialization.
//
// harness: Qt Test (QTEST_GUILESS_MAIN; Project, timeline, inspector models and
// an in-memory serializer only; no GL context or window).
#include <QCoreApplication>
#include <QTest>
#include <QVersionNumber>
#include <cmath>
#include <cstdio>
#include <memory>
#include <sstream>

#include "XCAssert.h"
#include "XCReport.h"
#include "cmnd/Stack.h"
#include "core/Animator.h"
#include "core/ChannelKey.h"
#include "core/Deserializer.h"
#include "core/FilterMask.h"
#include "core/FolderNode.h"
#include "core/FormatVersion.h"
#include "core/LayerNode.h"
#include "core/OutlineKey.h"
#include "core/Project.h"
#include "core/Serializer.h"
#include "core/TimeKeyExpans.h"
#include "core/TimeLine.h"
#include "ctrl/MaskEditor.h"
#include "ctrl/TimeLineUtil.h"
#include "gl/DeviceInfo.h"
#include "gui/qml/FilterStackModel.h"
#include "gui/qml/InspectorViewModel.h"
#include "gui/ViaPoint.h"
#include "util/IDSolver.h"
#include "util/IProgressReporter.h"
#include "util/StreamReader.h"
#include "util/StreamWriter.h"

#include "gui/AudioPlaybackWidget.h"

class HarnessAssertHandler: public XCAssertHandler {
public:
    void failure() const override { std::abort(); }
};
class HarnessErrorHandler: public XCErrorHandler {
public:
    void critical(const QString& aTitle, const QString& aText, const QString&) const override {
        std::fprintf(stderr, "[warning] %s: %s\n", aTitle.toUtf8().constData(),
                     aText.toUtf8().constData());
    }
};
HarnessAssertHandler gAssertHandler;
HarnessErrorHandler gErrorHandler;
XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

namespace gui {
img::ResourceNode* ViaPoint::requireOneResource() { return nullptr; }
}

namespace {

class TestAnimator: public core::Animator {
public:
    core::Frame currentFrame() const override { return core::Frame(mFrame); }
    void stop() override {}
    void suspend() override {}
    void resume() override {}
    bool isSuspended() const override { return false; }
    void setFrame(int aFrame) { mFrame = aFrame; }
private:
    int mFrame = 0;
};

class NullReporter: public util::IProgressReporter {
public:
    void setSection(const QString&) override {}
    void setMaximum(int) override {}
    void setProgress(int) override {}
    bool wasCanceled() const override { return false; }
};

std::string serializeTimeline(const core::TimeLine& aLine) {
    std::ostringstream bytes;
    util::StreamWriter writer(bytes);
    core::Serializer out(writer);
    QTest::qVerify(aLine.serialize(out), "serialize", "the timeline serializes", __FILE__, __LINE__);
    return bytes.str();
}

bool deserializeTimeline(const std::string& aBytes, core::TimeLine& aLine,
                         QVersionNumber aVersion = QVersionNumber(0, AE_PROJECT_FORMAT_MINOR_VERSION)) {
    std::istringstream input(aBytes);
    util::LEStreamReader reader(input);
    util::IDSolver<void*> solver;
    NullReporter reporter;
    gl::DeviceInfo device;
    core::Deserializer in(reader, solver, aBytes.size() + 1, aVersion, device, reporter, 0);
    return aLine.deserialize(in);
}

#define CHECK(cond) \
    do { \
        if (!QTest::qVerify((cond), #cond, "", __FILE__, __LINE__)) \
            return; \
    } while (false)

} // namespace

class TestOutlineFilter : public QObject {
    Q_OBJECT

private slots:
    void modelEditingAndKeying() {
        TestAnimator animator;
        animator.setFrame(5);
        core::Project project(QStringLiteral("outline_filter.anie"), animator, nullptr);
        project.attribute().setImageSize(QSize(128, 96));
        core::FolderNode folder(QStringLiteral("folder"));
        core::LayerNode layer(QStringLiteral("layer"), project.objectTree().shaderHolder());
        gui::InspectorViewModel inspector(nullptr);
        inspector.setProject(&project);
        inspector.setTarget(&folder);

        // Catalog: Outline is offered alongside the existing filters and its row
        // opens with the visible static preset.
        QStringList names;
        bool outlineCatalog = false;
        for (const QVariant& entry : inspector.filters()->catalog()) {
            const QVariantMap map = entry.toMap();
            names << map.value(QStringLiteral("name")).toString();
            if (map.value(QStringLiteral("name")).toString() == QStringLiteral("Outline")) {
                outlineCatalog = map.value(QStringLiteral("available")).toBool()
                                 && map.value(QStringLiteral("description")).toString()
                                        .contains(QStringLiteral("content space"));
            }
        }
        CHECK(outlineCatalog);
        CHECK(names.indexOf(QStringLiteral("Blur")) >= 0);

        inspector.filters()->addFilter(int(core::TimeKeyType_Outline));
        CHECK(inspector.filters()->hasFilter(int(core::TimeKeyType_Outline)));
        gui::FilterRowModel* row = inspector.filters()->rowAt(0);
        CHECK(row != nullptr);
        CHECK(row->kind() == QStringLiteral("outline"));
        CHECK(row->name() == QStringLiteral("Outline"));
        CHECK(row->outlineWidthLabel() == QStringLiteral("Width (content px)"));
        CHECK(row->outlineOpacityLabel() == QStringLiteral("Opacity"));
        std::printf("outline summary: [%s]\n", qPrintable(row->summary()));
        CHECK(row->summary() == QStringLiteral("Outer · 8 content px · 100%"));
        CHECK(row->widthDescription().contains(QStringLiteral("folder's local coordinate space")));
        CHECK(row->opacityDescription().contains(QStringLiteral("added coverage only")));
        CHECK(row->colorDescription().contains(QStringLiteral("RGB is keyable")));

        // Adding is a visible static preset, no explicit key yet.
        const core::TimeLine& line = *folder.timeLine();
        CHECK(!line.hasChannelKeys(core::TimeKeyType_Outline, 0));
        CHECK(std::abs(line.channelBaseValue(core::TimeKeyType_Outline, 0) - 8.0f) < 1e-5f);
        CHECK(std::abs(line.channelBaseValue(core::TimeKeyType_Outline, 1) - 1.0f) < 1e-5f);
        CHECK(std::abs(line.channelBaseValue(core::TimeKeyType_Outline, 2) - 0.0f) < 1e-5f);
        CHECK(std::abs(line.channelBaseValue(core::TimeKeyType_Outline, 3) - 0.0f) < 1e-5f);
        CHECK(std::abs(line.channelBaseValue(core::TimeKeyType_Outline, 4) - 0.0f) < 1e-5f);
        CHECK(row->keyState() == QStringLiteral("static"));
        CHECK(row->channelKeyAction(0).startsWith(QStringLiteral("Add")));
        CHECK(row->channelKeyAction(2).contains(QStringLiteral("Red")));

        project.commandStack().clear();
        row->setOutlineWidth(14.0);
        CHECK(std::abs(folder.timeLine()->channelBaseValue(core::TimeKeyType_Outline, 0) - 14.0f) < 1e-5f);
        CHECK(row->summary().startsWith(QStringLiteral("Outer · 14 content px")));
        project.commandStack().undo();
        inspector.refreshKeys();
        CHECK(std::abs(folder.timeLine()->channelBaseValue(core::TimeKeyType_Outline, 0) - 8.0f) < 1e-5f);

        row->setOutlineOpacity(0.5);
        CHECK(std::abs(folder.timeLine()->channelBaseValue(core::TimeKeyType_Outline, 1) - 0.5f) < 1e-5f);
        CHECK(row->summary().contains(QStringLiteral("50%")));
        project.commandStack().undo();
        inspector.refreshKeys();
        CHECK(std::abs(folder.timeLine()->channelBaseValue(core::TimeKeyType_Outline, 1) - 1.0f) < 1e-5f);

        // Colour picker writes RGB as ONE command (one undo restores all three).
        project.commandStack().clear();
        row->setOutlineColor(QColor::fromRgbF(1.0f, 0.5f, 0.25f));
        CHECK(std::abs(folder.timeLine()->channelBaseValue(core::TimeKeyType_Outline, 2) - 1.0f) < 1e-5f);
        CHECK(std::abs(folder.timeLine()->channelBaseValue(core::TimeKeyType_Outline, 3) - 0.5f) < 1e-5f);
        CHECK(std::abs(folder.timeLine()->channelBaseValue(core::TimeKeyType_Outline, 4) - 0.25f) < 1e-5f);
        CHECK(row->outlineColor() == QColor::fromRgbF(1.0f, 0.5f, 0.25f));
        const QString colorUndo = project.commandStack().undo();
        inspector.refreshKeys();
        CHECK(!colorUndo.isEmpty());
        CHECK(std::abs(folder.timeLine()->channelBaseValue(core::TimeKeyType_Outline, 2) - 0.0f) < 1e-5f);
        CHECK(std::abs(folder.timeLine()->channelBaseValue(core::TimeKeyType_Outline, 3) - 0.0f) < 1e-5f);
        CHECK(std::abs(folder.timeLine()->channelBaseValue(core::TimeKeyType_Outline, 4) - 0.0f) < 1e-5f);
        CHECK(row->outlineColor() == QColor(0, 0, 0));

        // The row dot keys all five channels in one key; RGB remains editable at
        // the keyed frame and one undo restores it.
        project.commandStack().clear();
        row->toggleKey();
        CHECK(row->keyState() == QStringLiteral("keyed"));
        for (int c = 0; c < 5; ++c)
            CHECK(folder.timeLine()->hasChannelKey(core::TimeKeyType_Outline, c, 5));
        row->setOutlineColor(QColor::fromRgbF(0.25f, 0.75f, 1.0f));
        CHECK(row->outlineColor() == QColor::fromRgbF(0.25f, 0.75f, 1.0f));
        project.commandStack().undo();
        inspector.refreshKeys();
        CHECK(row->outlineColor() == QColor(0, 0, 0));

        // A layer's width description names the layer's image pixels, not the
        // folder's local coordinate space.
        inspector.setTarget(&layer);
        inspector.filters()->addFilter(int(core::TimeKeyType_Outline));
        gui::FilterRowModel* layerRow = inspector.filters()->rowAt(0);
        CHECK(layerRow != nullptr);
        CHECK(layerRow->widthDescription().contains(QStringLiteral("layer's image pixels")));
        CHECK(layerRow->summary() == QStringLiteral("Outer · 8 content px · 100%"));
    }

    void maskRectAndPersistence() {
        TestAnimator animator;
        animator.setFrame(3);
        core::Project project(QStringLiteral("outline_filter_mask.anie"), animator, nullptr);
        project.attribute().setImageSize(QSize(128, 96));
        core::FolderNode folder(QStringLiteral("folder"));
        gui::InspectorViewModel inspector(nullptr);
        inspector.setProject(&project);
        inspector.setTarget(&folder);
        inspector.filters()->addFilter(int(core::TimeKeyType_Outline));

        // Amount mask field is padded by the fixed margin (independent of width):
        // folder local frame is the 128x96 canvas, expanded by 256 on every side.
        ctrl::MaskParam param;
        param.setKind(ctrl::MaskTargetKind_FilterInput);
        param.lane = core::TimeKeyType_Outline;
        param.setChannel(core::FilterMaskChannel_Amount);
        ctrl::MaskEditor editor(project);
        editor.setParam(param);
        CHECK(editor.setTarget(&folder));
        const QRectF content = editor.fieldRect();
        core::FilterMask& mask = folder.timeLine()->ensureFilterMask(
            core::TimeKeyType_Outline, core::FilterMaskChannel_Amount, content);
        CHECK(mask.contentRect() == content);
        CHECK(std::abs(mask.contentRect().left() - (-core::OutlineKey::kMaskMargin)) < 1e-6);
        CHECK(std::abs(mask.contentRect().top() - (-core::OutlineKey::kMaskMargin)) < 1e-6);
        CHECK(std::abs(mask.contentRect().right() - (128.0 + core::OutlineKey::kMaskMargin)) < 1e-6);
        CHECK(std::abs(mask.contentRect().bottom() - (96.0 + core::OutlineKey::kMaskMargin)) < 1e-6);
        // Width animation does not change the field rectangle.
        auto* row = inspector.filters()->rowAt(0);
        CHECK(row != nullptr);
        row->setOutlineWidth(32.0);
        CHECK(editor.fieldRect() == content);

        // Serialization carries filter order, base channels, explicit keys and
        // the mask field (including the padded rect).
        project.commandStack().clear();
        row->setOutlineOpacity(0.75);
        row->setOutlineColor(QColor::fromRgbF(0.2f, 0.4f, 0.6f));
        row->toggleKey();
        animator.setFrame(9);
        row->setOutlineWidth(20.0);
        inspector.refreshKeys();

        const std::string bytes = serializeTimeline(*folder.timeLine());
        core::TimeLine loaded;
        CHECK(deserializeTimeline(bytes, loaded));
        QCOMPARE(loaded.filters().size(), 1);
        CHECK(loaded.filters().at(0).type == core::TimeKeyType_Outline);
        CHECK(loaded.hasFilter(core::TimeKeyType_Outline));
        for (int c = 0; c < 2; ++c) {
            QCOMPARE(loaded.channelBaseValue(core::TimeKeyType_Outline, c),
                     folder.timeLine()->channelBaseValue(core::TimeKeyType_Outline, c));
            QVERIFY(loaded.channelTrack(core::TimeKeyType_Outline, c) != nullptr);
            QVERIFY(loaded.channelKey(core::TimeKeyType_Outline, c, 3) != nullptr);
            QVERIFY(loaded.channelKey(core::TimeKeyType_Outline, c, 9) != nullptr);
            QCOMPARE(loaded.channelKey(core::TimeKeyType_Outline, c, 3)->value(),
                     folder.timeLine()->channelKey(core::TimeKeyType_Outline, c, 3)->value());
            QCOMPARE(loaded.channelKey(core::TimeKeyType_Outline, c, 9)->value(),
                     folder.timeLine()->channelKey(core::TimeKeyType_Outline, c, 9)->value());
        }
        const core::FilterMask* loadedMask = loaded.filterMask(
            core::TimeKeyType_Outline, core::FilterMaskChannel_Amount);
        CHECK(loadedMask != nullptr && loadedMask->contentRect() == content);

        // A legacy timeline (no Outline lane) still loads under the older minor
        // version and stays filter-free.
        core::TimeLine legacy;
        const std::string legacyBytes = serializeTimeline(legacy);
        core::TimeLine older;
        CHECK(deserializeTimeline(legacyBytes, older, QVersionNumber(0, 30)));
        CHECK(!older.hasFilter(core::TimeKeyType_Outline));
    }
};

QTEST_GUILESS_MAIN(TestOutlineFilter)
#include "outline_filter.moc"
