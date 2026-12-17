#include "ctrl/export/CapController.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <climits>
#include <cmath>
#include <memory>

#include "ctrl/export/EncoderSink.h"
#include "ctrl/export/ExportPlanner.h"
#include "ctrl/export/GifSink.h"
#include "ctrl/export/SequenceSink.h"
#include "ctrl/export/StillSink.h"
#include "ctrl/export/VideoSink.h"

namespace ctrl {
namespace exporting {
namespace {

// The frame rate the frames that SURVIVE a stride are written at.
//
// The stride is how the fit's last phase buys bytes: keep every stride-th frame.
// Writing the survivors at the PLAN's rate does not make the animation lighter,
// it makes it SHORTER — a 3-second Telegram sticker capped at stride 2 wrote 45
// of its 90 frames at 30 fps and played 1.5 seconds. The running time the plan
// described is frames/fps, and the only lever on frames/(fps/stride) is the
// RATE, so the survivors are written at fps/stride and the duration stays the
// plan's to within the rounding of that rate.
//
// Both encoders take an INTEGER fps and refuse anything under 1, so:
//  - stride 1 — the un-degraded case — returns the plan's rate UNCHANGED, not
//    a rounded copy of it: no existing output may move;
//  - a plan rate that is not positive stays what it was;
//  - otherwise the rate is fps/stride, rounded to the nearest integer: at most
//    half a frame of duration error;
//  - a rate that rounds BELOW the format floor of 1 is clamped to 1 and
//    *aBelowFloor says so — the duration is then NOT preserved, which the caller
//    must state rather than let a shorter animation pass silently.
int effectiveFpsForStride(int aPlanFps, int aStride, bool* aBelowFloor = nullptr) {
    if (aBelowFloor) *aBelowFloor = false;
    if (aStride <= 1 || aPlanFps <= 0) return aPlanFps;
    const double exact = double(aPlanFps) / double(aStride);
    if (exact < 1.0) {
        if (aBelowFloor) *aBelowFloor = true;
        return 1; // the format floor; a rate of 0 is refused outright
    }
    const int rounded = int(qRound(exact));
    return rounded < 1 ? 1 : rounded;
}

int evenFloor(double aValue) {
    int v = int(aValue);
    if (v < 0) v = 0;
    if (v & 1) --v;
    return std::max(2, v);
}

} // namespace

ctrl::FitResult CapController::run(const ctrl::ExportTarget& aTarget,
                                   const ctrl::ExportPlan& aPlan,
                                   const ctrl::ExportRequest& aRequest,
                                   int aFrameCount, const FrameAtFn& aFrameAt,
                                   const EncodeFn& aEncode,
                                   const StepFn& aOnStep, const CancelFn& aShouldCancel,
                                   const CleanupFn& aCleanup) {
    ctrl::FitResult result;
    result.path = aRequest.outputPath;

    if (!aEncode || !aFrameAt) {
        result.error = tr("The fit loop has no encoder.");
        return result;
    }
    if (aFrameCount <= 0) {
        result.error = tr("No frames were supplied for the size limit.");
        return result;
    }

    const qint64 cap = aTarget.caps.maxBytes;

    // Whether the OUTPUT size is a requirement rather than a ceiling. Eight rows
    // demand an exact size AND cap the bytes, and both constraints are hard
    // upload rejections. The scale phase therefore may not move the output
    // dimensions on those rows: it reduces how much detail the art carries and
    // leaves the size alone. On a Max row the opposite is true and shrinking is
    // the better trade, because a smaller canvas is sharper per byte and the
    // platform accepts anything under its maximum. MaxMinSide belongs with them:
    // it is a FLOOR as well as a ceiling.
    const bool requiredSize = (aTarget.size.mode == ctrl::SizeMode::Exact ||
                               aTarget.size.mode == ctrl::SizeMode::MaxExactSide ||
                               aTarget.size.mode == ctrl::SizeMode::MaxMinSide);

    // The knob the plan already applied its intent through — looked up the same
    // way applyQualityIntent() looked it up, so a hardware-resolved codec still
    // has one. Null = no knob: this codec trades no quality for bytes (FFV1,
    // ProRes), so the loop goes straight to scale and frames.
    //
    // A TARGET-BITRATE export is the other case: the codec may well have a CRF
    // knob, but writing it would silently replace the rate the user chose
    // (libx264 prefers CRF when both are set). The fit loop therefore turns the
    // BITRATE there, over a geometric ladder — bitrate trades multiplicatively,
    // and a 1-kbps linear domain would spend the attempt budget near the top.
    const ctrl::QualityControl quality = ctrl::qualityControlForCodec(aPlan.config.codec);
    ctrl::QualityControl bitrateKnob;
    bitrateKnob.option = QStringLiteral("bitrate");
    ctrl::QualityControl namedQualityKnob;
    // JPEG and WebP image writers have a 0-100 quality lever too; it is the
    // image artifact's own quality knob and participates in the same quality
    // phase. PNG is lossless (no knob), so it is not added there.
    ctrl::QualityControl imageQualityKnob;
    const QString imageSuffix = aPlan.imageSuffix.toLower();
    const bool imageQualityKnobAvailable =
        quality.option.isEmpty() && !aPlan.gifPath
        && (aPlan.artifact == ctrl::ArtifactKind::Still
            || aPlan.artifact == ctrl::ArtifactKind::Sequence)
        && (imageSuffix == QLatin1String("jpg") || imageSuffix == QLatin1String("jpeg")
            || imageSuffix == QLatin1String("webp"));
    if (imageQualityKnobAvailable) {
        const int start = aPlan.imageQuality >= 0 ? std::clamp(aPlan.imageQuality, 0, 100) : 75;
        imageQualityKnob.option = QStringLiteral("imageQuality");
        imageQualityKnob.best = start;
        // The ladder is indexed best -> worst, so it must never move UP from a
        // user-chosen quality below the normal floor (quality 2 degraded to 5
        // would make the file larger, breaking the monotone search).
        imageQualityKnob.worst = std::min(5, std::max(0, start - 1));
    }
    const bool bitrateMode = aPlan.bitrateMode;
    if (bitrateMode) {
        int startKbps = aPlan.config.bitrate / 1000;
        if (startKbps <= 0 && cap > 0) {
            // "Auto" plus a size cap: the cap and the duration ARE the rate the
            // user is asking for. 0.9 leaves room for the container and audio.
            const double seconds =
                double(aFrameCount) / double(aPlan.fps > 0 ? aPlan.fps : 24);
            if (seconds > 0.0) {
                startKbps = int(double(cap) * 8.0 / seconds / 1000.0 * 0.9);
            }
        }
        if (startKbps <= 0) startKbps = 1000;
        startKbps = std::clamp(startKbps, 32, 400000);
        bitrateKnob.best = startKbps;
        bitrateKnob.worst = std::max(16, startKbps / 32);
    } else if (imageQualityKnobAvailable) {
        namedQualityKnob = imageQualityKnob;
    } else if (!quality.option.isEmpty()) {
        // The plan already names the number the user chose (a quality bucket
        // or an Advanced override). The fit loop must START there: seeding the
        // table's own best silently RAISED a named 64-colour palette to 256
        // whenever the larger file happened to fit, and did the same to a named
        // CRF. A cap may degrade a setting, never improve it past the user.
        namedQualityKnob = quality;
        bool named = false;
        const int start = aPlan.config.encOptions.value(quality.option).toInt(&named);
        const int lo = std::min(quality.best, quality.worst);
        const int hi = std::max(quality.best, quality.worst);
        if (named && start >= lo && start <= hi) namedQualityKnob.best = start;
    }
    const ctrl::QualityControl* qualityKnob =
        bitrateMode ? &bitrateKnob
                    : (quality.option.isEmpty()
                           ? (imageQualityKnobAvailable ? &namedQualityKnob : nullptr)
                           : &namedQualityKnob);
    const int initialQualityValue = qualityKnob ? qualityKnob->best : -1;
    const int initialRequestDither = aRequest.gifDither;

    // No cap: one encode, no loop.
    qint64 smallest = 0; // smallest file seen (only used in the give-up message)

    // What one attempt puts in front of the encoder at a given scale: the output
    // size the file must have, and - written through aArt - the size the ART is
    // drawn at when the scale reduces detail instead of the output. An EMPTY aArt
    // means the frames reach the encoder untouched, at the size the file has.
    const auto attemptShape = [&](double aScale, QSize* aArt) {
        const QSize out = requiredSize
                              ? aPlan.size
                              : QSize(std::max(2, evenFloor(aPlan.size.width() * aScale)),
                                      std::max(2, evenFloor(aPlan.size.height() * aScale)));
        QSize art;
        if (aScale != 1.0 && (requiredSize || !aPlan.gifPath)) {
            art = requiredSize
                      ? QSize(std::max(2, evenFloor(aPlan.renderSize.width() * aScale)),
                              std::max(2, evenFloor(aPlan.renderSize.height() * aScale)))
                      : out;
        }
        if (aArt) *aArt = art;
        return out;
    };

    auto encodeOnce = [&](int aCrf, double aScale, int aStride, const QString& aWhat,
                          int aDither = -1) -> int {
        // The single choke point every attempt goes through, so one check here
        // covers the initial encode and both bisections.
        if (aShouldCancel && aShouldCancel()) {
            result.canceled = true;
            result.error = tr("canceled");
            return -1;
        }
        QSize artSize; // the size the art is drawn at, empty when it is not reduced
        const QSize attemptSize = attemptShape(aScale, &artSize);

        // The attempt reads its frames on demand. The stride is applied HERE,
        // once. It used to be applied in the caller as well, so asking for every
        // 2nd frame wrote every 4th and the stride in the log was not the stride
        // in the file.
        const int stride = std::max(1, aStride);
        FitAttempt attempt;
        attempt.frameCount = (aFrameCount + stride - 1) / stride;
        attempt.frameAt = [&, artSize, stride, requiredSize](int aIndex, QImage* aImage) -> bool {
            const int source = aIndex * stride;
            if (source < 0 || source >= aFrameCount) return false;
            QImage frame;
            if (!aFrameAt(source, &frame)) return false;
            if (frame.size() != aPlan.renderSize) {
                frame = frame.scaled(aPlan.renderSize, Qt::IgnoreAspectRatio,
                                     Qt::SmoothTransformation);
            }
            if (!artSize.isEmpty()) {
                // The GIF path fits each frame to the output size itself (pad or
                // crop, per the destination's rule); scaling it here would
                // distort the art instead. When the destination requires an
                // exact size the scale must not touch the output dimensions: the
                // art is rendered with less detail and placed back at the size
                // the platform demands, so the cap is paid for with softness
                // instead of shape.
                if (aPlan.gifPath && !requiredSize) {
                    *aImage = frame;
                    return true;
                }
                frame = frame.scaled(artSize, Qt::IgnoreAspectRatio, Qt::SmoothTransformation);
                if (requiredSize) {
                    frame = frame.scaled(aPlan.renderSize, Qt::IgnoreAspectRatio,
                                         Qt::SmoothTransformation);
                }
            }
            *aImage = frame;
            return true;
        };
        attempt.outputSize = attemptSize;
        attempt.artSize = artSize;
        attempt.stride = aStride;
        attempt.fps = effectiveFpsForStride(aPlan.config.fps > 0 ? aPlan.config.fps : aPlan.fps,
                                            aStride);
        attempt.qualityValue = aCrf;
        attempt.quality = qualityKnob;
        attempt.dither = aDither;
        attempt.phase = aWhat;

        if (aCleanup) aCleanup();

        qint64 bytes = 0;
        QString error;
        QString logNote;
        const bool wrote = aEncode(attempt, &bytes, &error, &logNote);
        ++result.attempts;

        QString step = QStringLiteral("%1: %2=%3 %4x%5 stride=%6 -> %7 bytes")
                           .arg(aWhat,
                                bitrateMode ? QStringLiteral("kbps") : QStringLiteral("crf"),
                                QString::number(aCrf))
                           .arg(attemptSize.width())
                           .arg(attemptSize.height())
                           .arg(aStride)
                           .arg(wrote ? (qlonglong)bytes : (qlonglong)-1);
        if (aDither >= 0) step += QStringLiteral(" dither=%1").arg(aDither);
        if (!artSize.isEmpty() && artSize != attemptSize) {
            step += QStringLiteral(" (art drawn at %1x%2)")
                        .arg(artSize.width())
                        .arg(artSize.height());
        }
        if (!logNote.isEmpty()) step += QLatin1Char(' ') + logNote;
        result.steps << step;
        if (aOnStep) aOnStep(step, result.attempts, kMaxAttempts);
        if (!wrote) {
            result.error = error.isEmpty() ? tr("The encoder failed.") : error;
            return -1;
        }
        // `bytes` is the file the caller gets; `smallest` is only for the
        // failure message (the last probe is not necessarily the smallest).
        result.bytes = bytes;
        result.finalSize = attemptSize;
        result.finalFrames = attempt.frameCount;
        result.finalStride = stride;
        result.finalFps = attempt.fps;
        if (smallest == 0 || bytes < smallest) smallest = bytes;
        return (int)std::min<qint64>(bytes, (qint64)INT_MAX);
    };

    if (cap <= 0) {
        if (encodeOnce(qualityKnob ? qualityKnob->best : -1, 1.0, 1, QStringLiteral("initial"))
            < 0) {
            return result;
        }
        result.finalQualityOption = qualityKnob ? qualityKnob->option : QString();
        result.finalQualityValue = qualityKnob ? qualityKnob->best : -1;
        result.ok = true;
        return result;
    }

    // ---- searching the degradation knobs -----------------------------------
    // Each knob trades bytes monotonically, so the least destructive setting
    // that fits can be SEARCHED for rather than guessed:
    //   quality: bytes fall as the knob rises
    //   scale:   bytes rise with area
    //   frames:  bytes fall as the stride rises
    // The search uses the bytes it MEASURED rather than a model of the curve:
    // the published "+-6 CRF halves/doubles the bitrate" rule measurably fails
    // at the extremes (CRF 24 -> 52 on VP9 gave ~3x here, not the ~25x), and a
    // version driven by it converged worse than a plain bisection. The domain is
    // the knob's own values, not percents, because two percents can encode the
    // identical setting and a search probe need not pay for the same setting
    // twice; the proof below is the one deliberate re-encode.
    double scale = 1.0;
    int stride = 1;
    int crf = qualityKnob ? qualityKnob->best : -1;

    // The search may leave room for the final proof plus retries: encoders are
    // not bit-reproducible on every backend once threaded, so the proof can
    // land a few percent over the cap the probe met.
    constexpr int kFinalProofAttempts = 3;

    int bytes = encodeOnce(crf, scale, stride, QStringLiteral("initial"));
    if (bytes < 0) return result;
    if (bytes <= cap) {
        result.ok = true;
        return result;
    }

    // `lastBytes` carries each probe's result out of the evaluator. -1 = error,
    // -2 = even the extreme end of the range does not fit.
    int lastBytes = bytes;

    // Searches [0,hi] for the SMALLEST setting whose encode fits, for a bytes()
    // that is NON-INCREASING over the range. `aBytesAtZero` is the size already
    // measured at setting 0; it must be over the cap. Knowing it is what lets
    // the first step interpolate instead of probing a midpoint. Pass 0 when the
    // knob has already been degraded by an earlier phase.
    auto searchSmallest = [&](qint64 aBytesAtZero, int hi, const std::function<int(int)>& eval) -> int {
        if (hi <= 0) return -2;
        if (eval(hi) < 0) return -1;
        if (lastBytes > cap) return -2;
        auto g = [&](qint64 aBytes) { return (double)(aBytes - cap); };
        int a = 0, b = hi; // invariant: f(a) > cap >= f(b)
        double ga = aBytesAtZero > 0 ? g(aBytesAtZero) : 0.0;
        double gb = g(lastBytes); // <= 0
        int keptLast = 0;         // which side was retained by the previous step
        int atEdge = 0;           // consecutive steps that only moved one unit
        while (b - a > 1) {
            // Reserve attempts for the winning re-encode and its back-off, so
            // the whole fit stays within kMaxAttempts (16), final proof included.
            if (result.attempts >= kMaxAttempts - kFinalProofAttempts) break;
            int m = -1;
            if (ga > 0.0) {
                const double frac = ga / (ga - gb);
                m = a + (int)std::llround((double)(b - a) * frac);
                // Clamp into the OPEN interval rather than falling back to its
                // midpoint. An interpolation that lands on `a` says the crossing
                // is immediately beside it, and a+1 is then the single most
                // informative probe there is.
                if (m <= a) { m = a + 1; ++atEdge; }
                else if (m >= b) { m = b - 1; ++atEdge; }
                else atEdge = 0;
            }
            if (m < 0 || atEdge >= 3) {
                m = a + (b - a) / 2;
                atEdge = 0;
            }
            if (eval(m) < 0) return -1;
            const double gm = g(lastBytes);
            if (gm <= 0) {
                b = m;
                gb = gm;
                // Illinois: b has now been moved twice in a row, so the endpoint
                // the interval is NOT shrinking from is a, and its weight is what
                // has to drop. Without this the search crawls into the fitting
                // side one step at a time on a convex curve.
                if (keptLast > 0) ga /= 2.0;
                keptLast = 1;
            } else {
                a = m;
                ga = gm;
                if (keptLast < 0) gb /= 2.0;
                keptLast = -1;
            }
        }
        return b;
    };

    for (const QString& phase : aTarget.degradeOrder) {
        if (result.ok || result.canceled) break;
        if (phase == QLatin1String("quality") && qualityKnob) {
            // The knob's OWN values, indexed from best (index 0, the largest
            // file) to worst. This used to bisect straight between best and
            // worst, which assumes the range RISES from best to worst: true for
            // CRF, false for WebP's quality and GIF's palette size. An index has
            // no direction, so that class of mistake is gone.
            const int best = qualityKnob->best;
            const int worst = qualityKnob->worst;
            const int n = bitrateMode ? 17 : std::abs(worst - best) + 1;
            auto valueAt = [&](int aIndex) {
                if (n <= 1) return best;
                if (!bitrateMode) return best + ((worst - best) * aIndex) / (n - 1);
                // Bitrate: geometric, best -> worst over the fixed ladder.
                const double t = double(aIndex) / double(n - 1);
                const double v =
                    double(best) * std::pow(double(worst) / double(best), t);
                return std::max(worst, int(std::lround(v)));
            };
            const qint64 atBest = (scale == 1.0 && stride == 1) ? bytes : 0;
            const int win = searchSmallest(
                atBest, n - 1,
                std::function<int(int)>([&](int idx) {
                    lastBytes = encodeOnce(valueAt(idx), scale, stride,
                                           QStringLiteral("quality"));
                    return lastBytes;
                }));
            if (win >= 0) {
                crf = valueAt(win);
                result.ok = true;
            } else if (win == -2) {
                // Even the worst quality is too big: KEEP the floor and let the
                // next phase build on it.
                crf = worst;
            }
        } else if (phase == QLatin1String("scale")) {
            // bytes RISE with the scale, so the search starts at the current
            // setting (100%) and walks DOWN to the destination's floor.
            const int floorPct = std::max(1, aTarget.minScalePct);
            QList<int> pcts; // pct 100 first, then strictly smaller settings
            QSize prevOut, prevArt;
            for (int pct = 100; pct >= floorPct; --pct) {
                QSize art;
                const QSize out = attemptShape((double)pct / 100.0, &art);
                if (!pcts.isEmpty() && out == prevOut && art == prevArt) continue;
                pcts.append(pct);
                prevOut = out;
                prevArt = art;
            }
            const qint64 bytesAtFullScale = scale == 1.0 ? lastBytes : 0;
            const int win = searchSmallest(
                bytesAtFullScale, (int)pcts.size() - 1,
                std::function<int(int)>([&](int idx) {
                    lastBytes = encodeOnce(crf, (double)pcts[idx] / 100.0, stride,
                                           QStringLiteral("scale"));
                    return lastBytes;
                }));
            if (win >= 0) {
                scale = (double)pcts[win] / 100.0;
                result.ok = true;
            } else if (win == -2) {
                scale = (double)floorPct / 100.0; // keep the floor, keep going
            }
        } else if (phase == QLatin1String("frames")) {
            if (aFrameCount < 2) continue;
            const qint64 atStrideOne = stride == 1 ? lastBytes : 0;
            const int win = searchSmallest(
                atStrideOne, aFrameCount - 1,
                std::function<int(int)>([&](int idx) {
                    const int st = idx + 1;
                    lastBytes = encodeOnce(crf, scale, st, QStringLiteral("frames"));
                    return lastBytes;
                }));
            if (win >= 0) {
                stride = win + 1;
                result.ok = true;
            } else if (win == -2) {
                stride = aFrameCount; // nothing left to drop
            }
        }
    }

    // A GIF's palette/noise trade is a quality dimension too. The cap can be met
    // by stabilising the dither (ordered) or by dropping it entirely before the
    // loop gives up, which is the same kind of real-encode decision as the other
    // phases. Ordered first: it is still a dither, and its fixed pattern
    // compresses better than error diffusion.
    int dither = -1;
    if (!result.ok && aPlan.gifPath && cap > 0) {
        for (int candidate : {2, 0}) {
            if (result.attempts >= kMaxAttempts - 1) break;
            lastBytes = encodeOnce(crf, scale, stride, QStringLiteral("dither"), candidate);
            if (lastBytes >= 0 && lastBytes <= cap) {
                dither = candidate;
                result.ok = true;
                break;
            }
        }
    }

    if (result.ok) {
        // The search leaves the LAST PROBE's file on disk, and the last probe is
        // not the setting the search decided on. A bisection stops as soon as
        // the interval closes, and the probe that closes it is usually the one
        // that did NOT fit — so the loop could report "fitted at 144x144,
        // 119199 bytes" while the file the user got was the 146x146 probe at
        // 120687 bytes, over the very cap the destination enforces. Re-encoding
        // the winner is what makes the file match the report.
        //
        // That proof is itself a real encode and can differ from the probe a few
        // percent on a threaded encoder. If it lands over the cap, step the least
        // destructive allowed lever down one notch and prove again; never accept
        // the over-cap file, and never fail a cap the next notch can meet.
        auto degradeOneNotch = [&]() -> bool {
            for (const QString& phase : aTarget.degradeOrder) {
                if (phase == QLatin1String("quality") && qualityKnob) {
                    const int best = qualityKnob->best;
                    const int worst = qualityKnob->worst;
                    if (crf == worst) continue;
                    const int span = std::abs(worst - best);
                    const int step = bitrateMode ? std::max(1, std::abs(crf) / 10)
                                                 : std::max(1, span / 10);
                    const int next = worst > best ? std::min(worst, crf + step)
                                                  : std::max(worst, crf - step);
                    if (next == crf) continue;
                    crf = next;
                    return true;
                }
                if (phase == QLatin1String("scale")) {
                    const int floorPct = std::max(1, aTarget.minScalePct);
                    QSize curArt;
                    const QSize curOut = attemptShape(scale, &curArt);
                    const int startPct = int(std::lround(scale * 100.0)) - 1;
                    for (int pct = startPct; pct >= floorPct; --pct) {
                        QSize art;
                        const QSize out = attemptShape(double(pct) / 100.0, &art);
                        if (out == curOut && art == curArt) continue;
                        scale = double(pct) / 100.0;
                        return true;
                    }
                    continue;
                }
                if (phase == QLatin1String("frames")) {
                    if (aFrameCount < 2) continue;
                    const int currentFrames = (aFrameCount + stride - 1) / stride;
                    for (int st = stride + 1; st <= aFrameCount; ++st) {
                        if ((aFrameCount + st - 1) / st < currentFrames) {
                            stride = st;
                            return true;
                        }
                    }
                    continue;
                }
            }
            if (aPlan.gifPath && dither > 0) {
                dither = 0;
                return true;
            }
            return false;
        };

        bool proved = false;
        for (int proof = 0; proof < kFinalProofAttempts && result.attempts < kMaxAttempts; ++proof) {
            const int finalBytes = encodeOnce(crf, scale, stride, QStringLiteral("final"), dither);
            if (finalBytes < 0) {
                result.ok = false;
                return result;
            }
            if (result.bytes <= cap) {
                proved = true;
                break;
            }
            if (proof + 1 < kFinalProofAttempts && result.attempts < kMaxAttempts
                && degradeOneNotch()) {
                continue;
            }
            result.ok = false;
            result.error = QStringLiteral("%1: the fitted setting wrote %2 bytes, over its %3 byte "
                                          "cap, when it was re-encoded.")
                               .arg(aTarget.label)
                               .arg((qlonglong)result.bytes)
                               .arg((qlonglong)cap);
            return result;
        }
        if (!proved) {
            // The attempt budget ended before a proof fit. Report the latest
            // file's actual size rather than accepting it without a proof.
            result.ok = false;
            if (result.error.isEmpty()) {
                result.error = QStringLiteral("%1: the fitted setting wrote %2 bytes, over its %3 byte "
                                              "cap, when it was re-encoded.")
                                   .arg(aTarget.label)
                                   .arg((qlonglong)result.bytes)
                                   .arg((qlonglong)cap);
            }
            return result;
        }
        result.finalQualityOption = qualityKnob ? qualityKnob->option : QString();
        result.finalQualityValue = qualityKnob ? crf : -1;
        QStringList changed;
        if (qualityKnob && crf != initialQualityValue) changed << QStringLiteral("quality");
        if (scale != 1.0) changed << QStringLiteral("scale");
        if (stride > 1) changed << QStringLiteral("frames");
        if (dither >= 0 && dither != initialRequestDither) changed << QStringLiteral("dither");
        result.levers = changed;
        result.steps << QStringLiteral("fit under the %1 byte cap in %2 attempts")
                            .arg((qlonglong)cap)
                            .arg(result.attempts);
        if (stride > 1) {
            // A stride over 1 means the frames phase won, and that phase is the
            // one knob that changes the animation itself. Its running time is
            // approximated by writing the survivors at fps/stride; integer fps
            // rounding and ceil(frameCount/stride) can still change it, so state
            // the actual delivered length rather than claiming it is the same.
            const int kept = (aFrameCount + stride - 1) / stride;
            const int plannedFps = aPlan.config.fps > 0 ? aPlan.config.fps : aPlan.fps;
            bool belowFloor = false;
            const int rate = effectiveFpsForStride(plannedFps, stride, &belowFloor);
            const double played = double(kept) / double(std::max(1, rate));
            const double planned = double(aFrameCount) / double(std::max(1, plannedFps));
            if (belowFloor) {
                result.steps << QStringLiteral(
                                    "fit kept every %1 frames: %2 of %3 frames at %4 fps, "
                                    "plays %5 s vs the plan's %6 s (the format's 1 fps floor)")
                                    .arg(stride)
                                    .arg(kept)
                                    .arg(aFrameCount)
                                    .arg(rate)
                                    .arg(played, 0, 'f', 3)
                                    .arg(planned, 0, 'f', 3);
            } else {
                result.steps << QStringLiteral(
                                    "fit kept every %1 frames: %2 of %3 frames at %4 fps, "
                                    "plays %5 s vs the plan's %6 s")
                                    .arg(stride)
                                    .arg(kept)
                                    .arg(aFrameCount)
                                    .arg(rate)
                                    .arg(played, 0, 'f', 3)
                                    .arg(planned, 0, 'f', 3);
            }
        }
        return result;
    }

    // A cancelled fit is not a failed fit: overwriting the reason here would
    // tell the user "even the smallest setting did not fit" about a job THEY
    // stopped.
    if (result.canceled) return result;
    const bool hasQualityLever = qualityKnob != nullptr || bitrateMode;
    const bool qualityAllowed =
        hasQualityLever && aTarget.degradeOrder.contains(QStringLiteral("quality"));
    const bool scaleAllowed = aTarget.degradeOrder.contains(QStringLiteral("scale"));
    const bool framesAllowed = aTarget.degradeOrder.contains(QStringLiteral("frames"));
    if (!qualityAllowed && !scaleAllowed && !framesAllowed) {
        result.error = QCoreApplication::translate(
                           "CapController",
                           "Could not fit under %1's %2 byte cap: %3 Enable Reduce resolution "
                           "or Drop frames, or turn off Fit under the limit.")
                           .arg(aTarget.label)
                           .arg((qlonglong)cap)
                           .arg(hasQualityLever
                                    ? QCoreApplication::translate(
                                          "CapController",
                                          "no fit lever is turned on.")
                                    : QCoreApplication::translate(
                                          "CapController",
                                          "this format has no quality setting."));
        return result;
    }
    result.error = QStringLiteral(
                       "could not fit under %1's %2 byte cap (best was %3 bytes at %4x%5). "
                       "Shorten the animation or simplify the art; the allowed quality, size "
                       "and frame levers are already at their floors.")
                       .arg(aTarget.label)
                       .arg((qlonglong)cap)
                       .arg((qlonglong)smallest)
                       .arg(result.finalSize.width())
                       .arg(result.finalSize.height());
    return result;
}

} // namespace exporting

// ---------------------------------------------------------------------------
// The compatibility entry point. The old UI and the existing fit tests call
// this; it plans, guards the frame count and writes through the same sinks the
// job uses, so the tests run the product code rather than a parallel writer.
// ---------------------------------------------------------------------------
using namespace exporting;

ctrl::FitResult exportWithFit(const ctrl::ExportTarget& aTarget,
                              const ctrl::ExportRequest& aRequest,
                              ctrl::QualityBucket aBucket, const QList<QImage>& aFrames,
                              const std::function<void(const QString&)>& aOnStep,
                              const std::function<bool()>& aShouldCancel) {
    ctrl::FitResult result;
    result.path = aRequest.outputPath;

    ctrl::ExportPlan plan = ctrl::planExport(aTarget, aRequest, aBucket);
    ctrl::ExportPlanner::applyEncoderControls(aRequest, &plan);
    if (!plan.ok()) {
        result.error = plan.error;
        return result;
    }

    // The plan is authoritative about WHICH frames to write. A caller that hands
    // over a different number would write something the plan never described —
    // and for a capped destination it could exceed the very limit this function
    // exists to enforce while the loop reported success. The one legitimate
    // difference is an fps conversion, which the caller can only describe by
    // setting sourceFps.
    const int expected =
        (plan.artifact == ctrl::ArtifactKind::Video && aRequest.sourceFps > 0)
            ? resampledFrameCount(plan.selection, aRequest.sourceFps, plan.fps)
            : plan.frames();
    if (aFrames.size() != expected) {
        result.error = QCoreApplication::translate(
                           "CapController", "frames: the plan selected %1, but %2 were supplied")
                           .arg(expected)
                           .arg(aFrames.size());
        return result;
    }

    // The margin colour: transparent while the plan keeps alpha (the artifact
    // has an alpha plane for the margin to live in); the viewport colour when
    // the plan resolved alpha OFF, so a padded opaque artifact shows the canvas
    // colour instead of black.
    const QColor marginFill = plan.alphaEnabled ? QColor() : aRequest.viewportBackground;

    // Files this loop wrote, so one attempt can clear the previous one. The old
    // writer tracked the same list; a sequence that drops frames in the last
    // phase would otherwise leave its predecessor's frames behind.
    QStringList written;

    const ctrl::ArtifactKind artifact = plan.artifact;
    const bool gifPath = plan.gifPath;

    auto encode = [&](const FitAttempt& aAttempt, qint64* aBytes, QString* aError,
                      QString* aLogNote) -> bool {
        SinkConfig sc;
        sc.spec.request = aRequest;
        sc.spec.output.path = aRequest.outputPath;
        sc.spec.output.imageStem = aRequest.imageStem;
        sc.spec.output.startNumber = 1;
        sc.spec.output.digits = 4;
        sc.plan = plan;
        // The attempt's sizes are the artifact's sizes: an exact-size row keeps
        // plan.size while the art shrinks, and a Max row shrinks both.
        sc.plan.size = aAttempt.outputSize;
        sc.plan.renderSize = aAttempt.artSize.isEmpty() ? plan.renderSize : aAttempt.artSize;
        sc.plan.fps = aAttempt.fps > 0 ? aAttempt.fps : plan.fps;
        sc.plan.config.width = aAttempt.outputSize.width();
        sc.plan.config.height = aAttempt.outputSize.height();
        sc.plan.config.fps = sc.plan.fps;
        sc.plan.config.fill = marginFill;
        sc.background = marginFill;
        sc.imageStem = aRequest.imageStem;
        if (sc.imageStem.isEmpty()) {
            sc.imageStem = QFileInfo(aRequest.outputPath).completeBaseName();
        }
        if (aAttempt.quality && aAttempt.qualityValue >= 0) {
            if (aAttempt.quality->option == QLatin1String("bitrate")) {
                // The synthetic knob of a bitrate export: the value IS the rate.
                // Writing it as an encoder option made every codec without a
                // quality knob (APNG, FFV1) refuse "unknown encoder option".
                sc.plan.config.bitrate = aAttempt.qualityValue * 1000;
            } else if (aAttempt.quality->option == QLatin1String("imageQuality")) {
                sc.spec.output.imageQuality = std::clamp(aAttempt.qualityValue, 0, 100);
            } else {
                sc.plan.config.encOptions.insert(aAttempt.quality->option,
                                                 QString::number(aAttempt.qualityValue));
            }
        }
        if (gifPath && aAttempt.quality && aAttempt.qualityValue > 0) {
            sc.gifMaxColours = std::clamp(aAttempt.qualityValue, 2, 256);
        }
        if (gifPath) sc.gifDither = aAttempt.dither;

        std::unique_ptr<IEncoderSink> sink;
        if (artifact == ctrl::ArtifactKind::Still) {
            sc.tempPath = aRequest.outputPath;
            sink.reset(new StillSink());
        } else if (artifact == ctrl::ArtifactKind::Sequence) {
            // A sequence's request names a FILE (the old form's save-dialog
            // promise); the frames go into that file's directory, named from
            // its stem. This is the same directory the direct writer uses, which
            // is what makes a fitted set and a plain set identically named.
            sc.tempPath = QFileInfo(aRequest.outputPath).absolutePath();
            sink.reset(new SequenceSink());
        } else if (gifPath) {
            sc.tempPath = aRequest.outputPath;
            sink.reset(new GifSink());
        } else {
            sc.tempPath = aRequest.outputPath;
            sink.reset(new VideoSink());
        }

        ExportError sinkError;
        auto sinkMessage = [&]() {
            QString message = sinkError.message;
            if (!sinkError.detail.isEmpty()) {
                if (!message.isEmpty()) message += QLatin1String(": ");
                message += sinkError.detail;
            }
            return message;
        };
        if (!sink->open(sc, &sinkError)) {
            if (aError) *aError = sinkMessage();
            return false;
        }
        for (int i = 0; i < aAttempt.frameCount; ++i) {
            QImage frame;
            if (!aAttempt.frameAt || !aAttempt.frameAt(i, &frame)) {
                if (aError) *aError = QCoreApplication::translate("CapController", "A captured frame could not be read back.");
                sink->abort();
                return false;
            }
            if (!sink->write(frame, &sinkError)) {
                if (aError) *aError = sinkMessage();
                sink->abort();
                return false;
            }
        }
        ExportResult media;
        if (!sink->finish(media, &sinkError)) {
            if (aError) *aError = sinkMessage();
            sink->abort();
            return false;
        }
        qint64 total = 0;
        for (const ExportFile& f : media.files) {
            total += f.bytes;
            written.append(f.path);
        }
        if (total <= 0) {
            if (aError) *aError = QCoreApplication::translate("CapController", "The encoder wrote no file.");
            return false;
        }
        *aBytes = total;
        if (aLogNote) *aLogNote = sink->logNote();
        return true;
    };

    auto cleanup = [&]() {
        for (const QString& path : written) QFile::remove(path);
        written.clear();
        // A failed video/gif attempt may have left a file the sink never
        // finished reporting; the naming convention covers the same path.
        if (artifact == ctrl::ArtifactKind::Video || artifact == ctrl::ArtifactKind::Still) {
            QFile::remove(aRequest.outputPath);
        }
    };

    auto frameAt = [&aFrames](int aIndex, QImage* aImage) -> bool {
        if (aIndex < 0 || aIndex >= aFrames.size() || !aImage) return false;
        *aImage = aFrames.at(aIndex);
        return true;
    };

    // The compatibility entry point reports the log line only; the count is the
    // job's own progress unit, added after this facade existed.
    CapController::StepFn step;
    if (aOnStep) {
        step = [&aOnStep](const QString& aStep, int, int) { aOnStep(aStep); };
    }
    return CapController::run(aTarget, plan, aRequest, int(aFrames.size()), frameAt, encode, step,
                              aShouldCancel, cleanup);
}

} // namespace ctrl
