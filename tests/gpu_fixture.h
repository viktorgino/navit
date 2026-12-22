#pragma once

#include <QImage>
#include <QOffscreenSurface>
#include <QRegularExpression>
#include <QTest>
#if QT_CONFIG(vulkan) && __has_include(<vulkan/vulkan.h>)
/* Qt has only a part of the classes without this header, even if it was built with Vulkan itself */
#include <QVulkanInstance>
#define NAVIT_TEST_VULKAN 1
#endif
#include <QtGui/private/qguiapplication_p.h>
#include <memory>
#include <qpa/qplatformintegration.h>
#include <rhi/qrhi.h>

#ifdef Q_OS_WIN
#include "removable_device.h"
#if QT_CONFIG(opengl)
#include "angle_context.h"
#endif
#endif

/**
 * @brief Graphics hardware for a test, without a window
 *
 * Everything that belongs to it has to be released first.
 */
class Gpu {
   public:
    /** Add a row for each interface that a test should be run with, in the column "api" */
    static void addApis() {
        QTest::addColumn<QByteArray>("api");
#ifdef Q_OS_WIN
        QTest::newRow("Direct3D 11") << QByteArray("d3d11");
#endif
        QTest::newRow("OpenGL") << QByteArray("opengl");
        QTest::newRow("OpenGL ES") << QByteArray("gles");
        QTest::newRow("Vulkan") << QByteArray("vulkan");
    }

    /**
     * @brief Let the test fail if hardware is lost before everything that belongs to it was released
     *
     * Has to be called by init() of the test, it is only for the next function.
     */
    static void checkReleases() {
        /* Qt only looks for it with this, unless it was built for debugging */
        qputenv("QT_RHI_LEAK_CHECK", "1");
        QTest::failOnWarning(QRegularExpression("unreleased"));
    }

    /**
     * The environment variable NAVIT_TEST_GPU can contain the names of the interfaces to test, separated by commas.
     * Then only these are used, and it is an error if one of them isn't available. Without it nobody would find out
     * that all tests that draw are skipped.
     *
     * @param api One of addApis(), "null" for one that doesn't draw, "d3d12", or "removable" for one with a device()
     * @return `nullptr` if the interface isn't available
     */
    static std::unique_ptr<Gpu> create(const QByteArray &api) { return create(api, true); }

    /** Like create(), but only if Qt Quick can use it, too. That depends on the platform, "offscreen" can't. */
    static std::unique_ptr<Gpu> createForQuick(const QByteArray &api) {
        return create(
            api, QGuiApplicationPrivate::platformIntegration()->hasCapability(QPlatformIntegration::RhiBasedRendering));
    }

    QRhi *rhi() const { return m_rhi.get(); }
#ifdef NAVIT_TEST_VULKAN
    /** A window that is drawn with Vulkan needs it */
    QVulkanInstance *vulkanInstance() const { return m_instance.get(); }
#endif
#ifdef Q_OS_WIN
    RemovableDevice *device() const { return m_device.get(); }
#endif

   private:
    /* released in the opposite order */
#ifdef Q_OS_WIN
    std::unique_ptr<RemovableDevice> m_device;
#endif
#ifdef NAVIT_TEST_VULKAN
    std::unique_ptr<QVulkanInstance> m_instance;
#endif
    std::unique_ptr<QOffscreenSurface> m_surface;
#if QT_CONFIG(opengl)
    std::unique_ptr<QOpenGLContext> m_context;
#endif
    std::unique_ptr<QRhi> m_rhi;

    static std::unique_ptr<Gpu> create(const QByteArray &api, bool usable) {
        const QByteArray names = qgetenv("NAVIT_TEST_GPU");
        const bool chosen = names.split(',').contains(api);
        if (!names.isEmpty() && !chosen && api != "null") return nullptr;
        std::unique_ptr<Gpu> ret = usable ? open(api) : nullptr;
        if (!ret && chosen) qFatal("NAVIT_TEST_GPU: There is no graphics hardware for %s", api.constData());
        return ret;
    }

    static std::unique_ptr<Gpu> open(const QByteArray &api) {
        auto ret = std::make_unique<Gpu>();
        if (api == "null") {
            QRhiInitParams params;
            ret->m_rhi.reset(QRhi::create(QRhi::Null, &params));
        }
#if QT_CONFIG(opengl)
        if (api == "opengl") ret->createOpenGL(QSurfaceFormat::defaultFormat());
        if (api == "gles") ret->createOpenGLES();
#endif
#ifdef NAVIT_TEST_VULKAN
        if (api == "vulkan") {
            ret->m_instance = std::make_unique<QVulkanInstance>();
            /* reports mistakes if it is installed */
            ret->m_instance->setLayers({"VK_LAYER_KHRONOS_validation"});
            ret->m_instance->setExtensions(QRhiVulkanInitParams::preferredInstanceExtensions());
            if (!ret->m_instance->create()) return nullptr;
            QRhiVulkanInitParams params;
            params.inst = ret->m_instance.get();
            ret->m_rhi.reset(QRhi::create(QRhi::Vulkan, &params));
        }
#endif
#ifdef Q_OS_WIN
        if (api == "d3d11") {
            QRhiD3D11InitParams params;
            ret->m_rhi.reset(QRhi::create(QRhi::D3D11, &params));
        }
        if (api == "d3d12") {
            QRhiD3D12InitParams params;
            ret->m_rhi.reset(QRhi::create(QRhi::D3D12, &params));
        }
        if (api == "removable") {
            ret->m_device = RemovableDevice::create();
            if (!ret->m_device) return nullptr;
            QRhiD3D11InitParams params;
            QRhiD3D11NativeHandles handles = ret->m_device->handles();
            ret->m_rhi.reset(QRhi::create(QRhi::D3D11, &params, {}, &handles));
        }
#endif
        if (!ret->m_rhi) return nullptr;
        return ret;
    }

#if QT_CONFIG(opengl)
    void createOpenGL(const QSurfaceFormat &format) {
        m_surface.reset(QRhiGles2InitParams::newFallbackSurface(format));
        QRhiGles2InitParams params;
        params.format = format;
        params.fallbackSurface = m_surface.get();
        m_rhi.reset(QRhi::create(QRhi::OpenGLES2, &params));
    }

