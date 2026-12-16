#include "ctrl/export/ExportVerifier.h"

#include <QCoreApplication>
#include <QFileInfo>

#include <cmath>

#include "media/FileVerifier.h"

namespace ctrl {
namespace exporting {
namespace {

// The verifier is a free function, so the context has to be declared on a
// type: lupdate files a message under the class (or namespace) that ENCLOSES
// the call site, and a free helper that forwards a runtime string would leave
// the literal filed under the namespace and the lookup asking "ExportVerifier".
struct Messages {
    Q_DECLARE_TR_FUNCTIONS(ExportVerifier)
};

bool sizeMatches(const QSize& aMeasured, const QSize& aExpected) {
    // Only video may differ by one pixel: a YUV encoder can round an odd
    // request to the next even dimension. A still or sequence frame is written
    // by Qt's image writers at exactly the size the plan named (and the plan
    // already floors an odd request), so an exact mismatch there is a bug and
    // must not be accepted.
    return std::abs(aMeasured.width() - aExpected.width()) <= 1 &&
           std::abs(aMeasured.height() - aExpected.height()) <= 1;
}

QString formatFamily(const QString& aSuffix) {
    const QString s = aSuffix.toLower();
    if (s == QLatin1String("jpg") || s == QLatin1String("jpeg")) return QStringLiteral("jpeg");
    return s;
}

// The animated-image containers are verified from their own chunk structure:
// loop field, per-frame timing/delays, frame count, dimensions and geometry.
// A folded duplicate frame is allowed only when its longer delay still adds up
// to the planned number of frame frameSlots; timing is never waived.
bool verifyAnimatedContainer(const QString& aPath, const QString& aContainer,
                             const VerifyExpectation& aExpected, ExportError* aError) {
    const media::AnimationProbe anim = media::probeAnimation(aPath);
    if (!anim.ok || anim.format != aContainer) {
        if (aError) {
            *aError = ExportError{ExportError::VerifyFailed,
                                  Messages::tr("The finished animation could not be read back."),
                                  anim.error.isEmpty() ? aContainer : anim.error};
        }
        return false;
    }
    if (anim.size != aExpected.size) {
        if (aError) {
            *aError = ExportError{
                ExportError::VerifyFailed,
                Messages::tr("The finished animation has the wrong size."),
                Messages::tr("The file is %1x%2; %3x%4 was planned.")
                    .arg(anim.size.width())
                    .arg(anim.size.height())
                    .arg(aExpected.size.width())
                    .arg(aExpected.size.height())};
        }
        return false;
    }
    const int expectedFrames = aExpected.outputFrames;
    if (expectedFrames > 0 && anim.frames > expectedFrames) {
        if (aError) {
            *aError = ExportError{
                ExportError::VerifyFailed,
                Messages::tr("The finished animation has the wrong frame count."),
                Messages::tr("The file has %1 frames; %2 were planned.")
                    .arg(anim.frames)
                    .arg(expectedFrames)};
        }
        return false;
    }
    if (expectedFrames > 0 && aExpected.fps > 0) {
        const double frameMs = 1000.0 / double(aExpected.fps);
        int frameSlots = 0;
        for (int i = 0; i < anim.frameDurationsMs.size(); ++i) {
            const double ms = anim.frameDurationsMs.at(i);
            if (ms <= 0.0) {
                if (aError) {
                    *aError = ExportError{
                        ExportError::VerifyFailed,
                        Messages::tr("The finished animation has a zero-length frame."),
                        Messages::tr("Frame %1 lasts %2 ms.").arg(i).arg(ms, 0, 'f', 2)};
                }
                return false;
            }
            if (aContainer == QLatin1String("gif")) {
                const int expectedCs =
                    std::max(1, int(std::lround(100.0 / double(aExpected.fps))));
                const int cs = int(std::lround(ms / 10.0));
                if (cs <= 0 || cs % expectedCs != 0) {
                    if (aError) {
                        *aError = ExportError{
                            ExportError::VerifyFailed,
                            Messages::tr("The finished GIF frame timing is wrong."),
                            Messages::tr("Frame %1 lasts %2 cs; %3 cs was planned.")
                                .arg(i)
                                .arg(cs)
                                .arg(expectedCs)};
                    }
                    return false;
                }
                frameSlots += cs / expectedCs;
            } else {
                const double k = ms / frameMs;
                const int slot = std::max(1, int(std::lround(k)));
                // Container timing is stored in whole/rational units: one
                // millisecond for WebP, a rational for APNG. A folded frame is
                // an integer multiple of the planned frame duration.
                if (std::abs(k - double(slot)) > 0.08) {
                    if (aError) {
                        *aError = ExportError{
                            ExportError::VerifyFailed,
                            Messages::tr("The finished animation frame timing is wrong."),
                            Messages::tr("Frame %1 lasts %2 ms; %3 ms was planned.")
                                .arg(i)
                                .arg(ms, 0, 'f', 2)
                                .arg(frameMs, 0, 'f', 2)};
                    }
                    return false;
                }
                frameSlots += slot;
            }
        }
        if (frameSlots != expectedFrames) {
            if (aError) {
                *aError = ExportError{
                    ExportError::VerifyFailed,
                    Messages::tr("The finished animation has the wrong timing."),
                    Messages::tr("Its frame delays cover %1 planned frames; %2 were planned.")
                        .arg(frameSlots)
                        .arg(expectedFrames)};
            }
            return false;
        }
    }
    int expectedLoop = aExpected.loopCount;
    if ((aContainer == QLatin1String("apng") || aContainer == QLatin1String("webp"))
        && expectedLoop < 0) {
        expectedLoop = 1; // the container's own "play once" field
    }
    if (anim.loopCount != expectedLoop) {
        if (aError) {
            *aError = ExportError{
                ExportError::VerifyFailed,
                Messages::tr("The finished animation has the wrong loop count."),
                Messages::tr("The file stores %1; %2 was planned.")
                    .arg(anim.loopCount)
                    .arg(expectedLoop)};
        }
        return false;
    }
    const media::VideoProbe mediaProbe = media::probeVideo(aPath);
    if (mediaProbe.ok && mediaProbe.audioStreams > 0) {
        if (aError) {
            *aError = ExportError{
                ExportError::VerifyFailed,
                Messages::tr("The finished animation carries a soundtrack it cannot use."),
                QStringLiteral("%1 audio stream(s)").arg(mediaProbe.audioStreams)};
        }
        return false;
    }
    return true;
}
} // namespace

bool verifyArtifact(const QString& aTempPath, const VerifyExpectation& aExpected,
                    ExportError* aError) {
    if (aTempPath.isEmpty()) {
        if (aError) {
            *aError = ExportError{ExportError::VerifyFailed, Messages::tr("No file was produced."),
                                  QString()};
        }
        return false;
    }

    if (aExpected.artifact == ctrl::ArtifactKind::Sequence) {
        if (aExpected.produced.isEmpty()) {
            if (aError) {
                *aError = ExportError{ExportError::VerifyFailed, Messages::tr("No frames were produced."),
                                      aTempPath};
            }
            return false;
        }
        if (aExpected.outputFrames > 0 && aExpected.produced.size() != aExpected.outputFrames) {
            if (aError) {
                *aError = ExportError{
                    ExportError::VerifyFailed,
                    Messages::tr("The frame sequence is incomplete."),
                    Messages::tr("%1 frames were written, %2 were planned.")
                        .arg(aExpected.produced.size())
                        .arg(aExpected.outputFrames)};
            }
            return false;
        }
        const QString wantedFormat = formatFamily(aExpected.imageSuffix);
        for (const ExportFile& file : aExpected.produced) {
            const media::ImageProbe probe = media::probeImage(file.path);
            if (!probe.ok) {
                if (aError) {
                    *aError = ExportError{ExportError::VerifyFailed,
                                          Messages::tr("A frame of the sequence could not be read."),
                                          file.path + QLatin1String(": ") + probe.error};
                }
                return false;
            }
            if (probe.size != aExpected.size) {
                if (aError) {
                    *aError = ExportError{
                        ExportError::VerifyFailed,
                        Messages::tr("A frame of the sequence has the wrong size."),
                        Messages::tr("%1 is %2x%3; %4x%5 was planned.")
                            .arg(QFileInfo(file.path).fileName())
                            .arg(probe.size.width())
                            .arg(probe.size.height())
                            .arg(aExpected.size.width())
                            .arg(aExpected.size.height())};
                }
                return false;
            }
            if (!wantedFormat.isEmpty() && !probe.format.isEmpty() &&
                probe.format != wantedFormat) {
                if (aError) {
                    *aError = ExportError{ExportError::VerifyFailed,
                                          Messages::tr("A frame of the sequence is not the planned format."),
                                          Messages::tr("%1 is %2; %3 was planned.")
                                              .arg(QFileInfo(file.path).fileName(), probe.format,
                                                   wantedFormat)};
                }
                return false;
            }
        }
        return true;
    }

    if (aExpected.artifact == ctrl::ArtifactKind::Still) {
        const media::ImageProbe probe = media::probeImage(aTempPath);
        if (!probe.ok) {
            if (aError) {
                *aError = ExportError{ExportError::VerifyFailed,
                                      Messages::tr("The image could not be read back."),
                                      probe.error};
            }
            return false;
        }
        if (probe.size != aExpected.size) {
            if (aError) {
                *aError = ExportError{
                    ExportError::VerifyFailed,
                    Messages::tr("The image has the wrong size."),
                    Messages::tr("The file is %1x%2; %3x%4 was planned.")
                        .arg(probe.size.width())
                        .arg(probe.size.height())
                        .arg(aExpected.size.width())
                        .arg(aExpected.size.height())};
            }
            return false;
        }
        const QString wantedFormat = formatFamily(aExpected.imageSuffix);
        if (!wantedFormat.isEmpty() && !probe.format.isEmpty() && probe.format != wantedFormat) {
            if (aError) {
                *aError = ExportError{ExportError::VerifyFailed,
                                      Messages::tr("The image is not the planned format."),
                                      Messages::tr("The file is %1; %2 was planned.")
                                          .arg(probe.format, wantedFormat)};
            }
            return false;
        }
        return true;
    }

    // GIF, APNG and animated WebP are image containers with their own chunk
    // structure: validate loop, timing and geometry from that structure rather
    // than trusting a demuxer that may read only the first frame.
    const QString expectedContainer = aExpected.container.toLower();
    if (expectedContainer == QLatin1String("webp")
        || expectedContainer == QLatin1String("apng")
        || expectedContainer == QLatin1String("gif")) {
        return verifyAnimatedContainer(aTempPath, expectedContainer, aExpected, aError);
    }

    // Video: the container must reopen with a readable video stream.
    const media::VideoProbe probe = media::probeVideo(aTempPath);
    if (!probe.ok) {
        if (aError) {
            *aError = ExportError{ExportError::VerifyFailed,
                                  Messages::tr("The finished file could not be read back."), probe.error};
        }
        return false;
    }
    if (!sizeMatches(QSize(probe.width, probe.height), aExpected.size)) {
        if (aError) {
            *aError = ExportError{
                ExportError::VerifyFailed,
                Messages::tr("The finished file has the wrong video size."),
                Messages::tr("The file is %1x%2; %3x%4 was planned.")
                    .arg(probe.width)
                    .arg(probe.height)
                    .arg(aExpected.size.width())
                    .arg(aExpected.size.height())};
        }
        return false;
    }
    if (aExpected.outputFrames > 0 && probe.videoFrames > 0
        && probe.videoFrames != aExpected.outputFrames) {
        if (aError) {
            *aError = ExportError{
                ExportError::VerifyFailed,
                Messages::tr("The finished video has the wrong frame count."),
                Messages::tr("The file has %1 frames; %2 were planned.")
                    .arg(probe.videoFrames)
                    .arg(aExpected.outputFrames)};
        }
        return false;
    }
    if (aExpected.hasAudio && probe.audioStreams <= 0) {
        if (aError) {
            *aError = ExportError{ExportError::VerifyFailed,
                                  Messages::tr("The soundtrack is missing from the finished file."),
                                  QStringLiteral("no audio stream in ") + aTempPath};
        }
        return false;
    }
    if (!aExpected.hasAudio && probe.audioStreams > 0) {
        if (aError) {
            *aError = ExportError{ExportError::VerifyFailed,
                                  Messages::tr("The finished file carries a soundtrack it should not."),
                                  QStringLiteral("%1 audio stream(s)").arg(probe.audioStreams)};
        }
        return false;
    }
    // A duration check is best-effort: some containers do not report one. The
    // tolerance is a frame and a half at the export rate, plus the encoder's
    // own rounding; a file that plays for the wrong number of SECONDS is the
    // failure this catches, not a one-sample discrepancy.
    if (aExpected.durationSeconds > 0.0 && probe.durationSeconds > 0.0) {
        const double tolerance = std::max(0.25, 1.5 / std::max(1, aExpected.fps));
        if (std::abs(probe.durationSeconds - aExpected.durationSeconds) > tolerance) {
            if (aError) {
                *aError = ExportError{
                    ExportError::VerifyFailed,
                    Messages::tr("The finished file is the wrong length."),
                    Messages::tr("The file lasts %1 s; %2 s was planned.")
                        .arg(probe.durationSeconds, 0, 'f', 3)
                        .arg(aExpected.durationSeconds, 0, 'f', 3)};
            }
            return false;
        }
    }
    return true;
}

} // namespace exporting
} // namespace ctrl
