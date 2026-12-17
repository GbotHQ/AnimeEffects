#include <fstream>
#include <QByteArray>
#include <QBuffer>
#include <QDataStream>
#include <QImage>
#include <QFileInfo>
#include "core/FormatVersion.h"
#include "core/Serializer.h"
#include "ctrl/ProjectSaver.h"

namespace ctrl {

ProjectSaver::ProjectSaver(): mLog() {}

bool ProjectSaver::save(
    const QString& aFilePath, const core::Project& aProject, const QImage& aThumbnail
) {
    std::ofstream file(aFilePath.toLocal8Bit(), std::ios::out | std::ios::binary);

    if (file.fail()) {
        mLog = QStringLiteral("Unable to save the project.");
        return false;
    }

    util::StreamWriter out(file);

    if (!writeHeader(out)) {
        mLog = QStringLiteral("Failed to write header.");
        return false;
    }

    if (!writeGlobalBlock(out, aProject)) {
        mLog = QStringLiteral("Failed to write global block.");
        return false;
    }

    if (!writeAudioBlock(out, aProject)) {
        mLog = QStringLiteral("Failed to write audio block.");
        return false;
    }

    if (!writeThumbnailBlock(out, aThumbnail)) {
        mLog = QStringLiteral("Failed to write thumbnail block.");
        return false;
    }

    core::Serializer serializer(out);

    if (!aProject.resourceHolder().serialize(serializer)) {
        mLog = QStringLiteral("Failed to write resources block.");
        return false;
    }

    // write object tree
    if (!aProject.objectTree().serialize(serializer)) {
        mLog = QStringLiteral("Failed to write object tree block.");
        return false;
    }

    mLog = QStringLiteral("Success.");
    return true;
}

bool ProjectSaver::writeHeader(util::StreamWriter& aOut) {
    static const std::array<uint8, 6> kSignature{'A', 'N', 'I', 'M', 'F', 'X'};
    static const std::array<uint8, 2> kEndian{0xff, 0x00};
    static const uint32 kMajorVersion = AE_PROJECT_FORMAT_MAJOR_VERSION;
    static const uint32 kMinorVersion = AE_PROJECT_FORMAT_MINOR_VERSION;
    static const int kReserveSize = 16;

    // signature
    aOut.write(kSignature);
    // endian (little)
    aOut.write(kEndian);
    // major version
    aOut.write(kMajorVersion);
    // minor version
    aOut.write(kMinorVersion);
    // reserved
    aOut.writeZero(kReserveSize);

    return !aOut.isFailed();
}

bool ProjectSaver::writeGlobalBlock(util::StreamWriter& aOut, const core::Project& aProject) {
    static const std::array<sint8, 4> kSignature{'G', 'L', 'B', 'L'};
    static const uint32 kBlockLength = 64;
    // The reserve's first 4 bytes carry the frame range start (0 in every
    // format <= 0.10, where the whole region was zero-filled), then the
    // viewport background override (a presence byte and an ARGB word, zero for
    // an unset override in any format <= 0.11); the rest stays reserved. The
    // frame range end sits in the historical "max frame" slot.
    static const int kReserveSize = 47;

    const QSize imageSize = aProject.attribute().imageSize();
    const util::Range frameRange = aProject.attribute().frameRange();
    const int fps = aProject.attribute().fps();
    const bool loop = aProject.attribute().loop();
    const bool hasViewportBackground = aProject.attribute().hasViewportBackground();
    const QColor viewportBackground = aProject.attribute().viewportBackground();
    XC_ASSERT(frameRange.min() <= frameRange.max()); // negative ranges are valid
    XC_ASSERT(fps > 0);

    // block signature
    aOut.write(kSignature);
    // block length
    aOut.write(kBlockLength);

    // width
    aOut.write((uint32)imageSize.width());
    // height
    aOut.write((uint32)imageSize.height());
    // frame range end (the historical "max frame" slot)
    aOut.write((uint32)frameRange.max());
    // fps
    aOut.write((uint32)fps);
    // loop
    aOut.write((uint8)loop);

    // reserved: frame range start, then the viewport background override
    // (presence byte + ARGB word), the rest zero
    aOut.write((uint32)frameRange.min());
    aOut.write((uint8)hasViewportBackground);
    aOut.write((uint32)(hasViewportBackground ? viewportBackground.rgba() : 0u));
    aOut.writeZero(kReserveSize - 4 - 1 - 4);

    return !aOut.isFailed();
}

bool ProjectSaver::writeAudioBlock(util::StreamWriter& aOut, const core::Project& aProject) {
    static const std::array<sint8, 4> kSignature{'A', 'U', 'D', 'I'};

    // The payload is a QDataStream document: a count and, per track, the name,
    // the file, the two switches, the volume and the frame span. QDataStream's
    // version is PINNED: a default-constructed stream uses Qt's current version,
    // and a later Qt could then write a payload this reader cannot parse.
    QByteArray payload;
    {
        QDataStream out(&payload, QIODevice::WriteOnly);
        out.setVersion(QDataStream::Qt_6_0);
        out.setByteOrder(QDataStream::LittleEndian);
        const std::vector<audioConfig>* conf = aProject.pConf;
        const quint32 count = conf ? quint32(conf->size()) : 0;
        out << count;
        if (conf) {
            for (const audioConfig& track : *conf) {
                out << track.audioName
                    << track.audioPath.absoluteFilePath()
                    << quint8(track.playbackEnable ? 1 : 0)
                    << quint8(track.exportEnable ? 1 : 0)
                    << qint32(track.volume)
                    << qint32(track.startFrame)
                    << qint32(track.endFrame);
            }
        }
        if (out.status() != QDataStream::Ok) return false;
    }

    aOut.write(kSignature);
    aOut.write((uint32)payload.size());
    XCMemBlock block(reinterpret_cast<uint8*>(payload.data()), size_t(payload.size()));
    aOut.writeBytes(block, 1);
    return !aOut.isFailed();
}

bool ProjectSaver::writeThumbnailBlock(util::StreamWriter& aOut, const QImage& aThumbnail) {
    static const std::array<sint8, 4> kSignature{'T', 'H', 'M', 'B'};
    constexpr uint32 kFormatNone = 0;
    constexpr uint32 kFormatPng = 1;
    constexpr uint32 kPayloadHeaderBytes = 12; // format, width, height

    // Encode BEFORE writing the length so a writer failure simply records
    // "no thumbnail" instead of leaving a truncated block in the stream.
    QByteArray png;
    uint32 format = kFormatNone;
    uint32 width = 0;
    uint32 height = 0;
    if (!aThumbnail.isNull() && aThumbnail.width() > 0 && aThumbnail.height() > 0) {
        QBuffer buffer(&png);
        if (buffer.open(QIODevice::WriteOnly)
            && aThumbnail.save(&buffer, "PNG") && !png.isEmpty()) {
            format = kFormatPng;
            width = uint32(aThumbnail.width());
            height = uint32(aThumbnail.height());
        } else {
            png.clear();
        }
    }

    const uint32 length = kPayloadHeaderBytes + uint32(png.size());
    aOut.write(kSignature);
    aOut.write(length);
    aOut.write(format);
    aOut.write(width);
    aOut.write(height);
    if (!png.isEmpty()) {
        XCMemBlock block(reinterpret_cast<uint8*>(png.data()), size_t(png.size()));
        aOut.writeBytes(block, 1);
    }
    return !aOut.isFailed();
}

} // namespace ctrl
