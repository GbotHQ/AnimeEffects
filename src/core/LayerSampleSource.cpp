#include "core/LayerSampleSource.h"
#include <QByteArray>
#include <QSet>
#include "core/VirtualTexture.h"
#include "gl/Texture.h"

namespace core {

namespace {

/// What has already been refused, so a per-frame draw logs one line and not one a frame
/// (`<layer>\x1f<reason>`).
QSet<QByteArray>& loggedRefusals() {
    static QSet<QByteArray> sLogged;
    return sLogged;
}

} // namespace

const char* LayerSampleSource::reasonText() const {
    switch (reason) {
    case Reason_Ok:
        return "ok";
    case Reason_NoImageKey:
        return "no image key";
    case Reason_EmptyTexture:
        return "its full chain has no GL texture (the upload failed)";
    case Reason_PagedNotBindable:
        return "its page stack has no coarse chain or no page table";
    }
    return "unknown";
}

LayerSampleSource layerSampleSource(const gl::Texture* aFullTexture, const VirtualTexture* aPaged) {
    LayerSampleSource source;
    // THE PAGED RESOURCE IS ASKED FIRST: while one exists the full chain has been released, so
    // areaTexture() is null and there is nothing else that could stand in for unit 0.
    if (aPaged) {
        source.paged = aPaged;
        if (!aPaged->isBindable()) {
            source.reason = LayerSampleSource::Reason_PagedNotBindable;
            return source;
        }
        source.id = aPaged->coarseTexture().id();
        source.reason = LayerSampleSource::Reason_Ok;
        return source;
    }
    if (!aFullTexture) {
        source.reason = LayerSampleSource::Reason_NoImageKey;
        return source;
    }
    source.id = aFullTexture->id();
    source.reason = source.id != 0 ? LayerSampleSource::Reason_Ok
                                   : LayerSampleSource::Reason_EmptyTexture;
    return source;
}

void logLayerSampleRefusal(const QString& aLayerName, const LayerSampleSource& aSource) {
    // The two silent reasons are a normal state - a folder or a node with no image - and a draw
    // that had nothing to draw is not a fault.
    if (aSource.reason != LayerSampleSource::Reason_EmptyTexture
        && aSource.reason != LayerSampleSource::Reason_PagedNotBindable)
        return;
    const QByteArray key = aLayerName.toUtf8() + '\x1f' + aSource.reasonText();
    if (loggedRefusals().contains(key))
        return;
    loggedRefusals().insert(key);
    qWarning("layer \"%s\" is not drawn: %s", qPrintable(aLayerName), aSource.reasonText());
}

void logMaskSampleRefusal(const QString& aLayerName, bool aPaged) {
    const QByteArray key =
        aLayerName.toUtf8() + '\x1f' + (aPaged ? "matte paged" : "matte full");
    if (loggedRefusals().contains(key))
        return;
    loggedRefusals().insert(key);
    qWarning(
        "layer \"%s\" is not drawn: its matte's %s has no GL texture",
        qPrintable(aLayerName), aPaged ? "page stack (no coarse chain or no page table)" : "full chain"
    );
}

} // namespace core
