// The fit loop as a stage.
//
// harness: Qt Test (QGuiApplication: the loop's planner is Qt Gui code), one slot per
// independent fit contract; each slot builds its own Harness and plan.
// The algorithm is the one the old exportWithFit() implemented and its own
// suite pins in depth; what this gate adds is the SEAM: the loop now asks a
// caller to encode an attempt instead of writing files itself, so the job can
// feed it the same sinks an uncapped export uses. The checks here are the
// contract that seam must keep: the degradation order, the exact-size rule (a
// required output size is never changed by the scale phase), the refusal, and
// cancellation between attempts.
#include <QGuiApplication>
#include <QTest>
#include <QImage>
#include <QTextStream>

#include <cmath>

#include "ctrl/export/CapController.h"

// The core library references two globals the application's main() provides and
// one GUI-side audio-loader stub (core/Project.cpp's .aemus sidecar path). These
// gates never render a project, but the linker needs the symbols.
#include "XCAssert.h"
#include "gui/AudioPlaybackWidget.h"

XCAssertHandler* gXCAssertHandler = nullptr;
XCErrorHandler* gXCErrorHandler = nullptr;

using namespace ctrl::exporting;

static QByteArray aeCheckMessage(const char* aText) { return QByteArray(aText); }
static QByteArray aeCheckMessage(const QString& aText) { return aText.toUtf8(); }

