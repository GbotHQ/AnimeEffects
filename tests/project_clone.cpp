// core::Project::clone is the frozen in-memory document an export queue worker
// renders. This gate clones a real GL-backed document with layers, image
// resources, timeline keys, a filter stack, an outline, a painted matte and an
// FFD key, then proves the clone renders identically to the original and stays
// frozen while the live project is edited.
//
// harness: Qt Test (QApplication + an offscreen core-profile GL context; display class).
#include <QApplication>
#include <QImage>
#include <QOffscreenSurface>
#include <QOpenGLContext>
#include <QOpenGLFunctions_4_0_Core>
#include <QOpenGLVersionFunctionsFactory>
#include <QScopedPointer>
#include <QSurfaceFormat>
#include <QTest>
#include <QThread>
#include <cstdlib>
#include <cstring>
#include <memory>

#include "XCAssert.h"
#include "core/FFDKey.h"
#include "core/FilterMask.h"
#include "core/ImageKey.h"
#include "core/LayerNode.h"
#include "core/MaskKey.h"
#include "core/Project.h"
#include "core/SkinWeights.h"
#include "core/VirtualTexture.h"
#include "core/TimeLine.h"
#include "filter_frame_fixture.h"
#include "gl/DeviceInfo.h"
#include "gl/Global.h"
#include "gl/VertexArrayObject.h"

namespace {

class HarnessAssertHandler: public XCAssertHandler {
public:
    void failure() const override { std::abort(); }
};
class HarnessErrorHandler: public XCErrorHandler {
public:
    void critical(const QString&, const QString&, const QString&) const override { std::abort(); }
};
HarnessAssertHandler gAssertHandler;
HarnessErrorHandler gErrorHandler;

} // namespace

XCAssertHandler* gXCAssertHandler = &gAssertHandler;
XCErrorHandler* gXCErrorHandler = &gErrorHandler;

class TestProjectClone: public QObject {
    Q_OBJECT

    QOffscreenSurface mSurface;
    QOpenGLContext mContext;
    QScopedPointer<gl::VertexArrayObject> mDefaultVao;
    gl::DeviceInfo mDevice;

private slots:
    void initTestCase() {
        QSurfaceFormat format;
        format.setProfile(QSurfaceFormat::CoreProfile);
        format.setVersion(gl::Global::kVersion.first, gl::Global::kVersion.second);
        QSurfaceFormat::setDefaultFormat(format);
        mSurface.setFormat(format);
        mSurface.create();
        mContext.setFormat(format);
        QVERIFY2(mSurface.isValid(), "the offscreen surface is valid");
        QVERIFY2(mContext.create(), "a GL context is created");
        QVERIFY2(mContext.makeCurrent(&mSurface), "the GL context is current");
        auto* funcs = QOpenGLVersionFunctionsFactory::get<gl::Global::Functions>(&mContext);
        QVERIFY2(funcs && funcs->initializeOpenGLFunctions(), "GL functions initialize");
        gl::Global::setContext(mContext, mSurface);
        gl::Global::setFunctions(*funcs);
        mDefaultVao.reset(new gl::VertexArrayObject());
        mDefaultVao->bind();
        mDevice.vender = QStringLiteral("test").toStdString();
        mDevice.renderer = QStringLiteral("test").toStdString();
        mDevice.version = QStringLiteral("5").toStdString();
        mDevice.maxTextureSize = 16384;
        mDevice.maxRenderBufferSize = 16384;
        gl::DeviceInfo::setInstance(&mDevice);
    }