    void createOpenGLES() {
#ifdef Q_OS_WIN
        /* Qt can only create contexts for OpenGL itself */
        m_context = AngleContext::create();
        if (!m_context) return;
        m_surface.reset(QRhiGles2InitParams::newFallbackSurface());
        QRhiGles2InitParams params;
        params.fallbackSurface = m_surface.get();
        QRhiGles2NativeHandles handles;
        handles.context = m_context.get();
        m_rhi.reset(QRhi::create(QRhi::OpenGLES2, &params, {}, &handles));
#else
        QSurfaceFormat format;
        format.setRenderableType(QSurfaceFormat::OpenGLES);
        format.setVersion(3, 0);
        createOpenGL(format);
        if (!m_rhi) return;
        const auto *handles = static_cast<const QRhiGles2NativeHandles *>(m_rhi->nativeHandles());
        if (!handles->context->isOpenGLES()) m_rhi.reset();
#endif
    }
#endif
};

/** A texture to draw to, with a depth buffer */
class TextureTarget {
   public:
    /** @return `nullptr` if it isn't possible */
    static std::unique_ptr<TextureTarget> create(QRhi *rhi, QSize size, int samples = 1) {
        auto ret = std::make_unique<TextureTarget>();
        ret->m_texture.reset(rhi->newTexture(
            QRhiTexture::RGBA8, size, 1, QRhiTexture::RenderTarget | QRhiTexture::UsedAsTransferSource));
        ret->m_depth.reset(rhi->newRenderBuffer(QRhiRenderBuffer::DepthStencil, size, samples));
        if (!ret->m_texture->create() || !ret->m_depth->create()) return nullptr;
        QRhiColorAttachment color(ret->m_texture.get());
        if (samples > 1) {
            ret->m_color.reset(rhi->newRenderBuffer(QRhiRenderBuffer::Color, size, samples));
            if (!ret->m_color->create()) return nullptr;
            color = QRhiColorAttachment(ret->m_color.get());
            color.setResolveTexture(ret->m_texture.get());
        }
        ret->m_target.reset(rhi->newTextureRenderTarget(QRhiTextureRenderTargetDescription(color, ret->m_depth.get())));
        ret->m_pass.reset(ret->m_target->newCompatibleRenderPassDescriptor());
        ret->m_target->setRenderPassDescriptor(ret->m_pass.get());
        if (!ret->m_target->create()) return nullptr;
        return ret;
    }

    QRhiRenderTarget *target() const { return m_target.get(); }

    /**
     * @brief Let the end of the frame wait until it is really drawn
     *
     * That takes a pixel of the image. Reading all of it would take longer than drawing it.
     */
    bool wait(QRhi *rhi, QRhiCommandBuffer *commands) {
        if (!m_pixel) {
            m_pixel.reset(rhi->newTexture(QRhiTexture::RGBA8, {1, 1}, 1, QRhiTexture::UsedAsTransferSource));
            if (!m_pixel->create()) return false;
        }
        m_result = {};
        QRhiTextureCopyDescription pixel;
        pixel.setPixelSize({1, 1});
        QRhiResourceUpdateBatch *updates = rhi->nextResourceUpdateBatch();
        updates->copyTexture(m_pixel.get(), m_texture.get(), pixel);
        updates->readBackTexture(QRhiReadbackDescription(m_pixel.get()), &m_result);
        commands->resourceUpdate(updates);
        return true;
    }

    /** Read the image that was drawn before. The result is there when the frame has ended. */
    void read(QRhi *rhi, QRhiCommandBuffer *commands) {
        m_result = {};
        QRhiResourceUpdateBatch *updates = rhi->nextResourceUpdateBatch();
        updates->readBackTexture(QRhiReadbackDescription(m_texture.get()), &m_result);
        commands->resourceUpdate(updates);
    }

    /** @return An empty image if nothing was read */
    QImage image(const QRhi *rhi) const {
        if (m_result.data.isEmpty()) return {};
        const QImage image(
            reinterpret_cast<const uchar *>(m_result.data.constData()), m_result.pixelSize.width(),
            m_result.pixelSize.height(), QImage::Format_RGBA8888);
        return rhi->isYUpInFramebuffer() ? image.transformed(QTransform::fromScale(1, -1)) : image.copy();
    }

   private:
    /* released in the opposite order */
    std::unique_ptr<QRhiTexture> m_texture;
    std::unique_ptr<QRhiTexture> m_pixel; /**< Only for wait() */
    std::unique_ptr<QRhiRenderBuffer> m_depth;
    std::unique_ptr<QRhiRenderBuffer> m_color;
    std::unique_ptr<QRhiRenderPassDescriptor> m_pass;
    std::unique_ptr<QRhiTextureRenderTarget> m_target;
    QRhiReadbackResult m_result;
};
