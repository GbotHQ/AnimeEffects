#ifndef CTRL_EXPORT_EXPORTRENDERER_H
#define CTRL_EXPORT_EXPORTRENDERER_H

#include <QCoreApplication>
#include <QImage>
#include <QScopedPointer>
#include <QSize>

#include "ctrl/export/ExportTypes.h"

namespace core {
class Project;
}

namespace ctrl {
namespace exporting {

// The GL half of an export, with no encoder, no file and no prompt in it.
//
// It is the render pass the exporter used to carry in one class: the FBO scaling
// chain, the clipping/filter/destination-texturizer frames, the paged-texture
// demand pass, and the VAO an export must own because a Core profile requires
// one for every draw. Frames leave at the RENDER size (plan.renderSize): a sink
// or the encoder reconciles them with the output size, so an exact-size
// destination is fitted once, not twice.
class IExportRenderer {
public:
    virtual ~IExportRenderer() = default;

    virtual bool begin(const ctrl::ExportPlan& aPlan, const ctrl::ExportRequest& aRequest,
                       core::Project* aProject, ExportError* aError) = 0;
    // 0-based, in output order, after the selection has been flattened.
    virtual bool render(int aOutputFrame, QImage* aImage, ExportError* aError) = 0;
    virtual int frameCount() const = 0;
    virtual void end() = 0;
};

class ExportRenderer : public IExportRenderer {
    // Strings filed under this class, not under the enclosing namespace.
    Q_DECLARE_TR_FUNCTIONS(ExportRenderer)

public:
    ExportRenderer();
    ~ExportRenderer() override;

    bool begin(const ctrl::ExportPlan& aPlan, const ctrl::ExportRequest& aRequest,
               core::Project* aProject, ExportError* aError) override;
    bool render(int aOutputFrame, QImage* aImage, ExportError* aError) override;
    int frameCount() const override;
    void end() override;

    QSize renderSize() const;

    // A thumbnail of the SAME plan, in the same fit and padding: the origin
    // buffer is reduced to `aMaximumOrigin` pixels on its long side, so a
    // 15000 px document does not allocate a 900 MB target to draw a 200 px
    // preview. Frames leave at the render size scaled down by the same factor.
    //
    // A preview is not a second renderer with its own rules: the camera still
    // maps the whole art onto the origin, and the scaling chain still applies
    // the plan's aspect, so what the strip shows is what the export writes.
    bool beginPreview(const ctrl::ExportPlan& aPlan, const ctrl::ExportRequest& aRequest,
                      core::Project* aProject, int aMaximumOrigin, ExportError* aError);

    // How many frames an artifact writes for this plan. A still writes one; a
    // sequence writes one file per SELECTED project frame (its timing is
    // authored where it is uploaded, so a frame-rate conversion must not change
    // the set); a video or GIF is resampled in time, so its count follows the
    // source/output rate ratio. Audio uses this same count, which is what keeps
    // sound and picture the same length across an fps change.
    static int outputFrameCount(const ctrl::ExportPlan& aPlan, int aSourceFps);

private:
    bool beginInternal(const ctrl::ExportPlan& aPlan, const ctrl::ExportRequest& aRequest,
                       core::Project* aProject, int aMaximumOrigin, ExportError* aError);

    struct Impl;
    QScopedPointer<Impl> mImpl;
    bool mActive = false;
};

} // namespace exporting
} // namespace ctrl

#endif // CTRL_EXPORT_EXPORTRENDERER_H