    // The export queue and settings preview render a frozen clone on an INDEPENDENT
    // worker context while the live viewport's document still owns its own GL objects.
    // Virtual-texture bookkeeping (PagePool, the demand map, the resource registry and
    // the texture caches in VirtualTexture.cpp) used to be process-wide: a pageable live
    // project's VirtualTexture ids were visited with the worker context current, producing
    // GL_INVALID_OPERATION and tripping the first BufferObject check. This gate puts a
    // pageable live image on the main context, renders its clone on a worker context, and
    // then proves the live context's resources and render are still intact.
    void workerContextDoesNotTouchLiveVirtualTextures() {
        using namespace core;
        const QSize canvas(640, 640);
        const QSize imageSize(600, 600); // > PagePool::coarseSize() (512), so paged
        filter_frame::Scene scene(canvas, imageSize, 1, filter_frame::Scene::Pattern::Stripes);
        if (gl::PagePool::enabled()) {
            QVERIFY2(VirtualTexture::instanceCount() >= 1,
                     "a 600 px image registers a VirtualTexture on the main context");
        }
        filter_frame::Target mainTarget(canvas);
        const filter_frame::Frame before =
            mainTarget.render(scene.tree(), scene.time(0), canvas);
        QVERIFY2(before.inkPixels() > 0, "the pageable live document renders artwork");

        QSurfaceFormat format;
        format.setProfile(QSurfaceFormat::CoreProfile);
        format.setVersion(gl::Global::kVersion.first, gl::Global::kVersion.second);
        auto* surface = new QOffscreenSurface;
        surface->setFormat(format);
        surface->create();
        QVERIFY2(surface->isValid(), "the worker offscreen surface is valid");
        auto* context = new QOpenGLContext;
        context->setFormat(format);
        QVERIFY2(context->create(), "the worker GL context is created");

        struct WorkerResult {
            bool madeCurrent = false;
            bool glInit = false;
            bool cloned = false;
            int ink = 0;
            GLenum glError = GL_NO_ERROR;
        } result;
        QThread* thread = QThread::create([&]() {
            QOpenGLFunctions_4_0_Core functions;
            if (!context->makeCurrent(surface)) return;
            result.madeCurrent = true;
            if (!functions.initializeOpenGLFunctions()) return;
            result.glInit = true;
            gl::Global::setFunctions(functions);
            gl::Global::setContext(*context, *surface);
            gl::DeviceInfo device;
            device.load();
            gl::DeviceInfo::setInstance(&device);
            // A fresh core-profile context starts with VAO 0 bound; the renderer expects a
            // default VAO to be bound, as the main harness and ExportRenderer each provide.
            auto defaultVao = std::make_unique<gl::VertexArrayObject>();
            defaultVao->bind();

            filter_frame::Animator animator;
            std::unique_ptr<Project> clone = scene.project().clone(animator);
            result.cloned = clone != nullptr;
            if (result.cloned) {
                auto target = std::make_unique<filter_frame::Target>(canvas);
                // Run the same demand/landing/render sequence ExportRenderer uses.
                if (gl::PagePool::enabled()) {
                    VirtualTexture::beginFrame();
                    (void)target->render(clone->objectTree(), scene.time(0), canvas);
                    VirtualTexture::endFrame();
                    VirtualTexture::synchronize();
                    VirtualTexture::beginFrame();
                }
                const filter_frame::Frame frame =
                    target->render(clone->objectTree(), scene.time(0), canvas);
                if (gl::PagePool::enabled()) VirtualTexture::endFrame();
                result.ink = frame.inkPixels();
                result.glError = gl::Global::functions().glGetError();
                clone.reset();
                target.reset();
            } else {
                result.glError = gl::Global::functions().glGetError();
            }
            defaultVao.reset();
            gl::DeviceInfo::setInstance(nullptr);
            gl::Global::clearContext();
            gl::Global::clearFunctions();
            context->doneCurrent();
            delete context;
        });
        context->moveToThread(thread);
        thread->start();
        QVERIFY2(thread->wait(30000), "the worker render finishes");
        delete thread;
        delete surface; // created on the GUI thread, as worker_gl requires

        QVERIFY2(result.madeCurrent && result.glInit, "the independent worker context is usable");
        QVERIFY2(result.cloned, "the pageable document clones on the worker");
        QVERIFY2(result.ink > 0, "the worker renders the pageable clone");
        QVERIFY2(result.glError == GL_NO_ERROR,
                 qPrintable(QStringLiteral("the worker context saw no GL error (0x%1)")
                                .arg(quint64(result.glError), 0, 16)));

        QVERIFY2(VirtualTexture::instanceCount() >= 1,
                 "the worker did not unregister the live context's VirtualTexture");
        const filter_frame::Frame after =
            mainTarget.render(scene.tree(), scene.time(0), canvas);
        QVERIFY2(after == before,
                 "the live context still renders the same pixels after the worker finishes");
    }

    void cleanupTestCase() {
        mDefaultVao.reset();
        gl::Global::clearContext();
        gl::Global::clearFunctions();
        mContext.doneCurrent();
    }

