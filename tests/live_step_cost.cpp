// What ONE live inspector step of a filter field costs, measured on this machine.
//
// This is the instrument behind the numbers in gui::FilterRowModel::previewValue's
// declaration and in KeyAccessor::previewChannelValue's contract: the claim those
// comments make is that a filter field previews while the drag moves because the
// step costs the frame a repaint pays anyway, and that is a number, not an
// opinion. It renders the SAME document tests/filter_live_pixels.cpp gates
// (tests/filter_frame_fixture.h), so the gate's oracle and this table describe one
// frame.
//
// A step is split into the three things it really does:
//   write   the row model's previewValue() -> facing a channel base value or a key
//   blend   the driver's flushPendingBlend (cache reset + re-blend at the frame)
//   frame   core::ObjectTree::render of the whole tree into the frame target
// and the table prints the median of each over `--reps` steps, plus the direct and
// static-composite frames the step's frame is compared with.
//
// Run it by hand (it needs a display for the GL context; the device is asserted
// by the suite's wrapper - do not read these numbers off a software renderer):
//   tests/support/headless-x.sh -- build/tests/Debug/live_step_cost
//   tests/support/headless-x.sh -- build/tests/Debug/live_step_cost --size 3840x2160
//
// TOOL, not a gate: it reports a cost and asserts nothing, so a ctest entry could
// only ever be green. Re-run it when a filter pass, the blend or the frame path
// changes, and update the numbers where they are quoted.
// R10-ok: a measurement harness, not a ctest gate (`ae_test_binary(tool ...)`
// registers no test); its contract is the table it prints.
#include <QApplication>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLVersionFunctionsFactory>
#include <QSurfaceFormat>
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <memory>
#include <vector>

#include "XCAssert.h"
#include "filter_frame_fixture.h"
#include "gl/Global.h"
#include "gl/VertexArrayObject.h"
#include "gui/AudioPlaybackWidget.h"
#include "gui/ViaPoint.h"
#include "gui/qml/FilterStackModel.h"
#include "gui/qml/InspectorViewModel.h"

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
XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

namespace gui {
// The model only reaches this from the asset chooser.
img::ResourceNode* ViaPoint::requireOneResource() { return nullptr; }
} // namespace gui

namespace {

using Clock = std::chrono::steady_clock;

double msSince(Clock::time_point aStart) {
    return std::chrono::duration<double, std::milli>(Clock::now() - aStart).count();
}

double median(std::vector<double>& aValues) {
    if (aValues.empty())
        return 0.0;
    std::sort(aValues.begin(), aValues.end());
    return aValues.at(aValues.size() / 2);
}

struct Options {
    QSize canvas = QSize(1920, 1080);
    QSize image = QSize(1024, 1024);
    int layers = 3;
    int reps = 21;
    bool twoSizes = false;
};

class Tool {
public:
    bool init() {
        QSurfaceFormat format;
        format.setProfile(QSurfaceFormat::CoreProfile);
        format.setVersion(gl::Global::kVersion.first, gl::Global::kVersion.second);
        QSurfaceFormat::setDefaultFormat(format);
        mSurface.setFormat(format);
        mSurface.create();
        mContext.setFormat(format);
        if (!mSurface.isValid() || !mContext.create() || !mContext.makeCurrent(&mSurface))
            return false;
        auto* funcs = QOpenGLVersionFunctionsFactory::get<gl::Global::Functions>(&mContext);
        if (!funcs || !funcs->initializeOpenGLFunctions())
            return false;
        gl::Global::setContext(mContext, mSurface);
        gl::Global::setFunctions(*funcs);
        mDefaultVao.reset(new gl::VertexArrayObject());
        mDefaultVao->bind();
        return true;
    }

    void shutdown() {
        mInspector.reset();
        mTarget.reset();
        mScene.reset();
        mDefaultVao.reset();
        mContext.doneCurrent();
    }

