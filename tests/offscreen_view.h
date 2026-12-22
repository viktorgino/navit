#pragma once

#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickGraphicsDevice>
#include <QQuickItem>
#include <QQuickRenderControl>
#include <QQuickRenderTarget>
#include <QQuickWindow>
#include <memory>

#include "gpu_fixture.h"

/**
 * @brief Shows an item of QML in a texture instead of a window
 *
 * So that it doesn't depend on the screen: it has always the same size, doesn't wait for the next refresh and also
 * works while the computer is locked. The hardware has to exist for as long as this.
 */
class OffscreenView {
   public:
    /** The name that Qt Quick has for the interface of some hardware */
    static QSGRendererInterface::GraphicsApi graphicsApi(const QRhi &rhi) {
        switch (rhi.backend()) {
            case QRhi::Vulkan:
                return QSGRendererInterface::Vulkan;
            case QRhi::OpenGLES2:
                return QSGRendererInterface::OpenGL;
            case QRhi::D3D11:
                return QSGRendererInterface::Direct3D11;
            case QRhi::D3D12:
                return QSGRendererInterface::Direct3D12;
            case QRhi::Metal:
                return QSGRendererInterface::Metal;
            default:
                return QSGRendererInterface::Null;
        }
    }

    /** @return `nullptr` if it isn't possible */
    static std::unique_ptr<OffscreenView> create(
        const Gpu &gpu, QQmlEngine &engine, const QString &url, QSize size, const QVariantMap &properties = {}) {
        auto ret = std::make_unique<OffscreenView>();
        ret->m_window = std::make_unique<QQuickWindow>(&ret->m_control);
        const auto changed = [view = ret.get()] { view->m_changed = true; };
        QObject::connect(&ret->m_control, &QQuickRenderControl::renderRequested, &ret->m_control, changed);
        QObject::connect(&ret->m_control, &QQuickRenderControl::sceneChanged, &ret->m_control, changed);
        QQmlComponent component(&engine, QUrl(url));
        ret->m_item.reset(qobject_cast<QQuickItem *>(component.createWithInitialProperties(properties)));
        if (!ret->m_item) {
            qWarning() << component.errors();
            return nullptr;
        }
        ret->m_item->setParentItem(ret->m_window->contentItem());
        if (!ret->useHardware(gpu) || !ret->resize(size)) return nullptr;
        return ret;
    }

    /** Has to be called before the hardware is released, the view is empty until it gets another one */
    void releaseHardware() {
        m_control.invalidate();
        m_window->setRenderTarget({});
        m_target.reset();
        m_rhi = nullptr;
    }

    bool useHardware(const Gpu &gpu) {
        m_rhi = gpu.rhi();
        /* the hardware is given to the window, but some parts of Qt Quick look here */
        QQuickWindow::setGraphicsApi(graphicsApi(*m_rhi));
#ifdef NAVIT_TEST_VULKAN
        m_window->setVulkanInstance(gpu.vulkanInstance());
#endif
        m_window->setGraphicsDevice(QQuickGraphicsDevice::fromRhi(m_rhi));
        return m_control.initialize();
    }

    QQuickItem *item() const { return m_item.get(); }
    QQuickWindow *window() const { return m_window.get(); }

    bool resize(QSize size) {
        std::unique_ptr<TextureTarget> target = TextureTarget::create(m_rhi, size);
        if (!target) return false;
        m_window->setRenderTarget(QQuickRenderTarget::fromRhiRenderTarget(target->target()));
        m_target = std::move(target);
        m_window->setGeometry(QRect(QPoint(), size));
        m_window->contentItem()->setSize(size);
        m_item->setSize(size);
        return true;
    }

    enum class After {
        Nothing,
        Wait, /**< Until the hardware has finished the frame */
        Read, /**< The image, see grab() */
    };

    /** Draw a frame, without the next events */
    void render(After after = After::Nothing) {
        m_changed = false;
        m_control.polishItems();
        m_control.beginFrame();
        m_control.sync();
        m_control.render();
        if (after == After::Wait) m_target->wait(m_rhi, m_control.commandBuffer());
        if (after == After::Read) m_target->read(m_rhi, m_control.commandBuffer());
        m_control.endFrame();
    }

    /** Draw a single frame and get its image, see grab() */
    QImage grabFrame() {
        render(After::Read);
        return m_target->image(m_rhi);
    }

    /** Whether something has changed since the last frame, or needs another one */
    bool isChanged() const { return m_changed; }

    /**
     * @brief Draw until nothing changes any more
     *
     * @return The last image, or an empty one if there is no end of it
     */
    QImage grab() {
        for (int i = 0; i < 1000; i++) {
            QCoreApplication::processEvents();
            render(After::Read);
            QCoreApplication::processEvents();
            if (!m_changed) return m_target->image(m_rhi);
        }
        return {};
    }

   private:
    /* released in the opposite order */
    QRhi *m_rhi = nullptr;
    std::unique_ptr<TextureTarget> m_target;
    QQuickRenderControl m_control;
    std::unique_ptr<QQuickWindow> m_window;
    std::unique_ptr<QQuickItem> m_item;
    bool m_changed = false; /**< Another frame was requested */
};
