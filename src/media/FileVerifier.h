#ifndef ANIMEEFFECTS_SRC_MEDIA_FILEVERIFIER_H
#define ANIMEEFFECTS_SRC_MEDIA_FILEVERIFIER_H

#include <QSize>
#include <QString>

// Structural inspection of a written artifact. The exporter reports success
// only after this has reopened the file: "the path exists" is a fact about the
// filesystem, not about the artifact.
//
// GL-free and QCoreApplication-free, like the rest of media/.
namespace media {

struct VideoProbe {
    bool ok = false;
    int width = 0;
    int height = 0;
    int videoStreams = 0;
    // Video packets/frames the demuxer reports; 0 = not measurable.
    int videoFrames = 0;
    int audioStreams = 0;
    // Negative when the container does not answer. A caller must treat that as
    // "not measurable", never as zero.
    double durationSeconds = -1.0;
    QString codec;
    QString error;
};

VideoProbe probeVideo(const QString& aPath);

struct ImageProbe {
    bool ok = false;
    QSize size;
    QString format; // "png", "jpeg", ...
    // Frame count when the reader can state it; 0 = unknown / not measurable.
    int frames = 0;
    QString error;
};

ImageProbe probeImage(const QString& aPath);

} // namespace media

#endif // ANIMEEFFECTS_SRC_MEDIA_FILEVERIFIER_H
