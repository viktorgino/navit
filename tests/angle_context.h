#pragma once

#include <QLibrary>
#include <QOpenGLContext>
#include <QOpenGLFunctions>
#include <QtGui/private/qopenglcontext_p.h>
#include <array>
#include <memory>
#include <qpa/qplatformopenglcontext.h>

/**
 * @brief OpenGL ES on Windows, with ANGLE
 *
 * ANGLE is what browsers use for WebGL, it checks each call against the standard. Qt 6 doesn't support it, so this
 * gives a context of it to Qt. It can only draw to textures: whatever surface is made current, nothing gets on it.
 */
class AngleContext : public QPlatformOpenGLContext {
   public:
    /** @return `nullptr` if ANGLE isn't installed */
    static std::unique_ptr<QOpenGLContext> create() {
        auto platform_context = std::make_unique<AngleContext>();
        if (!platform_context->init()) return nullptr;
        auto ret = std::make_unique<QOpenGLContext>();
        QOpenGLContextPrivate::get(ret.get())->adopt(platform_context.release());
        return ret;
    }

    ~AngleContext() override {
        if (!m_context) return;
        m_egl.makeCurrent(m_display, nullptr, nullptr, nullptr);
        m_egl.destroySurface(m_display, m_surface);
        m_egl.destroyContext(m_display, m_context);
    }

    QSurfaceFormat format() const override {
        QSurfaceFormat ret;
        ret.setRenderableType(QSurfaceFormat::OpenGLES);
        ret.setVersion(3, 0);
        ret.setRedBufferSize(8);
        ret.setGreenBufferSize(8);
        ret.setBlueBufferSize(8);
        ret.setAlphaBufferSize(8);
        return ret;
    }
    bool makeCurrent(QPlatformSurface *) override {
        return m_egl.makeCurrent(m_display, m_surface, m_surface, m_context);
    }
    void doneCurrent() override { m_egl.makeCurrent(m_display, nullptr, nullptr, nullptr); }
    void swapBuffers(QPlatformSurface *) override {}
    QFunctionPointer getProcAddress(const char *name) override { return m_egl.getProcAddress(name); }

   private:
    /* there may be no header of EGL, so its types and constants are here */
    using Handle = void *;
    static constexpr int none = 0x3038;
    struct Egl {
        Handle(__stdcall *getDisplay)(void *);
        unsigned(__stdcall *initialize)(Handle, int *, int *);
        unsigned(__stdcall *chooseConfig)(Handle, const int *, Handle *, int, int *);
        Handle(__stdcall *createSurface)(Handle, Handle, const int *);
        Handle(__stdcall *createContext)(Handle, Handle, Handle, const int *);
        unsigned(__stdcall *makeCurrent)(Handle, Handle, Handle, Handle);
        unsigned(__stdcall *destroySurface)(Handle, Handle);
        unsigned(__stdcall *destroyContext)(Handle, Handle);
        QFunctionPointer(__stdcall *getProcAddress)(const char *);
    };
    Egl m_egl{};
    Handle m_display = nullptr;
    Handle m_surface = nullptr;
    Handle m_context = nullptr;

    template <typename T>
    static bool resolve(QLibrary &library, T &function, const char *name) {
        function = reinterpret_cast<T>(library.resolve(name));
        return function;
    }

    bool init() {
        QLibrary library("libEGL");
        if (!library.load()) return false;
        if (!resolve(library, m_egl.getDisplay, "eglGetDisplay") ||
            !resolve(library, m_egl.initialize, "eglInitialize") ||
            !resolve(library, m_egl.chooseConfig, "eglChooseConfig") ||
            !resolve(library, m_egl.createSurface, "eglCreatePbufferSurface") ||
            !resolve(library, m_egl.createContext, "eglCreateContext") ||
            !resolve(library, m_egl.makeCurrent, "eglMakeCurrent") ||
            !resolve(library, m_egl.destroySurface, "eglDestroySurface") ||
            !resolve(library, m_egl.destroyContext, "eglDestroyContext") ||
            !resolve(library, m_egl.getProcAddress, "eglGetProcAddress"))
            return false;
        m_display = m_egl.getDisplay(nullptr);
        if (!m_display || !m_egl.initialize(m_display, nullptr, nullptr)) return false;
        /* EGL_SURFACE_TYPE: EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE: EGL_OPENGL_ES3_BIT */
        const std::array<int, 5> config_attributes = {0x3033, 0x0001, 0x3040, 0x0040, none};
        Handle config = nullptr;
        int count = 0;
        if (!m_egl.chooseConfig(m_display, config_attributes.data(), &config, 1, &count) || !count) return false;
        /* EGL_WIDTH and EGL_HEIGHT */
        const std::array<int, 5> surface_attributes = {0x3057, 16, 0x3056, 16, none};
        m_surface = m_egl.createSurface(m_display, config, surface_attributes.data());
        if (!m_surface) return false;
        /* EGL_CONTEXT_MAJOR_VERSION */
        const std::array<int, 3> context_attributes = {0x3098, 3, none};
        m_context = m_egl.createContext(m_display, config, nullptr, context_attributes.data());
        return m_context;
    }
};