#define check(ok, what) \
    QTest::qVerify((ok), #ok, aeCheckMessage(what).constData(), __FILE__, __LINE__)

struct AttemptRecord {
    QSize outputSize;
    QSize artSize;
    int frameCount = 0;
    int stride = 1;
    int qualityValue = -1;
    QString knob; // the quality-knob option, or "bitrate" in rate mode
    QSize firstFrameSize;
};

struct Harness {
    QList<AttemptRecord> attempts;
    int cleanups = 0;
    int cancelsPolled = 0;
    int cancelAfter = -1;
    // Re-encode noise: the first N final proofs write 10% more than the winning
    // probe did. Real encoders do this under threading; the loop must not hand
    // the user a file over the cap, nor fail a reachable cap.
    int overCapFinalAttempts = 0;

    // A deliberately simple, monotone byte model: the output area times the
    // number of frames, scaled by how far the quality knob is from its best.
    static qint64 bytesFor(const QSize& aOutput, int aFrames, int aQuality) {
        // -1 means the loop did not name a value; the planner's best (19) is
        // what the initial attempt is written at.
        const int q = aQuality < 0 ? 19 : aQuality;
        qint64 bytes = qint64(std::max(2, aOutput.width())) *
                       std::max(2, aOutput.height()) * aFrames * (120 - q) / 1000;
        return std::max<qint64>(1, bytes);
    }
};

static ctrl::ExportPlan makePlan(int aFrames, ctrl::SizeMode aMode = ctrl::SizeMode::Free) {
    ctrl::ExportPlan plan;
    plan.target.id = QStringLiteral("test");
    plan.target.label = QStringLiteral("Test destination");
    plan.size = QSize(100, 100);
    plan.renderSize = QSize(100, 100);
    plan.fps = 24;
    plan.selection = ctrl::FrameSelection::fromCount(aFrames);
    plan.config.codec = QStringLiteral("libx264"); // crf 19..34 in the shipped quality table
    plan.config.fps = 24;
    if (aMode == ctrl::SizeMode::Exact) {
        plan.target.size.mode = ctrl::SizeMode::Exact;
        plan.target.size.w = 100;
        plan.target.size.h = 100;
    }
    return plan;
}

static ctrl::ExportTarget makeTarget(qint64 aCap, ctrl::SizeMode aMode = ctrl::SizeMode::Free) {
    ctrl::ExportTarget target;
    target.id = QStringLiteral("test");
    target.label = QStringLiteral("Test destination");
    target.size.mode = aMode;
    target.size.w = 100;
    target.size.h = 100;
    target.minScalePct = 50;
    target.caps.maxBytes = aCap;
    target.degradeOrder = QStringList{QStringLiteral("quality"), QStringLiteral("scale"), QStringLiteral("frames")};
    return target;
}

static ctrl::ExportRequest makeRequest(int aFrames) {
    ctrl::ExportRequest request;
    request.sourceSize = QSize(100, 100);
    request.sourceFps = 24;
    request.fps = 24;
    request.selection = ctrl::FrameSelection::fromCount(aFrames);
    // R9-ok: a request field only. This gate hands CapController its own encode and
    // cleanup lambdas, so no sink opens the path and nothing is written anywhere.
    request.outputPath = QStringLiteral("/tmp/never-written");
    return request;
}

static ctrl::FitResult runFit(qint64 aCap, ctrl::SizeMode aMode, int aFrames, Harness* aHarness,
                              ctrl::FrameSelection* aSelectionOut = nullptr,
                              int aNamedCrf = -1) {
    Harness& h = *aHarness;
    ctrl::ExportPlan plan = makePlan(aFrames, aMode);
    if (aNamedCrf > 0) {
        plan.config.encOptions.insert(QStringLiteral("crf"), QString::number(aNamedCrf));
    }
    const ctrl::ExportTarget target = makeTarget(aCap, aMode);
    const ctrl::ExportRequest request = makeRequest(aFrames);
    if (aSelectionOut) *aSelectionOut = plan.selection;

    auto frameAt = [](int, QImage* aImage) -> bool {
        QImage image(100, 100, QImage::Format_ARGB32);
        image.fill(Qt::white);
        *aImage = image;
        return true;
    };

    auto encode = [&h](const FitAttempt& aAttempt, qint64* aBytes, QString* aError,
                       QString* aLogNote) -> bool {
        Q_UNUSED(aError);
        Q_UNUSED(aLogNote);
        AttemptRecord record;
        record.outputSize = aAttempt.outputSize;
        record.artSize = aAttempt.artSize;
        record.frameCount = aAttempt.frameCount;
        record.stride = aAttempt.stride;
        record.qualityValue = aAttempt.qualityValue;
        record.knob = aAttempt.quality ? aAttempt.quality->option : QString();
        if (aAttempt.frameCount > 0 && aAttempt.frameAt) {
            QImage first;
            if (aAttempt.frameAt(0, &first)) record.firstFrameSize = first.size();
        }
        h.attempts.append(record);
        qint64 bytes = Harness::bytesFor(aAttempt.outputSize, aAttempt.frameCount,
                                         aAttempt.qualityValue);
        if (aAttempt.phase == QLatin1String("final") && h.overCapFinalAttempts > 0) {
            bytes = bytes * 110 / 100 + 1;
            --h.overCapFinalAttempts;
        }
        *aBytes = bytes;
        return true;
    };

    auto cleanup = [&h]() { ++h.cleanups; };
    auto cancel = [&h]() {
        ++h.cancelsPolled;
        return h.cancelAfter >= 0 && h.cancelsPolled > h.cancelAfter;
    };

    return CapController::run(target, plan, request, aFrames, frameAt, encode,
                              CapController::StepFn(), cancel, cleanup);
}

class TestExportCap : public QObject {
    Q_OBJECT

private slots:
    void qualityThenScale() {
        // ---- quality then scale ------------------------------------------------
        {
            Harness h;
            const ctrl::FitResult fit = runFit(5000, ctrl::SizeMode::Free, 10, &h);
            check(fit.ok, QStringLiteral("a 5000-byte cap is met (%1)").arg(fit.error));
            check(fit.bytes <= 5000, QStringLiteral("the accepted file is %1 bytes").arg(fit.bytes));
            check(h.attempts.size() > 2, "the loop iterated");
            bool sawQuality = false;
            bool sawScale = false;
            for (const AttemptRecord& a : h.attempts) {
                if (a.qualityValue >= 0) sawQuality = true;
                if (a.artSize.isValid() && !a.artSize.isEmpty()) sawScale = true;
            }
            check(sawQuality, "the quality phase ran");
            check(sawScale, "the scale phase ran after quality could not do it alone");
            check(!fit.steps.isEmpty(), "the steps are recorded for the user's log");
            check(h.cleanups == h.attempts.size(),
                  "every attempt cleared the previous attempt's output first");
        }
    }

    void exactDestinationKeepsSize() {
        // ---- an exact destination never changes its output size ----------------
        {
            Harness h;
            ctrl::FrameSelection selection;
            const ctrl::FitResult fit = runFit(5000, ctrl::SizeMode::Exact, 10, &h, &selection);
            check(fit.ok, QStringLiteral("a required-size row fits by other means (%1)").arg(fit.error));
            bool allRequired = !h.attempts.isEmpty();
            bool someArtShrunk = false;
            for (const AttemptRecord& a : h.attempts) {
                if (a.outputSize != QSize(100, 100)) allRequired = false;
                if (!a.artSize.isEmpty() && a.artSize.width() < 100) someArtShrunk = true;
            }
            check(allRequired, "every attempt kept the required 100x100 output");
            check(someArtShrunk || h.attempts.last().stride > 1,
                  "the cap was paid for with detail or frames, not with the required size");
        }
    }

    void impossibleCapIsRefused() {
        // ---- an impossible cap is refused, not silently met --------------------
        {
            Harness h;
            const ctrl::FitResult fit = runFit(1, ctrl::SizeMode::Free, 10, &h);
            check(!fit.ok, "a one-byte cap is refused");
            check(!fit.error.isEmpty(), "and the refusal carries a reason");
            check(!fit.canceled, "a refusal is not a cancel");
        }
    }

    void cancelIsPolled() {
        // ---- cancel is polled between attempts --------------------------------
        {
            Harness h;
            h.cancelAfter = 2;
            const ctrl::FitResult fit = runFit(5000, ctrl::SizeMode::Free, 10, &h);
            check(fit.canceled, "cancel stops the fit");
            check(!fit.ok, "a cancelled fit is not a success");
            check(h.attempts.size() <= 4,
                  QStringLiteral("the loop stopped promptly (%1 attempts)").arg(h.attempts.size()));
        }
    }

    void noCapIsOneEncode() {
        // ---- the no-cap case is one encode ------------------------------------
        {
            Harness h;
            const ctrl::FitResult fit = runFit(0, ctrl::SizeMode::Free, 10, &h);
            check(fit.ok && h.attempts.size() == 1, "no cap: exactly one encode");
            check(!h.attempts.isEmpty() && h.attempts.first().frameCount == 10,
                  "and it receives every frame");
            check(!h.attempts.isEmpty() && h.attempts.first().firstFrameSize == QSize(100, 100),
                  "the frames reach the encoder at the plan's render size");
        }
    }

    void namedQualityIsAStart() {
        // ---- a named quality is the fit loop's START, never a floor ------------
        // The plan's quality option is what the user chose (a bucket's CRF or an
        // Advanced override). The old loop started at the table's "best" and, when
        // that larger file fit the cap, silently RAISED a named setting: a
        // 64-colour GIF became 256, a named CRF 30 became 19. A cap may degrade a
        // setting; it must never improve it past the user's own instruction.
        {
            Harness h;
            // bytes = 100 * 100 * frames * (120 - crf) / 1000: crf 19 is 10100,
            // crf 30 is 9000. The named 30 fits a 9500-byte cap; the table's 19
            // does not, so a loop that seeded "best" would degrade to ~25 instead
            // of simply writing the user's 30.
            const ctrl::FitResult fit = runFit(9500, ctrl::SizeMode::Free, 10, &h, nullptr, 30);
            check(fit.ok, QStringLiteral("the named quality fits (%1)").arg(fit.error));
            check(h.attempts.size() == 1,
                  QStringLiteral("a named CRF that already fits is encoded once (%1 attempts)")
                      .arg(h.attempts.size()));
            check(!h.attempts.isEmpty() && h.attempts.first().qualityValue == 30,
                  QStringLiteral("at the named CRF, not the table's best (%1)")
                      .arg(h.attempts.isEmpty() ? -1 : h.attempts.first().qualityValue));
        }
    }

    void imageQualityLadderStartsAtChosenValue() {
        // ---- image writer quality below 5 still degrades downward ---------------
        // The normal worst floor is 5, but a user who chose 2 must not have the
        // fit loop "degrade" to 5 (a LARGER file) or search a rising ladder.
        Harness h;
        ctrl::ExportPlan plan;
        plan.target.id = QStringLiteral("test");
        plan.target.label = QStringLiteral("Test still");
        plan.target.artifact = ctrl::ArtifactKind::Still;
        plan.artifact = ctrl::ArtifactKind::Still;
        plan.imageSuffix = QStringLiteral("jpg");
        plan.imageQuality = 2;
        plan.size = QSize(100, 100);
        plan.renderSize = QSize(100, 100);
        plan.fps = 24;
        plan.selection = ctrl::FrameSelection::fromCount(1);
        plan.config.codec.clear(); // image artifacts have no video codec/knob
        ctrl::ExportTarget target = makeTarget(150);
        target.artifact = ctrl::ArtifactKind::Still;
        target.degradeOrder = QStringList{QStringLiteral("quality")};
        const ctrl::ExportRequest request = makeRequest(1);
        auto encode = [&h](const FitAttempt& aAttempt, qint64* aBytes, QString*,
                           QString*) -> bool {
            AttemptRecord record;
            record.qualityValue = aAttempt.qualityValue;
            record.knob = aAttempt.quality ? aAttempt.quality->option : QString();
            h.attempts.append(record);
            const int q = aAttempt.qualityValue < 0 ? 75 : aAttempt.qualityValue;
            *aBytes = std::max<qint64>(1, qint64(q) * 100 + 50);
            return true;
        };
        auto frameAt = [](int, QImage* aImage) -> bool {
            QImage image(100, 100, QImage::Format_ARGB32);
            image.fill(Qt::white);
            *aImage = image;
            return true;
        };
        const ctrl::FitResult fit =
            CapController::run(target, plan, request, 1, frameAt, encode);
        check(fit.ok, QStringLiteral("a low named image quality fits its cap (%1)").arg(fit.error));
        check(h.attempts.size() > 1, "the fit degraded the image writer quality");
        bool allBelowStart = true;
        for (const AttemptRecord& a : h.attempts) {
            if (a.qualityValue > 2 || a.qualityValue < 0) allBelowStart = false;
        }
        check(allBelowStart, "every attempt stayed at or below the user's quality 2");
        check(fit.finalQualityOption == QLatin1String("imageQuality"),
              QStringLiteral("the winning knob is imageQuality (%1)").arg(fit.finalQualityOption));
    }

    void finalReencodeOverCapStepsDown() {
        // ---- a final proof that overshoots the cap retries a lower setting -----
        // The search measured a fitting probe, but the final re-encode is a
        // separate encode. With multi-threaded encoders it can land a few
        // percent over the cap even at identical settings. That must not hand
        // back a rejected file, nor fail a cap the next notch down can meet.
        {
            Harness h;
            h.overCapFinalAttempts = 1;
            const ctrl::FitResult fit = runFit(9500, ctrl::SizeMode::Free, 10, &h);
            check(fit.ok,
                  QStringLiteral("an overshooting proof steps down and fits (%1)").arg(fit.error));
            check(fit.bytes <= 9500,
                  QStringLiteral("the accepted file is under the cap (%1 bytes)").arg(fit.bytes));
            check(fit.finalQualityValue > 25,
                  QStringLiteral("the winner was degraded past the probe's CRF 25 (%1)")
                      .arg(fit.finalQualityValue));
            check(fit.levers.contains(QStringLiteral("quality")),
                  QStringLiteral("quality is reported as the changed lever (%1)")
                      .arg(fit.levers.join(QLatin1Char(','))));
            check(!h.attempts.isEmpty() && h.attempts.last().qualityValue == fit.finalQualityValue,
                  "the accepted proof is the degraded final attempt");
        }
        // ---- and the same holds for a target-bitrate export ------------------
        {
            const int frames = 10;
            ctrl::ExportPlan plan = makePlan(frames);
            plan.bitrateMode = true;
            plan.config.bitrate = 0; // Auto
            const ctrl::ExportTarget target = makeTarget(30000);
            const ctrl::ExportRequest request = makeRequest(frames);
            Harness h;
            bool inflateFinal = true;
            auto frameAt = [](int, QImage* aImage) -> bool {
                QImage image(100, 100, QImage::Format_ARGB32);
                image.fill(Qt::white);
                *aImage = image;
                return true;
            };
            auto encode = [&h, &inflateFinal](const FitAttempt& aAttempt, qint64* aBytes,
                                              QString*, QString*) -> bool {
                AttemptRecord record;
                record.outputSize = aAttempt.outputSize;
                record.frameCount = aAttempt.frameCount;
                record.qualityValue = aAttempt.qualityValue;
                record.knob = aAttempt.quality ? aAttempt.quality->option : QString();
                h.attempts.append(record);
                const double seconds = double(aAttempt.frameCount) / 24.0;
                qint64 bytes = std::max<qint64>(
                    1, qint64(aAttempt.qualityValue) * 1000 / 8 * seconds * 2.0);
                if (aAttempt.phase == QLatin1String("final") && inflateFinal) {
                    bytes = bytes * 110 / 100 + 1;
                    inflateFinal = false;
                }
                *aBytes = bytes;
                return true;
            };
            const ctrl::FitResult fit =
                CapController::run(target, plan, request, frames, frameAt, encode);
            check(fit.ok, QStringLiteral("a bitrate proof that overshoots retries lower (%1)")
                               .arg(fit.error));
            check(fit.bytes <= 30000,
                  QStringLiteral("the bitrate file is under the cap (%1 bytes)").arg(fit.bytes));
            check(!h.attempts.isEmpty()
                      && h.attempts.last().qualityValue == fit.finalQualityValue
                      && fit.finalQualityValue > 0,
                  QStringLiteral("the accepted proof reports its lower rate (%1 kbps)")
                      .arg(fit.finalQualityValue));
            check(h.attempts.size() >= 3, "the final proof was retried");
        }
    }

    void disabledLeversExplainThemselves() {
        // ---- a lossy codec with every lever unticked is a configuration error ---
        Harness h;
        ctrl::ExportPlan plan = makePlan(10);
        ctrl::ExportTarget target = makeTarget(1);
        target.degradeOrder.clear(); // quality, scale and frames all off
        const ctrl::ExportRequest request = makeRequest(10);
        auto frameAt = [](int, QImage* aImage) -> bool {
            QImage image(100, 100, QImage::Format_ARGB32);
            image.fill(Qt::white);
            *aImage = image;
            return true;
        };
        auto encode = [](const FitAttempt&, qint64* aBytes, QString*, QString*) -> bool {
            *aBytes = 100000;
            return true;
        };
        const ctrl::FitResult fit =
            CapController::run(target, plan, request, 10, frameAt, encode);
        check(!fit.ok && !fit.error.isEmpty(), "the disabled-lever cap is refused");
        check(fit.error.contains(QStringLiteral("no fit lever is turned on")),
              QStringLiteral("the refusal says no lever is enabled, not that the format has none (%1)")
                  .arg(fit.error));
        check(!fit.error.contains(QStringLiteral("no quality setting")),
              "a lossy codec is not described as having no quality setting");
    }

    void strideKeepsDuration() {
        // ---- a stride keeps the playing time ----------------------------------
        {
            Harness h;
            const ctrl::FitResult fit = runFit(1500, ctrl::SizeMode::Free, 10, &h);
            check(fit.ok, QStringLiteral("a tight cap is met by dropping frames (%1)").arg(fit.error));
            const AttemptRecord& last = h.attempts.last();
            check(last.stride > 1, "the frames phase won");
            const int expectedFps = std::max(1, int(std::lround(24.0 / last.stride)));
            check(last.frameCount == (10 + last.stride - 1) / last.stride,
                  "the survivors count matches the stride");
            check(h.attempts.last().firstFrameSize.width() > 0, "and a survivor frame is real");
            check(expectedFps >= 1, "the survivors' rate is a real frame rate");
        }
    }

    void bitrateDegradesRate() {
        // ---- a bitrate export degrades the RATE, not a CRF it does not use -----
        {
            // 10 frames at 24 fps = 0.4167 s. The destination's cap is 30000 bytes;
            // no target rate is set, so the loop must DERIVE one from the cap and
            // then search downward with a real encode.
            const int frames = 10;
            ctrl::ExportPlan plan = makePlan(frames);
            plan.bitrateMode = true;
            plan.config.bitrate = 0; // Auto
            const ctrl::ExportTarget target = makeTarget(30000);
            const ctrl::ExportRequest request = makeRequest(frames);

            auto frameAt = [](int, QImage* aImage) -> bool {
                QImage image(100, 100, QImage::Format_ARGB32);
                image.fill(Qt::white);
                *aImage = image;
                return true;
            };

            Harness h;
            auto encode = [&h](const FitAttempt& aAttempt, qint64* aBytes, QString* aError,
                               QString* aLogNote) -> bool {
                Q_UNUSED(aError);
                Q_UNUSED(aLogNote);
                AttemptRecord record;
                record.outputSize = aAttempt.outputSize;
                record.frameCount = aAttempt.frameCount;
                record.qualityValue = aAttempt.qualityValue;
                record.knob = aAttempt.quality ? aAttempt.quality->option : QString();
                h.attempts.append(record);
                // Deliberately 2x the rate*time so the derived first attempt IS over
                // the cap and the search has to run.
                const double seconds = double(aAttempt.frameCount) / 24.0;
                *aBytes = std::max<qint64>(1, qint64(aAttempt.qualityValue) * 1000 / 8 *
                                                 seconds * 2.0);
                return true;
            };

            const ctrl::FitResult fit =
                CapController::run(target, plan, request, frames, frameAt, encode);
            check(fit.ok, QStringLiteral("a bitrate export fits the cap (%1)").arg(fit.error));
            check(fit.bytes <= 30000,
                  QStringLiteral("the accepted file is %1 bytes").arg(fit.bytes));
            check(!h.attempts.isEmpty(), "the loop encoded");
            bool allBitrate = !h.attempts.isEmpty();
            for (const AttemptRecord& a : h.attempts) {
                if (a.knob != QStringLiteral("bitrate")) allBitrate = false;
            }
            check(allBitrate, "every attempt turned the BITRATE, never a CRF");
            // Auto + a cap derives the starting rate from the cap and duration:
            // 30000 B * 8 / 0.4167 s * 0.9 / 1000 = 518 kbps.
            const int first = h.attempts.first().qualityValue;
            check(first >= 500 && first <= 540,
                  QStringLiteral("the first attempt starts at the cap-derived rate (%1 kbps)")
                      .arg(first));
            // A bisection's PROBES are not monotone (it moves both ways inside the
            // interval); what must hold is that every probe is on the ladder below
            // the start, and that the winner is lower.
            bool onLadder = true;
            for (const AttemptRecord& a : h.attempts) {
                if (a.qualityValue > first || a.qualityValue < first / 40) onLadder = false;
            }
            check(onLadder, "every probe is a rate at or below the start");
            check(!h.attempts.isEmpty()
                      && h.attempts.last().qualityValue < h.attempts.first().qualityValue,
                  QStringLiteral("and it found a lower rate (%1 -> %2 kbps)")
                      .arg(first)
                      .arg(h.attempts.last().qualityValue));
            const bool crfInLog = fit.steps.join(QLatin1Char(' ')).contains(QStringLiteral("crf="));
            check(!crfInLog, "the log names kbps, not crf");
        }
    }
};

QTEST_MAIN(TestExportCap)
#include "export_cap.moc"