    void run(const Options& aOptions) {
        // A second size reuses the ONE context: only the document (and its GL
        // textures) is rebuilt, and the previous one is released first.
        mInspector.reset();
        mTarget.reset();
        mScene.reset();
        mScene.reset(new filter_frame::Scene(aOptions.canvas, aOptions.image, aOptions.layers));
        mInspector.reset(new gui::InspectorViewModel(nullptr));
        // The layer the panel edits (the first one): its own filter isolates it.
        mInspector->setProject(&mScene->project());
        mInspector->setTarget(mScene->layer(0));
        mTime = mScene->time(0);
        mTarget.reset(new filter_frame::Target(aOptions.canvas));

        std::printf("\nlive_step_cost: %dx%d canvas, %d x %dx%d layers in a folder, frame 0\n",
                    aOptions.canvas.width(), aOptions.canvas.height(), aOptions.layers,
                    aOptions.image.width(), aOptions.image.height());
        std::printf("  %-28s %8s %8s %8s %8s\n", "case", "write", "blend", "frame", "total");

        measure("direct frame", aOptions, core::TimeKeyType_TERM);
        measure("composite + blur (static)", aOptions, core::TimeKeyType_Blur);
        measure("composite + wave (static)", aOptions, core::TimeKeyType_Wave);

        // One live step at a time, on the field the user actually drags: the blur
        // card's AMOUNT (three channels in one command), the wave's strength, and
        // one of the wave's SHAPE rows - a different write shape (a whole
        // core::WaveStateKey on the property's state track) whose cost therefore
        // had to be measured rather than assumed.
        liveSteps("blur amount", core::TimeKeyType_Blur, -1, aOptions);
        liveSteps("wave strength", core::TimeKeyType_Wave, -1, aOptions);
        liveSteps(
            "wave shape (speed)", core::TimeKeyType_Wave,
            gui::FilterRowModel::kWaveSpeedField, aOptions
        );
    }

private:
    gui::FilterRowModel* addFilter(core::TimeKeyType aType) {
        mInspector->filters()->addFilter(int(aType));
        mScene->project().commandStack().clear(); // the add is setup, not a step
        for (int i = 0; i < mInspector->filters()->rows().size(); ++i) {
            gui::FilterRowModel* row = mInspector->filters()->rowAt(i);
            if (row && row->type() == int(aType))
                return row;
        }
        return nullptr;
    }

    void removeFilter(core::TimeKeyType aType) {
        mInspector->filters()->removeFilter(int(aType));
        mScene->project().commandStack().clear();
    }

    // A frame with whatever the filter stack holds now: flush, then render, which
    // is the work a repaint does after an edit.
    double staticFrame(const Options& aOptions) {
        std::vector<double> frames;
        for (int i = 0; i < aOptions.reps; ++i) {
            const auto start = Clock::now();
            filter_frame::Target::flushBlend(mScene->root(), mTime);
            mTarget->renderOnly(mScene->tree(), mTime, aOptions.canvas);
            frames.push_back(msSince(start));
        }
        return median(frames);
    }

    void measure(const char* aName, const Options& aOptions, core::TimeKeyType aFilter) {
        if (aFilter != core::TimeKeyType_TERM) {
            gui::FilterRowModel* row = addFilter(aFilter);
            if (!row) {
                std::printf("  %-28s (the filter did not install)\n", aName);
                return;
            }
            // A static, ACTIVE value: the composite path is what the filter
            // costs. setAmount(160) is what d66e3115 measured at 1080p.
            if (aFilter == core::TimeKeyType_Blur)
                row->setAmount(160.0);
            else
                row->setWaveStrength(30.0);
            mScene->project().commandStack().clear();
        }
        const double frame = staticFrame(aOptions);
        std::printf("  %-28s %8s %8s %8.2f %8.2f\n", aName, "-", "-", frame, frame);
        if (aFilter != core::TimeKeyType_TERM)
            removeFilter(aFilter);
    }

    // aField < 0: the property's first graph channel (or the blur amount); else the
    // row's own field id (the wave shape rows live above the five channels).
    void liveSteps(
        const char* aName, core::TimeKeyType aFilter, int aField, const Options& aOptions
    ) {
        gui::FilterRowModel* row = addFilter(aFilter);
        if (!row)
            return;
        std::vector<double> writes;
        std::vector<double> blends;
        std::vector<double> frames;
        std::vector<double> totals;
        for (int i = 0; i < aOptions.reps; ++i) {
            // A drag moves the value every step; nothing is released until the
            // pointer is (and this tool never releases: it drops the gesture).
            const auto start = Clock::now();
            if (aField == gui::FilterRowModel::kWaveSpeedField) {
                row->previewValue(aField, 1.0 + double(i % 16) * 0.1);
            } else if (aFilter == core::TimeKeyType_Blur) {
                row->previewValue(row->amountChannel(), 120.0 + double(i % 16));
            } else {
                row->previewValue(0, 24.0 + double(i % 16));
            }
            const auto afterWrite = Clock::now();
            filter_frame::Target::flushBlend(mScene->root(), mTime);
            const auto afterBlend = Clock::now();
            mTarget->renderOnly(mScene->tree(), mTime, aOptions.canvas);
            const auto afterFrame = Clock::now();
            writes.push_back(std::chrono::duration<double, std::milli>(afterWrite - start).count());
            blends.push_back(
                std::chrono::duration<double, std::milli>(afterBlend - afterWrite).count()
            );
            frames.push_back(
                std::chrono::duration<double, std::milli>(afterFrame - afterBlend).count()
            );
            totals.push_back(
                std::chrono::duration<double, std::milli>(afterFrame - start).count()
            );
        }
        std::printf(
            "  %-28s %8.3f %8.2f %8.2f %8.2f\n", aName, median(writes), median(blends),
            median(frames), median(totals)
        );
        mInspector->accessor().endLivePreview();
        removeFilter(aFilter);
    }