    void cloneRendersIdenticallyAndIgnoresLiveEdits() {
        using namespace core;
        const QSize canvas(128, 96);
        filter_frame::Scene scene(canvas, QSize(48, 48), 2,
                                  filter_frame::Scene::Pattern::Stripes);
        LayerNode* layer = scene.layer(0);
        QVERIFY(layer && layer->timeLine());
        TimeLine& line = *layer->timeLine();
        line.setChannelBaseValue(TimeKeyType_Shear, 0, 0.25f);
        line.channelTrack(TimeKeyType_Move, 0)->insertKey(0, 18.0f);
        line.channelTrack(TimeKeyType_Move, 1)->insertKey(0, 12.0f);
        line.channelTrack(TimeKeyType_Move, 0)->insertKey(3, 32.0f);
        line.channelTrack(TimeKeyType_Move, 1)->insertKey(3, 20.0f);
        line.setFilterEntries({FilterEntry(TimeKeyType_Outline, true)});
        line.channelTrack(TimeKeyType_Outline, 0)->insertKey(0, 6.0f);
        line.channelTrack(TimeKeyType_Outline, 1)->insertKey(0, 1.0f);
        line.channelTrack(TimeKeyType_Outline, 2)->insertKey(0, 0.1f);
        line.channelTrack(TimeKeyType_Outline, 3)->insertKey(0, 0.7f);
        line.channelTrack(TimeKeyType_Outline, 4)->insertKey(0, 0.2f);

        // Painted layer matte.
        auto* mask = new MaskKey();
        QImage field(48, 48, QImage::Format_Grayscale8);
        field.fill(255);
        for (int y = 0; y < 48; ++y) {
            for (int x = 0; x < 48; ++x) {
                if (x < 8 || y < 8) field.scanLine(y)[x] = 64;
            }
        }
        mask->data().write(field, QRectF(0, 0, 48, 48));
        QVERIFY(line.adoptKey(TimeKeyType_Mask, TimeLine::kBaseValueIndex, mask));

        // FFD key parented to the layer's ImageKey (the same shape the tools create).
        auto* imageKey = static_cast<ImageKey*>(line.baseValue(TimeKeyType_Image));
        QVERIFY(imageKey != nullptr);
        auto* ffd = new FFDKey();
        const GridMesh& mesh = imageKey->data().gridMesh();
        ffd->data().allocAndWrite(mesh.positions(), mesh.vertexCount());
        QVERIFY(line.adoptKey(TimeKeyType_FFD, 0, ffd));
        if (mesh.vertexCount() > 0) {
            imageKey->children().pushBack(ffd);
            gl::Vector3 moved = ffd->data().positions()[0];
            moved.x += 2.0f;
            ffd->data().write(&moved, 1);
        }

        const filter_frame::Frame originalFrame0 =
            filter_frame::Target(canvas).render(scene.tree(), scene.time(0), canvas);
        const filter_frame::Frame originalFrame3 =
            filter_frame::Target(canvas).render(scene.tree(), scene.time(3), canvas);
        checkFrameHasInk(originalFrame0, "the live document renders artwork");

        filter_frame::Animator cloneAnimator;
        std::unique_ptr<Project> clone = scene.project().clone(cloneAnimator);
        QVERIFY2(clone, "the project clones");
        QCOMPARE(clone->resourceHolder().imageTrees().size(),
                 scene.project().resourceHolder().imageTrees().size());

        const filter_frame::Frame cloneFrame0 =
            filter_frame::Target(canvas).render(clone->objectTree(), scene.time(0), canvas);
        const filter_frame::Frame cloneFrame3 =
            filter_frame::Target(canvas).render(clone->objectTree(), scene.time(3), canvas);
        QVERIFY2(cloneFrame0 == originalFrame0,
                 "frame 0 of the clone matches the original pixel for pixel");
        QVERIFY2(cloneFrame3 == originalFrame3,
                 "frame 3 of the clone matches the original pixel for pixel");

        // The clone carries authored values and structural keys, not just pixels.
        const ObjectNode* cloneTop = clone->objectTree().topNode();
        QVERIFY(cloneTop && !cloneTop->children().empty());
        const ObjectNode* cloneLayer = cloneTop->children().front();
        QVERIFY(cloneLayer && cloneLayer->timeLine());
        const TimeLine& cloneLine = *cloneLayer->timeLine();
        QVERIFY(qFuzzyCompare(cloneLine.channelBaseValue(TimeKeyType_Shear, 0), 0.25f));
        QVERIFY(cloneLine.channelKey(TimeKeyType_Move, 0, 0) != nullptr);
        QVERIFY(cloneLine.channelKey(TimeKeyType_Move, 0, 3) != nullptr);
        QVERIFY(cloneLine.filterEnabled(TimeKeyType_Outline));
        QVERIFY(cloneLine.baseValue(TimeKeyType_Mask) != nullptr);
        const auto* cloneFfd =
            static_cast<const FFDKey*>(cloneLine.timeKey(TimeKeyType_FFD, 0));
        QVERIFY(cloneFfd != nullptr && cloneFfd->parent() != nullptr);
        QVERIFY(cloneFfd->parent() != imageKey);

        // Edit the live document after cloning: hide its layers and add another.
        layer->setVisibility(false);
        scene.layer(1)->setVisibility(false);
        scene.root().children().pushBack(new FolderNode(QStringLiteral("live edit")));
        const filter_frame::Frame cloneAfterEdit =
            filter_frame::Target(canvas).render(clone->objectTree(), scene.time(0), canvas);
        QVERIFY2(cloneAfterEdit == cloneFrame0,
                 "editing the live document leaves the frozen clone unchanged");
        const filter_frame::Frame liveAfterEdit =
            filter_frame::Target(canvas).render(scene.tree(), scene.time(0), canvas);
        QVERIFY2(!(liveAfterEdit == originalFrame0),
                 "the live edit actually changed the live document's frame");
    }

private:
    void checkFrameHasInk(const filter_frame::Frame& aFrame, const char* aWhat) {
        QVERIFY2(aFrame.inkPixels() > 0, aWhat);
    }
};

QTEST_MAIN(TestProjectClone)

#include "project_clone.moc"
