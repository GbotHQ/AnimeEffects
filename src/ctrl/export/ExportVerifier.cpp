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
    // YUV planar formats round an odd request up to the next even dimension, so
    // a plan of 321x241 is honestly written as 322x242. One pixel is the whole
    // allowed difference; anything else is a different image.
    return std::abs(aMeasured.width() - aExpected.width()) <= 1 &&
           std::abs(aMeasured.height() - aExpected.height()) <= 1;
}

QString formatFamily(const QString& aSuffix) {
    const QString s = aSuffix.toLower();
    if (s == QLatin1String("jpg") || s == QLatin1String("jpeg")) return QStringLiteral("jpeg");
    return s;
}

bool verifyImageContainer(const media::ImageProbe& aImage, const VerifyExpectation& aExpected,
                          ExportError* aError) {
    if (!sizeMatches(aImage.size, aExpected.size)) {
        if (aError) {
            *aError = ExportError{
                ExportError::VerifyFailed,
                Messages::tr("The finished image has the wrong size."),
                Messages::tr("The file is %1x%2; %3x%4 was planned.")
                    .arg(aImage.size.width())
                    .arg(aImage.size.height())
                    .arg(aExpected.size.width())
                    .arg(aExpected.size.height())};
        }
        return false;
    }
    // GIF (and some animated-image encoders) fold identical consecutive frames
    // into one image descriptor with a longer delay. Fewer image frames than
    // planned is valid when the timing is preserved; more frames than planned
    // never is.
    if (aExpected.outputFrames > 0 && aImage.frames > 0
        && aImage.frames > aExpected.outputFrames) {
        if (aError) {
            *aError = ExportError{
                ExportError::VerifyFailed,
                Messages::tr("The finished animation has the wrong frame count."),
                Messages::tr("The file has %1 frames; %2 were planned.")
                    .arg(aImage.frames)
                    .arg(aExpected.outputFrames)};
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
            if (!sizeMatches(probe.size, aExpected.size)) {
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
        if (!sizeMatches(probe.size, aExpected.size)) {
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

    // WebP is an image container, and libav's WebP demuxer can open a file
    // whose ANMF frame payload is corrupt (it only reads the RIFF envelope).
    // Validate the container with the image probe before any video probe can
    // accept the file on the strength of its header alone.
    const QString expectedContainer = aExpected.container.toLower();
    if (expectedContainer == QLatin1String("webp")) {
        const media::ImageProbe image = media::probeImage(aTempPath);
        if (!image.ok) {
            if (aError) {
                *aError = ExportError{ExportError::VerifyFailed,
                                      Messages::tr("The finished image could not be read back."),
                                      image.error};
            }
            return false;
        }
        if (!verifyImageContainer(image, aExpected, aError)) return false;
        if (aExpected.hasAudio) {
            if (aError) {
                *aError = ExportError{
                    ExportError::VerifyFailed,
                    Messages::tr("The finished image cannot carry the soundtrack it was planned with."),
                    QStringLiteral("webp")};
            }
            return false;
        }
        return true;
    }

    // Video and GIF: the container must reopen with a readable video stream.
    const media::VideoProbe probe = media::probeVideo(aTempPath);
    if (!probe.ok) {
        // APNG and GIF are image containers: libav may read only the first
        // still (or refuse the animation), so a failed video probe is not
        // evidence that the file is broken. Fall back to the image reader and
        // check the facts an image container can answer. Stream and duration
        // facts are not measurable here and are not claimed.
        const QString container = expectedContainer;
        const bool imageContainer = container == QLatin1String("apng")
                                    || container == QLatin1String("gif");
        if (imageContainer) {
            const media::ImageProbe image = media::probeImage(aTempPath);
            if (image.ok) {
                if (!verifyImageContainer(image, aExpected, aError)) return false;
                if (aExpected.hasAudio) {
                    if (aError) {
                        *aError = ExportError{
                            ExportError::VerifyFailed,
                            Messages::tr("The finished file cannot carry the soundtrack it was planned with."),
                            container};
                    }
                    return false;
                }
                return true;
            }
        }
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
    {
        const QString container = aExpected.container.toLower();
        const bool framesMayFold = container == QLatin1String("gif")
                                   || container == QLatin1String("webp")
                                   || container == QLatin1String("apng");
        if (aExpected.outputFrames > 0 && probe.videoFrames > 0
            && (framesMayFold ? probe.videoFrames > aExpected.outputFrames
                              : probe.videoFrames != aExpected.outputFrames)) {
            if (aError) {
                *aError = ExportError{
                    ExportError::VerifyFailed,
                    Messages::tr("The finished animation has the wrong frame count."),
                    Messages::tr("The file has %1 frames; %2 were planned.")
                        .arg(probe.videoFrames)
                        .arg(aExpected.outputFrames)};
            }
            return false;
        }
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