    QOffscreenSurface mSurface;
    QOpenGLContext mContext;
    QScopedPointer<gl::VertexArrayObject> mDefaultVao;
    std::unique_ptr<filter_frame::Scene> mScene;
    std::unique_ptr<gui::InspectorViewModel> mInspector;
    std::unique_ptr<filter_frame::Target> mTarget;
    core::TimeInfo mTime;
};

bool parseSize(const QString& aText, QSize* aOut) {
    const QStringList parts = aText.split(QLatin1Char('x'));
    if (parts.size() != 2)
        return false;
    bool okW = false;
    bool okH = false;
    const int w = parts.at(0).toInt(&okW);
    const int h = parts.at(1).toInt(&okH);
    if (!okW || !okH || w < 16 || h < 16)
        return false;
    *aOut = QSize(w, h);
    return true;
}

void usage() {
    std::fprintf(
        stderr,
        "usage: live_step_cost [--size WxH] [--both] [--image N] [--layers N] [--reps N]\n"
        "  --size WxH   canvas to measure (default 1920x1080)\n"
        "  --both       measure 1920x1080 AND 3840x2160\n"
        "  --image N    each layer's square image edge (default 1024)\n"
        "  --layers N   how many layers the edited folder holds (default 3)\n"
        "  --reps N     steps per case, the printed value is their median (default 21)\n"
        "The GL context needs a display: run it through tests/support/headless-x.sh.\n"
    );
}

} // namespace

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    Options options;
    for (int i = 1; i < argc; ++i) {
        const QString arg = QString::fromLocal8Bit(argv[i]);
        if (arg == QLatin1String("--help") || arg == QLatin1String("-h")) {
            usage();
            return 2;
        }
        const bool hasNext = i + 1 < argc;
        const QString next = hasNext ? QString::fromLocal8Bit(argv[i + 1]) : QString();
        if (arg == QLatin1String("--size")) {
            if (!hasNext || !parseSize(next, &options.canvas)) {
                usage();
                return 2;
            }
            ++i;
        } else if (arg == QLatin1String("--both")) {
            options.twoSizes = true;
        } else if (arg == QLatin1String("--image")) {
            bool ok = false;
            const int edge = hasNext ? next.toInt(&ok) : 0;
            if (!ok || edge < 16) {
                usage();
                return 2;
            }
            options.image = QSize(edge, edge);
            ++i;
        } else if (arg == QLatin1String("--layers")) {
            bool ok = false;
            const int count = hasNext ? next.toInt(&ok) : 0;
            if (!ok || count < 1 || count > 32) {
                usage();
                return 2;
            }
            options.layers = count;
            ++i;
        } else if (arg == QLatin1String("--reps")) {
            bool ok = false;
            const int reps = hasNext ? next.toInt(&ok) : 0;
            if (!ok || reps < 3 || reps > 500) {
                usage();
                return 2;
            }
            options.reps = reps;
            ++i;
        } else {
            usage();
            return 2;
        }
    }

    Tool tool;
    if (!tool.init()) {
        std::fprintf(stderr, "live_step_cost: no GL context (run it on a display)\n");
        return 2;
    }
    if (options.twoSizes) {
        Options small = options;
        small.canvas = QSize(1920, 1080);
        tool.run(small);
        Options large = options;
        large.canvas = QSize(3840, 2160);
        tool.run(large);
    } else {
        tool.run(options);
    }
    tool.shutdown();
    return 0;
}
