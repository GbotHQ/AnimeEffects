#ifndef CORE_LAYERSAMPLESOURCE_H
#define CORE_LAYERSAMPLESOURCE_H

#include <QString>
#include <QtOpenGL/QtOpenGL>

namespace gl {
class Texture;
} // namespace gl

namespace core {

class VirtualTexture;

/// THE LAYER DRAW'S SAMPLED SOURCE, decided in one place: the texture unit 0 binding, or the
/// reason there must be no draw at all.
///
/// A layer draw samples one image, either as a full mipmapped chain (unit 0) or as a page stack
/// whose coarse chain is unit 0. Both can be ABSENT while the node still has an image key: a
/// texture whose upload failed keeps no GL name (gl::Texture::create verifies level 0 and drops
/// the name when it is missing), and a page stack that lost its coarse chain or its page table
/// has nothing to bind. Binding nothing is not a colour - a sampler naming texture 0 is
/// incomplete in a core profile, and a driver that resolves it through its own blit or upload
/// path can fault on the null descriptor (see gl/Audit.h for the measured fault). So the answer
/// is a value here, and renderLayer/renderClipper skip the draw when it is not drawable.
struct LayerSampleSource {
    enum Reason {
        /// an image key with a full chain (unit 0 = `id`)
        Reason_Ok,
        /// no area image key at all: a folder or a node with no image. Nothing to draw, and
        /// nothing wrong - this is silent.
        Reason_NoImageKey,
        /// an image key with neither a full chain nor a page stack: nothing to draw, silent.
        Reason_NoTexture,
        /// the full chain exists but has no GL name: its upload failed. NOT silent.
        Reason_EmptyTexture,
        /// the page stack has no coarse chain or no page table. NOT silent.
        Reason_PagedNotBindable,
    };

    GLuint id = 0;
    /// The page stack that also sets the VIRTUAL_TEXTURE shader variation; null on the full path.
    const VirtualTexture* paged = nullptr;
    Reason reason = Reason_NoImageKey;

    bool drawable() const { return id != 0; }
    const char* reasonText() const;
};

/// `aFullTexture` is TimeKeyExpans::areaTexture() - null while the resource is paged - and
/// `aPaged` is TimeKeyExpans::areaVirtualTexture().
LayerSampleSource layerSampleSource(const gl::Texture* aFullTexture, const VirtualTexture* aPaged);

/// Logs a refused draw ONCE per (layer, reason), naming the layer and the reason. Silent for the
/// two reasons that are a normal state (no image key, no texture).
void logLayerSampleRefusal(const QString& aLayerName, const LayerSampleSource& aSource);

/// The same, for a layer whose MATTE cannot be sampled: a paged matte with no coarse chain or no
/// page table (`aPaged`), or a full chain with no GL name. The layer is not drawn.
void logMaskSampleRefusal(const QString& aLayerName, bool aPaged);

} // namespace core

#endif // CORE_LAYERSAMPLESOURCE_H
