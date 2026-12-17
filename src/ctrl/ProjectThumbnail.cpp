#include "ctrl/ProjectThumbnail.h"

#include <algorithm>
#include <cmath>

#include "core/Project.h"
#include "ctrl/ExportTarget.h"
#include "ctrl/export/ExportRenderer.h"
#include "gl/Global.h"

namespace ctrl {

namespace {

QSize thumbnailSize(const QSize& aNative, int aMaxSide) {
    if (!aNative.isValid() || aNative.isEmpty() || aMaxSide <= 0) return QSize();
    const int longSide = std::max(aNative.width(), aNative.height());
    if (longSide <= aMaxSide) return aNative;
    const double scale = double(aMaxSide) / double(longSide);
    return QSize(std::max(1, int(std::lround(aNative.width() * scale))),
                 std::max(1, int(std::lround(aNative.height() * scale))));
}

} // namespace

QImage renderProjectThumbnail(core::Project& aProject, int aMaxSide) {
    const QSize native = aProject.attribute().imageSize();
    const QSize target = thumbnailSize(native, aMaxSide);
    if (target.isEmpty()) return QImage();

    // A save can happen where no viewport context is ready (headless tools,
    // startup/shutdown). An absent thumbnail is valid; a crash is not.
    if (!gl::Global::hasFunctions() || !gl::Global::makeCurrentIfReady()) return QImage();

    const int fps = std::max(1, aProject.attribute().fps());
    const int firstFrame = aProject.attribute().frameRange().min();

    ExportPlan plan;
    plan.artifact = ArtifactKind::Still;
    plan.imageSuffix = QStringLiteral("png");
    plan.size = target;
    plan.renderSize = target;
    plan.fps = fps;
    plan.selection = FrameSelection::fromRange(firstFrame, firstFrame);
    plan.alphaEnabled = true;

    ExportRequest request;
    request.sourceSize = native;
    request.sourceFps = fps;
    request.fps = fps;
    request.selection = plan.selection;
    request.allowTransparency = true;

    exporting::ExportRenderer renderer;
    exporting::ExportError error;
    // The plan's size is already the thumbnail size, so the preview's origin cap
    // is the same number: the camera maps the whole art into it and no second
    // scaling chain runs. beginPreview is the export renderer's thumbnail path.
    if (!renderer.beginPreview(plan, request, &aProject, std::max(target.width(), target.height()),
                               &error)) {
        return QImage();
    }
    QImage image;
    const bool ok = renderer.render(0, &image, &error);
    renderer.end();
    return ok ? image : QImage();
}

} // namespace ctrl
