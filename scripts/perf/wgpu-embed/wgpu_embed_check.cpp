// SPDX-License-Identifier: GPL-3.0-or-later
//
// Test application for embedding a wgpu surface in a Qt Widgets window
// (Issue #108, phase G preparation). It checks three things before the
// display path of the LibrePaint canvas is moved to wgpu:
//
// 1. Pen tablet input reaches a native child widget that wgpu draws into.
// 2. Tool decorations painted with QPainter can be laid over the canvas, and
//    ordinary widgets placed over the canvas stay visible (--overlay-widgets).
// 3. The pen-to-display delay of the wgpu canvas is shorter than that of the
//    QOpenGLWidget canvas the product uses today.
//
// A QRhiWidget canvas is available on every platform; --rhi-api selects its
// RHI backend. On Linux one more canvas compares the display path without
// wgpu: a native child widget with its own Vulkan swapchain.
//
// All canvases do the same work, the way the product keeps its pixels on
// the CPU: the ink is drawn into a CPU image, the hover mark and the tool
// decoration into a second CPU image, and only the changed rectangles are
// uploaded to two GPU textures that one draw composes. The marks match the
// reference applications of scripts/perf/pen-latency: a black 21 px square at
// the hover position and a 20 px black line while the button is held, on
// white. The decoration is an orange circle around the pointer; its colour is
// light enough that the capture tools do not count it as ink.
//
//   --canvas gl          QOpenGLWidget, composed by Qt into the window
//   --canvas glchild     QWindow in a widget container, drawn directly on the native child window
//   --canvas wgpu        native child widget with its own wgpu surface
//   --canvas vulkan      native child widget with its own Vulkan swapchain,
//                        without wgpu (Linux, Wayland only)
//   --canvas rhi         QRhiWidget, composed by Qt into the window as
//                        QOpenGLWidget is; the RHI backend follows --rhi-api
//   --canvas metal       macOS only: Metal on a native child view, presented
//                        as macos_metal_reference_app.m does; --present
//                        immediate turns the display sync off
//   --one-in-flight      metal canvas: present the next frame only after the
//                        previous one was shown or discarded
//   --rhi-api API        backend of --canvas rhi: d3d12, d3d11, metal or
//                        vulkan (default: d3d12 on Windows, metal on macOS,
//                        vulkan elsewhere)
//   --present MODE       present mode of the wgpu and vulkan canvases: fifo
//                        (default), mailbox, immediate
//   --ca-flush           on macOS, flush the Core Animation transaction after
//                        each present of the wgpu and rhi canvases
//   --swap-interval N    swap interval of Qt's top-level surface or the
//                        glchild window (default 0, as the product)
//   --demo               draw a stroke and a hover mark at start, for
//                        snapshots without pointer input
//   --overlay-widgets    show a child widget of the canvas and a sibling
//                        widget raised over the canvas
//   --native-siblings    keep Qt's default that makes the siblings of a
//                        native widget native too
//
// With REFERENCE_LOG set (run-linux.sh sets it), every event is written there
// with CLOCK_MONOTONIC times, the clock of mutter_capture.py:
//   input,<time_ns>,<kind>,<x>,<y>       kind: hover, press, drag, release
//   tablet,<time_ns>,<type>,<x>,<y>,<pressure>,<xtilt>,<ytilt>
//   frame,<time_ns>,<oldest shown input ns>   after the frame is handed over
//   info,<text>
// WGPU_EMBED_CANVAS, WGPU_EMBED_RHI_API and WGPU_EMBED_PRESENT give the
// defaults of --canvas, --rhi-api and --present, for runners that pass only
// environment variables (the Windows runner run-surface.ps1, which also passes
// --nosplash; it is ignored). Any last argument that does not start with "--"
// is ignored (the runners pass a canvas path).
//
// Build and run: build.sh, then the launcher it writes.

// Before any Qt header: Qt's Vulkan headers include vulkan.h with
// VK_NO_PROTOTYPES, and the vulkan canvas calls the loader's functions.
#ifdef WGPU_EMBED_VULKAN
#define VK_USE_PLATFORM_WAYLAND_KHR
#include <vulkan/vulkan.h>
#endif

#include <QApplication>
#include <QExposeEvent>
#include <QFrame>
#include <QLabel>
#include <QMainWindow>
#include <QMouseEvent>
#include <QOpenGLContext>
#include <QOpenGLExtraFunctions>
#include <QOpenGLShaderProgram>
#include <QOpenGLWidget>
#include <QPainter>
#include <QResizeEvent>
#include <QScreen>
#include <QStatusBar>
#include <QSurfaceFormat>
#include <QTabletEvent>
#include <QTimer>
#include <QVBoxLayout>
#include <QWindow>
#include <QtGui/qguiapplication_platform.h>
#include <qpa/qplatformnativeinterface.h>

#ifdef Q_OS_WIN
#include <windows.h>
#endif
#ifndef GL_BGRA
#define GL_BGRA 0x80E1
#endif

#ifdef WGPU_EMBED_PRESENTATION_FEEDBACK
#include <cstring>
#include <wayland-client.h>
#include "presentation-time-client-protocol.h"
#endif

#include <QFile>
#include <QRhiWidget>
#include <rhi/qrhi.h>
#include <rhi/qshader.h>

#ifdef WGPU_EMBED_VULKAN
#include <vector>
#endif

#include <webgpu/webgpu.h>
#include <webgpu/wgpu.h>

#include <chrono>
#include <cstdarg>
#include <thread>
#include <cstdio>
#include <ctime>
#include <memory>
#include <mutex>
#include <type_traits>

#ifdef Q_OS_MACOS
void *wgpuEmbedMetalLayer(void *nsView); // metal_layer.mm
void wgpuEmbedFlushTransaction(); // metal_layer.mm
void *wgpuEmbedMetalCreate(void *nsView, bool displaySync);
void wgpuEmbedMetalResize(void *presenter, int width, int height);
void wgpuEmbedMetalUpload(void *presenter, int which, const void *bits, int stride, int x, int y, int width, int height);
bool wgpuEmbedMetalPresent(void *presenter, int frame, void (*report)(int, long long));
#endif

namespace {

qint64 nowNs()
{
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return qint64(ts.tv_sec) * 1000000000 + ts.tv_nsec;
}

FILE *s_log = nullptr;
// --ca-flush: send Core Animation changes right after each present (macOS).
bool s_caFlush = false;

void flushCoreAnimation()
{
#ifdef Q_OS_MACOS
    if (s_caFlush) {
        wgpuEmbedFlushTransaction();
    }
#endif
}

void logLine(const char *format, ...) __attribute__((format(printf, 1, 2)));
void logLine(const char *format, ...)
{
    if (!s_log) {
        return;
    }
    // The wgpu poll thread writes too.
    static std::mutex mutex;
    std::lock_guard<std::mutex> lock(mutex);
    va_list args;
    va_start(args, format);
    vfprintf(s_log, format, args);
    va_end(args);
    fputc('\n', s_log);
    // Windows treats _IOLBF as full buffering; a failed start must still
    // leave its lines.
    fflush(s_log);
}

// The CPU images both canvases show, in device pixels.
class Scene
{
public:
    QImage ink;
    QImage overlay;
    QRect inkDirty;
    QRect overlayDirty;
    qint64 oldestInputNs = 0;
    qint64 newestInputNs = 0;

    void resize(const QSize &logical, qreal dpr)
    {
        m_dpr = dpr;
        const QSize device = (QSizeF(logical) * dpr).toSize();
        ink = QImage(device, QImage::Format_ARGB32_Premultiplied);
        ink.fill(Qt::white);
        ink.setDevicePixelRatio(dpr);
        overlay = QImage(device, QImage::Format_ARGB32_Premultiplied);
        overlay.fill(Qt::transparent);
        overlay.setDevicePixelRatio(dpr);
        inkDirty = overlayDirty = ink.rect();
        m_overlayShown = QRectF();
        redrawOverlay();
    }

    void input(const char *kind, const QPointF &position, bool pressed)
    {
        const qint64 now = nowNs();
        logLine("input,%lld,%s,%.1f,%.1f", now, kind, position.x(), position.y());
        newestInputNs = now;
        if (!oldestInputNs) {
            oldestInputNs = now;
        }
        if (pressed && m_pressed) {
            drawLine(m_last, position);
        } else if (pressed) {
            drawLine(position, position);
        }
        m_pressed = pressed;
        m_last = position;
        m_hover = position;
        m_hasHover = true;
        redrawOverlay();
    }

    // --demo: a stroke and a hover position without input, so a snapshot
    // shows the ink, the hover mark and the decoration.
    void demo()
    {
        const QSizeF size = ink.deviceIndependentSize();
        input("press", QPointF(size.width() * 0.3, size.height() * 0.6), true);
        input("drag", QPointF(size.width() * 0.6, size.height() * 0.6), true);
        input("release", QPointF(size.width() * 0.6, size.height() * 0.6), false);
        input("hover", QPointF(size.width() * 0.45, size.height() * 0.4), false);
    }

    void takeDirty() { inkDirty = overlayDirty = QRect(); oldestInputNs = 0; }

private:
    QRect deviceRect(const QRectF &logical) const
    {
        const QRectF r(logical.topLeft() * m_dpr, logical.size() * m_dpr);
        return r.toAlignedRect().adjusted(-1, -1, 1, 1).intersected(ink.rect());
    }

    void drawLine(const QPointF &from, const QPointF &to)
    {
        QPainter painter(&ink);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(QPen(Qt::black, 20, Qt::SolidLine, Qt::RoundCap, Qt::RoundJoin));
        painter.drawLine(from, to);
        inkDirty |= deviceRect(QRectF(from, to).normalized().adjusted(-11, -11, 11, 11));
    }

    void redrawOverlay()
    {
        QPainter painter(&overlay);
        painter.setCompositionMode(QPainter::CompositionMode_Source);
        if (!m_overlayShown.isNull()) {
            painter.fillRect(m_overlayShown, Qt::transparent);
            overlayDirty |= deviceRect(m_overlayShown);
        }
        if (!m_hasHover) {
            return;
        }
        painter.setCompositionMode(QPainter::CompositionMode_SourceOver);
        painter.setRenderHint(QPainter::Antialiasing);
        if (!m_pressed) {
            painter.fillRect(QRectF(m_hover.x() - 10, m_hover.y() - 10, 21, 21), Qt::black);
        }
        painter.setPen(QPen(QColor(255, 150, 40), 2));
        painter.setBrush(Qt::NoBrush);
        painter.drawEllipse(m_hover, 32, 32);
        m_overlayShown = QRectF(m_hover.x() - 36, m_hover.y() - 36, 72, 72);
        overlayDirty |= deviceRect(m_overlayShown);
    }

    qreal m_dpr = 1;
    QPointF m_last;
    QPointF m_hover;
    QRectF m_overlayShown;
    bool m_pressed = false;
    bool m_hasHover = false;
};

class DemoCanvas
{
public:
    virtual ~DemoCanvas() = default;
    virtual void runDemo() = 0;
};

#ifdef WGPU_EMBED_PRESENTATION_FEEDBACK
// Wayland presentation feedback: the time the compositor showed each frame
// (wp_presentation, from the page flip). It runs on its own event queue of
// Qt's connection, so Qt's own event handling is untouched. Each frame writes
//   commit,<time_ns>,<frame>,<newest drawn input ns>
//   presented,<frame>,<time_ns>,<refresh_ns>,<flags> or discarded,<frame>
// to REFERENCE_LOG, the format of scripts/perf/pen-latency/presentation_check.py.
class PresentationFeedback
{
public:
    static PresentationFeedback *instance()
    {
        static PresentationFeedback feedback;
        return feedback.m_presentation ? &feedback : nullptr;
    }

    // Requests the display time of the next commit of the surface.
    int request(wl_surface *surface)
    {
        const int frame = ++m_frame;
        struct wp_presentation_feedback *feedback = wp_presentation_feedback(m_presentation, surface);
        wp_presentation_feedback_add_listener(feedback, &k_listener, reinterpret_cast<void *>(intptr_t(frame)));
        return frame;
    }

    void commit(int frame, qint64 inputNs)
    {
        logLine("commit,%lld,%d,%lld", nowNs(), frame, inputNs);
        dispatch();
    }

    void dispatch() { wl_display_dispatch_queue_pending(m_display, m_queue); }

private:
    PresentationFeedback()
    {
        if (QGuiApplication::platformName() != QLatin1String("wayland")) {
            return;
        }
        m_display = qApp->nativeInterface<QNativeInterface::QWaylandApplication>()->display();
        m_queue = wl_display_create_queue(m_display);
        auto *wrapper = static_cast<wl_display *>(wl_proxy_create_wrapper(m_display));
        wl_proxy_set_queue(reinterpret_cast<wl_proxy *>(wrapper), m_queue);
        wl_registry *registry = wl_display_get_registry(wrapper);
        wl_proxy_wrapper_destroy(wrapper);
        wl_registry_add_listener(registry, &k_registryListener, this);
        wl_display_roundtrip_queue(m_display, m_queue);
        wl_registry_destroy(registry);
        logLine("info,presentation feedback %s", m_presentation ? "on" : "unavailable");
        // Feedback events arrive through Qt's reading of the connection.
        auto *timer = new QTimer(qApp);
        QObject::connect(timer, &QTimer::timeout, [this] { dispatch(); });
        timer->start(5);
    }

    static void global(void *data, wl_registry *registry, uint32_t name, const char *interface, uint32_t)
    {
        if (strcmp(interface, wp_presentation_interface.name) == 0) {
            static_cast<PresentationFeedback *>(data)->m_presentation = static_cast<wp_presentation *>(
                wl_registry_bind(registry, name, &wp_presentation_interface, 1));
        }
    }
    static void globalRemove(void *, wl_registry *, uint32_t) {}
    static void syncOutput(void *, struct wp_presentation_feedback *, wl_output *) {}
    static void presented(void *data, struct wp_presentation_feedback *feedback, uint32_t secHi, uint32_t secLo,
                          uint32_t nsec, uint32_t refresh, uint32_t, uint32_t, uint32_t flags)
    {
        const qint64 when = ((qint64(secHi) << 32) | secLo) * 1000000000 + nsec;
        logLine("presented,%d,%lld,%u,%u", int(intptr_t(data)), when, refresh, flags);
        wp_presentation_feedback_destroy(feedback);
    }
    static void discarded(void *data, struct wp_presentation_feedback *feedback)
    {
        logLine("discarded,%d", int(intptr_t(data)));
        wp_presentation_feedback_destroy(feedback);
    }

    static constexpr wl_registry_listener k_registryListener = {global, globalRemove};
    static constexpr wp_presentation_feedback_listener k_listener = {syncOutput, presented, discarded};
    wl_display *m_display = nullptr;
    wl_event_queue *m_queue = nullptr;
    wp_presentation *m_presentation = nullptr;
    int m_frame = 0;
};

wl_surface *waylandSurface(QWindow *window)
{
    return static_cast<wl_surface *>(
        QGuiApplication::platformNativeInterface()->nativeResourceForWindow("surface", window));
}
#endif

// Pointer and tablet handling shared by both canvases.
template<typename Base>
class InputCanvas : public Base, public DemoCanvas
{
public:
    using Parent = std::conditional_t<std::is_base_of_v<QWidget, Base>, QWidget, QWindow>;

    explicit InputCanvas(Parent *parent) : Base(parent)
    {
        if constexpr (std::is_base_of_v<QWidget, Base>) {
            this->setMouseTracking(true);
            this->setTabletTracking(true);
        }
        this->setCursor(Qt::BlankCursor);
    }

    void runDemo() override
    {
        m_scene.demo();
        requestFrame();
    }

protected:
    virtual void requestFrame() = 0;

    void mouseMoveEvent(QMouseEvent *event) override
    {
        const bool pressed = event->buttons() & Qt::LeftButton;
        m_scene.input(pressed ? "drag" : "hover", event->position(), pressed);
        requestFrame();
    }
    void mousePressEvent(QMouseEvent *event) override
    {
        if (event->button() != Qt::LeftButton) {
            return;
        }
        m_scene.input("press", event->position(), true);
        requestFrame();
    }
    void mouseReleaseEvent(QMouseEvent *event) override
    {
        if (event->button() != Qt::LeftButton) {
            return;
        }
        m_scene.input("release", event->position(), false);
        requestFrame();
    }
    void tabletEvent(QTabletEvent *event) override
    {
        logLine("tablet,%lld,%d,%.1f,%.1f,%.3f,%.1f,%.1f", nowNs(), int(event->type()), event->position().x(),
                event->position().y(), event->pressure(), event->xTilt(), event->yTilt());
        const bool pressed = event->buttons() & Qt::LeftButton;
        const char *kind = event->type() == QEvent::TabletPress ? "press"
            : event->type() == QEvent::TabletRelease            ? "release"
            : pressed                                           ? "drag"
                                                                : "hover";
        m_scene.input(kind, event->position(), event->type() != QEvent::TabletRelease && pressed);
        event->accept();
        requestFrame();
    }

    Scene m_scene;
};

// The OpenGL drawing shared by the QOpenGLWidget canvas and the canvas that
// draws on a child QWindow: two textures, only the dirty rectangles uploaded,
// and one quad.
class GlSceneRenderer
{
public:
    void initialize(QOpenGLExtraFunctions *gl)
    {
        m_gl = gl;
        m_program.addShaderFromSourceCode(QOpenGLShader::Vertex,
            "attribute vec2 position; varying vec2 uv;\n"
            "void main() { uv = vec2(position.x * 0.5 + 0.5, 0.5 - position.y * 0.5);"
            " gl_Position = vec4(position, 0.0, 1.0); }\n");
        m_program.addShaderFromSourceCode(QOpenGLShader::Fragment,
            "uniform sampler2D ink; uniform sampler2D over; varying vec2 uv;\n"
            "void main() { vec4 i = texture2D(ink, uv); vec4 o = texture2D(over, uv);"
            " gl_FragColor = vec4(o.rgb + i.rgb * (1.0 - o.a), 1.0); }\n");
        m_program.bindAttributeLocation("position", 0);
        m_program.link();
        m_gl->glGenTextures(2, m_textures);
    }

    void resize(const QImage &image)
    {
        for (GLuint texture : m_textures) {
            m_gl->glBindTexture(GL_TEXTURE_2D, texture);
            m_gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
            m_gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
            m_gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
            m_gl->glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
            m_gl->glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, image.width(), image.height(), 0, GL_BGRA,
                               GL_UNSIGNED_BYTE, nullptr);
        }
    }

    void paint(const Scene &scene)
    {
        upload(m_textures[0], scene.ink, scene.inkDirty);
        upload(m_textures[1], scene.overlay, scene.overlayDirty);

        static const GLfloat quad[] = {-1, -1, 1, -1, -1, 1, 1, 1};
        m_gl->glDisable(GL_BLEND);
        m_program.bind();
        m_gl->glActiveTexture(GL_TEXTURE0);
        m_gl->glBindTexture(GL_TEXTURE_2D, m_textures[0]);
        m_gl->glActiveTexture(GL_TEXTURE1);
        m_gl->glBindTexture(GL_TEXTURE_2D, m_textures[1]);
        m_program.setUniformValue("ink", 0);
        m_program.setUniformValue("over", 1);
        m_gl->glBindBuffer(GL_ARRAY_BUFFER, 0);
        m_gl->glEnableVertexAttribArray(0);
        m_gl->glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, quad);
        m_gl->glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
        m_gl->glDisableVertexAttribArray(0);
        m_program.release();
        m_gl->glActiveTexture(GL_TEXTURE0);
    }

    const char *renderer() const
    {
        return reinterpret_cast<const char *>(m_gl->glGetString(GL_RENDERER));
    }

private:
    void upload(GLuint texture, const QImage &image, const QRect &dirty)
    {
        if (dirty.isEmpty()) {
            return;
        }
        m_gl->glBindTexture(GL_TEXTURE_2D, texture);
        m_gl->glPixelStorei(GL_UNPACK_ROW_LENGTH, image.bytesPerLine() / 4);
        m_gl->glTexSubImage2D(GL_TEXTURE_2D, 0, dirty.x(), dirty.y(), dirty.width(), dirty.height(), GL_BGRA,
                              GL_UNSIGNED_BYTE, image.constScanLine(dirty.y()) + dirty.x() * 4);
        m_gl->glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    }

    QOpenGLExtraFunctions *m_gl = nullptr;
    QOpenGLShaderProgram m_program;
    GLuint m_textures[2] = {0, 0};
};

// The canvas of the product today: a QOpenGLWidget that Qt composes into the
// window's backing store.
class GlCanvas : public InputCanvas<QOpenGLWidget>
{
public:
    explicit GlCanvas(QWidget *parent) : InputCanvas(parent)
    {
        connect(this, &QOpenGLWidget::frameSwapped, this, [this] {
            logLine("frame,%lld,%lld", nowNs(), m_paintedInputNs);
#ifdef WGPU_EMBED_PRESENTATION_FEEDBACK
            // Qt composes this widget into the top-level surface and commits
            // that surface after the swap.
            if (m_feedbackFrame) {
                PresentationFeedback::instance()->commit(m_feedbackFrame, m_paintedNewestInputNs);
                m_feedbackFrame = 0;
            }
#endif
            m_paintedInputNs = 0;
        });
    }

protected:
    void requestFrame() override { update(); }

    void initializeGL() override
    {
        m_renderer.initialize(context()->extraFunctions());
        logLine("info,canvas gl %s", m_renderer.renderer());
    }

    void resizeGL(int, int) override
    {
        m_scene.resize(size(), devicePixelRatioF());
        m_renderer.resize(m_scene.ink);
    }

    void paintGL() override
    {
        m_paintedInputNs = m_scene.oldestInputNs;
        m_paintedNewestInputNs = m_scene.newestInputNs;
#ifdef WGPU_EMBED_PRESENTATION_FEEDBACK
        if (PresentationFeedback *feedback = PresentationFeedback::instance()) {
            m_feedbackFrame = feedback->request(waylandSurface(window()->windowHandle()));
        }
#endif
        m_renderer.paint(m_scene);
        m_scene.takeDirty();
    }

private:
    GlSceneRenderer m_renderer;
    qint64 m_paintedInputNs = 0;
    qint64 m_paintedNewestInputNs = 0;
    int m_feedbackFrame = 0;
};

// The candidate display path: a QWindow embedded with createWindowContainer.
// Qt gives it a native child window (a wl_subsurface on Wayland, a child HWND
// on Windows, a child NSView on macOS), and OpenGL draws into it directly,
// without Qt's composition of the top-level window.
class GlChildCanvas : public InputCanvas<QWindow>
{
public:
    GlChildCanvas() : InputCanvas(nullptr)
    {
        setSurfaceType(QSurface::OpenGLSurface);
        setFormat(QSurfaceFormat::defaultFormat());
    }

protected:
    void requestFrame() override
    {
        if (!isExposed()) {
            return;
        }
        if (m_drawing) {
            m_pending = true;
            return;
        }
        drawFrame();
    }

    void exposeEvent(QExposeEvent *) override
    {
        if (!isExposed()) {
            return;
        }
        resizeScene();
        drawFrame();
    }

    void resizeEvent(QResizeEvent *) override
    {
        resizeScene();
        requestFrame();
    }

private:
    void resizeScene()
    {
        if (size().isEmpty()) {
            return;
        }
        if (!m_scene.ink.isNull() && m_scene.ink.deviceIndependentSize() == QSizeF(size())
            && m_scene.ink.devicePixelRatio() == devicePixelRatio()) {
            return;
        }
        m_scene.resize(size(), devicePixelRatio());
    }

    // Makes the context current and rebuilds the textures when the scene
    // changed size. Returns false when the context cannot be used.
    bool makeCurrent()
    {
        if (!m_context) {
            m_context = new QOpenGLContext(this);
            m_context->setFormat(format());
            if (!m_context->create()) {
                logLine("info,canvas glchild context create failed");
                delete m_context;
                m_context = nullptr;
                return false;
            }
        }
        if (!m_context->makeCurrent(this)) {
            logLine("info,canvas glchild makeCurrent failed");
            return false;
        }
        if (!m_initialized) {
            m_renderer.initialize(m_context->extraFunctions());
            logLine("info,canvas glchild %s", m_renderer.renderer());
            m_initialized = true;
            m_textureSize = QSize();
        }
        if (m_textureSize != m_scene.ink.size()) {
            m_renderer.resize(m_scene.ink);
            m_textureSize = m_scene.ink.size();
        }
        return true;
    }

    void drawFrame()
    {
        while (isExposed() && !size().isEmpty()) {
            resizeScene();
            if (!makeCurrent()) {
                break;
            }
            m_drawing = true;
            const qint64 paintedInputNs = m_scene.oldestInputNs;
            // The default viewport is the window size at the first
            // makeCurrent; the window grows after that.
            m_context->functions()->glViewport(0, 0, m_scene.ink.width(), m_scene.ink.height());
            m_renderer.paint(m_scene);
            m_context->swapBuffers(this);
            m_drawing = false;
            logLine("frame,%lld,%lld", nowNs(), paintedInputNs);
            m_scene.takeDirty();
            if (!m_pending) {
                break;
            }
            m_pending = false;
        }
        if (m_context) {
            m_context->doneCurrent();
        }
    }

    QOpenGLContext *m_context = nullptr;
    GlSceneRenderer m_renderer;
    QSize m_textureSize;
    bool m_initialized = false;
    bool m_drawing = false;
    bool m_pending = false;
};


WGPUStringView view(const char *text)
{
    return WGPUStringView{text, WGPU_STRLEN};
}

QByteArray text(WGPUStringView message)
{
    return message.data ? QByteArray(message.data, message.length == WGPU_STRLEN ? qstrlen(message.data) : int(message.length))
                        : QByteArray();
}

const char *const k_shader = R"(
@group(0) @binding(0) var ink: texture_2d<f32>;
@group(0) @binding(1) var over: texture_2d<f32>;
@vertex fn vs(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {
    var p = array<vec2f, 3>(vec2f(-1.0, -1.0), vec2f(3.0, -1.0), vec2f(-1.0, 3.0));
    return vec4f(p[i], 0.0, 1.0);
}
@fragment fn fs(@builtin(position) position: vec4f) -> @location(0) vec4f {
    let c = vec2i(position.xy);
    let i = textureLoad(ink, c, 0);
    let o = textureLoad(over, c, 0);
    return vec4f(o.rgb + i.rgb * (1.0 - o.a), 1.0);
}
)";

// The candidate canvas: a native child widget whose window wgpu presents to
// directly (a wl_subsurface on Wayland, a child X window on X11).
class WgpuCanvas : public InputCanvas<QWidget>
{
public:
    WgpuCanvas(QWidget *parent, WGPUPresentMode presentMode) : InputCanvas(parent), m_presentMode(presentMode)
    {
        setAttribute(Qt::WA_NativeWindow);
        // Without it Qt's backing store also attaches buffers to the child
        // surface, and the compositor ends the connection on Wayland:
        // "Explicit Sync only supported on dmabuf buffers".
        setAttribute(Qt::WA_PaintOnScreen);
        setAttribute(Qt::WA_NoSystemBackground);
        setAttribute(Qt::WA_OpaquePaintEvent);
    }

    ~WgpuCanvas() override
    {
        if (m_surface) {
            wgpuSurfaceRelease(m_surface);
        }
    }

    QPaintEngine *paintEngine() const override { return nullptr; }

protected:
    void requestFrame() override
    {
        if (m_framePending) {
            return;
        }
        m_framePending = true;
        QMetaObject::invokeMethod(this, [this] { render(); }, Qt::QueuedConnection);
    }

    void paintEvent(QPaintEvent *) override
    {
        m_scene.inkDirty = m_scene.ink.rect();
        m_scene.overlayDirty = m_scene.overlay.rect();
        requestFrame();
    }

    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        m_scene.resize(size(), devicePixelRatioF());
        m_configured = false;
        requestFrame();
    }

private:
    bool ensureDevice()
    {
        if (m_device) {
            return true;
        }
        QWindow *window = windowHandle();
        if (!window || !window->handle()) {
            return false;
        }
        m_instance = wgpuCreateInstance(nullptr);
        WGPUSurfaceDescriptor surfaceDescriptor = WGPU_SURFACE_DESCRIPTOR_INIT;
        const QString platform = QGuiApplication::platformName();
#if defined(Q_OS_WIN)
        WGPUSurfaceSourceWindowsHWND hwnd = WGPU_SURFACE_SOURCE_WINDOWS_HWND_INIT;
        if (platform == QLatin1String("windows")) {
            hwnd.hinstance = GetModuleHandleW(nullptr);
            hwnd.hwnd = reinterpret_cast<void *>(winId());
            surfaceDescriptor.nextInChain = &hwnd.chain;
        } else
#elif defined(Q_OS_MACOS)
        WGPUSurfaceSourceMetalLayer metal = WGPU_SURFACE_SOURCE_METAL_LAYER_INIT;
        if (platform == QLatin1String("cocoa")) {
            metal.layer = wgpuEmbedMetalLayer(reinterpret_cast<void *>(winId()));
            surfaceDescriptor.nextInChain = &metal.chain;
        } else
#else
        WGPUSurfaceSourceWaylandSurface wayland = WGPU_SURFACE_SOURCE_WAYLAND_SURFACE_INIT;
        WGPUSurfaceSourceXlibWindow xlib = WGPU_SURFACE_SOURCE_XLIB_WINDOW_INIT;
        if (platform == QLatin1String("wayland")) {
            wayland.display = qApp->nativeInterface<QNativeInterface::QWaylandApplication>()->display();
            wayland.surface = QGuiApplication::platformNativeInterface()->nativeResourceForWindow("surface", window);
            surfaceDescriptor.nextInChain = &wayland.chain;
        } else if (platform == QLatin1String("xcb")) {
            xlib.display = qApp->nativeInterface<QNativeInterface::QX11Application>()->display();
            xlib.window = winId();
            surfaceDescriptor.nextInChain = &xlib.chain;
        } else
#endif
        {
            qFatal("unsupported platform %s", qPrintable(platform));
        }
        m_surface = wgpuInstanceCreateSurface(m_instance, &surfaceDescriptor);

        WGPURequestAdapterOptions adapterOptions = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
        adapterOptions.compatibleSurface = m_surface;
        // The GPU that drives the display, as the OpenGL canvas uses on a
        // machine with an integrated and a discrete GPU.
        adapterOptions.powerPreference = WGPUPowerPreference_LowPower;
        WGPURequestAdapterCallbackInfo adapterCallback = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
        adapterCallback.mode = WGPUCallbackMode_AllowSpontaneous;
        adapterCallback.callback = [](WGPURequestAdapterStatus status, WGPUAdapter adapter, WGPUStringView message,
                                      void *userdata, void *) {
            if (status != WGPURequestAdapterStatus_Success) {
                qFatal("no adapter: %s", text(message).constData());
            }
            *static_cast<WGPUAdapter *>(userdata) = adapter;
        };
        adapterCallback.userdata1 = &m_adapter;
        wgpuInstanceRequestAdapter(m_instance, &adapterOptions, adapterCallback);
        while (!m_adapter) {
            wgpuInstanceProcessEvents(m_instance);
        }
        WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
        wgpuAdapterGetInfo(m_adapter, &info);
        logLine("info,canvas wgpu %s %s backend %d", text(info.device).constData(), text(info.description).constData(),
                int(info.backendType));
        wgpuAdapterInfoFreeMembers(info);

        WGPUDeviceDescriptor deviceDescriptor = WGPU_DEVICE_DESCRIPTOR_INIT;
        deviceDescriptor.uncapturedErrorCallbackInfo.callback = [](WGPUDevice const *, WGPUErrorType type,
                                                                   WGPUStringView message, void *, void *) {
            qFatal("wgpu error %d: %s", int(type), text(message).constData());
        };
        WGPURequestDeviceCallbackInfo deviceCallback = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
        deviceCallback.mode = WGPUCallbackMode_AllowSpontaneous;
        deviceCallback.callback = [](WGPURequestDeviceStatus status, WGPUDevice device, WGPUStringView message,
                                     void *userdata, void *) {
            if (status != WGPURequestDeviceStatus_Success) {
                qFatal("no device: %s", text(message).constData());
            }
            *static_cast<WGPUDevice *>(userdata) = device;
        };
        deviceCallback.userdata1 = &m_device;
        wgpuAdapterRequestDevice(m_adapter, &deviceDescriptor, deviceCallback);
        while (!m_device) {
            wgpuInstanceProcessEvents(m_instance);
        }
        m_queue = wgpuDeviceGetQueue(m_device);
        // Polls the device every 0.5 ms so that work-done callbacks fire
        // close to the time the GPU finishes. The poll does not wait: a
        // waiting wgpuDevicePoll holds the device's snatch and fence locks
        // until the GPU finishes, and wgpuSurfacePresent takes both for
        // writing, so a waiting poll blocks the main thread in present.
        std::thread([device = m_device] {
            for (;;) {
                wgpuDevicePoll(device, false, nullptr);
                std::this_thread::sleep_for(std::chrono::microseconds(500));
            }
        }).detach();

        WGPUSurfaceCapabilities capabilities = WGPU_SURFACE_CAPABILITIES_INIT;
        wgpuSurfaceGetCapabilities(m_surface, m_adapter, &capabilities);
        m_format = capabilities.formats[0];
        for (size_t i = 0; i < capabilities.formatCount; ++i) {
            if (capabilities.formats[i] == WGPUTextureFormat_BGRA8Unorm) {
                m_format = WGPUTextureFormat_BGRA8Unorm;
            }
        }
        bool presentModeSupported = false;
        QByteArray presentModes;
        for (size_t i = 0; i < capabilities.presentModeCount; ++i) {
            presentModeSupported |= capabilities.presentModes[i] == m_presentMode;
            presentModes += ' ' + QByteArray::number(int(capabilities.presentModes[i]));
        }
        logLine("info,supported present modes%s", presentModes.constData());
        if (!presentModeSupported) {
            qFatal("present mode %d is not supported by this surface", int(m_presentMode));
        }
        m_alphaMode = capabilities.alphaModes[0];
        wgpuSurfaceCapabilitiesFreeMembers(capabilities);
        logLine("info,surface format %d present mode %d alpha mode %d", int(m_format), int(m_presentMode),
                int(m_alphaMode));

        WGPUShaderSourceWGSL wgsl = WGPU_SHADER_SOURCE_WGSL_INIT;
        wgsl.code = view(k_shader);
        WGPUShaderModuleDescriptor shaderDescriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        shaderDescriptor.nextInChain = &wgsl.chain;
        WGPUShaderModule shader = wgpuDeviceCreateShaderModule(m_device, &shaderDescriptor);

        WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
        target.format = m_format;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = shader;
        fragment.entryPoint = view("fs");
        fragment.targetCount = 1;
        fragment.targets = &target;
        WGPURenderPipelineDescriptor pipelineDescriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        pipelineDescriptor.vertex.module = shader;
        pipelineDescriptor.vertex.entryPoint = view("vs");
        pipelineDescriptor.fragment = &fragment;
        m_pipeline = wgpuDeviceCreateRenderPipeline(m_device, &pipelineDescriptor);
        wgpuShaderModuleRelease(shader);
        return true;
    }

    void configure()
    {
        WGPUSurfaceConfiguration configuration = WGPU_SURFACE_CONFIGURATION_INIT;
        configuration.device = m_device;
        configuration.format = m_format;
        configuration.usage = WGPUTextureUsage_RenderAttachment;
        configuration.width = uint32_t(m_scene.ink.width());
        configuration.height = uint32_t(m_scene.ink.height());
        configuration.alphaMode = m_alphaMode;
        configuration.presentMode = m_presentMode;
        wgpuSurfaceConfigure(m_surface, &configuration);

        for (WGPUTexture &texture : m_textures) {
            if (texture) {
                wgpuTextureRelease(texture);
            }
            WGPUTextureDescriptor descriptor = WGPU_TEXTURE_DESCRIPTOR_INIT;
            descriptor.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
            descriptor.size = {configuration.width, configuration.height, 1};
            descriptor.format = WGPUTextureFormat_BGRA8Unorm;
            texture = wgpuDeviceCreateTexture(m_device, &descriptor);
        }
        WGPUBindGroupEntry entries[2] = {WGPU_BIND_GROUP_ENTRY_INIT, WGPU_BIND_GROUP_ENTRY_INIT};
        WGPUTextureView views[2];
        for (int i = 0; i < 2; ++i) {
            views[i] = wgpuTextureCreateView(m_textures[i], nullptr);
            entries[i].binding = uint32_t(i);
            entries[i].textureView = views[i];
        }
        if (m_bindGroup) {
            wgpuBindGroupRelease(m_bindGroup);
        }
        WGPUBindGroupLayout layout = wgpuRenderPipelineGetBindGroupLayout(m_pipeline, 0);
        WGPUBindGroupDescriptor bindGroupDescriptor = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
        bindGroupDescriptor.layout = layout;
        bindGroupDescriptor.entryCount = 2;
        bindGroupDescriptor.entries = entries;
        m_bindGroup = wgpuDeviceCreateBindGroup(m_device, &bindGroupDescriptor);
        wgpuBindGroupLayoutRelease(layout);
        for (WGPUTextureView textureView : views) {
            wgpuTextureViewRelease(textureView);
        }
        m_scene.inkDirty = m_scene.ink.rect();
        m_scene.overlayDirty = m_scene.overlay.rect();
        m_configured = true;
    }

    void upload(WGPUTexture texture, const QImage &image, const QRect &dirty)
    {
        if (dirty.isEmpty()) {
            return;
        }
        WGPUTexelCopyTextureInfo destination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
        destination.texture = texture;
        destination.origin = {uint32_t(dirty.x()), uint32_t(dirty.y()), 0};
        WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
        layout.bytesPerRow = uint32_t(image.bytesPerLine());
        layout.rowsPerImage = uint32_t(dirty.height());
        const WGPUExtent3D extent = {uint32_t(dirty.width()), uint32_t(dirty.height()), 1};
        const size_t bytes = size_t(dirty.height() - 1) * image.bytesPerLine() + size_t(dirty.width()) * 4;
        wgpuQueueWriteTexture(m_queue, &destination, image.constScanLine(dirty.y()) + dirty.x() * 4, bytes, &layout,
                              &extent);
    }

    void render()
    {
        m_framePending = false;
        const qint64 startNs = nowNs();
        if (m_scene.ink.isNull() || !ensureDevice()) {
            return;
        }
        if (!m_configured) {
            configure();
        }
        WGPUSurfaceTexture current = WGPU_SURFACE_TEXTURE_INIT;
        wgpuSurfaceGetCurrentTexture(m_surface, &current);
        const qint64 acquiredNs = nowNs();
        if (current.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal
            && current.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal) {
            logLine("info,surface texture status %d", int(current.status));
            if (current.texture) {
                wgpuTextureRelease(current.texture);
            }
            if (current.status == WGPUSurfaceGetCurrentTextureStatus_Occluded) {
                // macOS reports a covered window; draw again once it may show.
                QTimer::singleShot(100, this, [this] { requestFrame(); });
                return;
            }
            m_configured = false;
            requestFrame();
            return;
        }
        upload(m_textures[0], m_scene.ink, m_scene.inkDirty);
        upload(m_textures[1], m_scene.overlay, m_scene.overlayDirty);
        const qint64 shownInputNs = m_scene.oldestInputNs;
        const qint64 newestInputNs = m_scene.newestInputNs;
        m_scene.takeDirty();

        WGPUTextureView target = wgpuTextureCreateView(current.texture, nullptr);
        WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(m_device, nullptr);
        WGPURenderPassColorAttachment attachment = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
        attachment.view = target;
        attachment.loadOp = WGPULoadOp_Clear;
        attachment.storeOp = WGPUStoreOp_Store;
        attachment.clearValue = {1, 1, 1, 1};
        WGPURenderPassDescriptor pass = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
        pass.colorAttachmentCount = 1;
        pass.colorAttachments = &attachment;
        WGPURenderPassEncoder encoderPass = wgpuCommandEncoderBeginRenderPass(encoder, &pass);
        wgpuRenderPassEncoderSetPipeline(encoderPass, m_pipeline);
        wgpuRenderPassEncoderSetBindGroup(encoderPass, 0, m_bindGroup, 0, nullptr);
        wgpuRenderPassEncoderDraw(encoderPass, 3, 1, 0, 0);
        wgpuRenderPassEncoderEnd(encoderPass);
        wgpuRenderPassEncoderRelease(encoderPass);
        WGPUCommandBuffer commands = wgpuCommandEncoderFinish(encoder, nullptr);
        wgpuQueueSubmit(m_queue, 1, &commands);
        const qint64 submittedNs = nowNs();
#ifdef WGPU_EMBED_PRESENTATION_FEEDBACK
        PresentationFeedback *feedback = PresentationFeedback::instance();
        const int feedbackFrame = feedback ? feedback->request(waylandSurface(windowHandle())) : 0;
#else
        const int feedbackFrame = 0;
#endif
        // gpudone,<frame>,<time_ns>: when the GPU finished this frame's
        // commands; the poll thread fires the callback.
        WGPUQueueWorkDoneCallbackInfo done = WGPU_QUEUE_WORK_DONE_CALLBACK_INFO_INIT;
        done.mode = WGPUCallbackMode_AllowSpontaneous;
        done.callback = [](WGPUQueueWorkDoneStatus, WGPUStringView, void *frame, void *) {
            logLine("gpudone,%d,%lld", int(intptr_t(frame)), nowNs());
        };
        done.userdata1 = reinterpret_cast<void *>(intptr_t(feedbackFrame));
        wgpuQueueOnSubmittedWorkDone(m_queue, done);
        wgpuSurfacePresent(m_surface);
        flushCoreAnimation();
        const qint64 presentedNs = nowNs();
        logLine("frame,%lld,%lld", presentedNs, shownInputNs);
        // render,<frame>,<start>,<acquired>,<submitted>,<present returned>
        logLine("render,%d,%lld,%lld,%lld,%lld", feedbackFrame, startNs, acquiredNs, submittedNs, presentedNs);
#ifdef WGPU_EMBED_PRESENTATION_FEEDBACK
        if (feedback) {
            feedback->commit(feedbackFrame, newestInputNs);
        }
#endif
        wgpuCommandBufferRelease(commands);
        wgpuCommandEncoderRelease(encoder);
        wgpuTextureViewRelease(target);
        wgpuTextureRelease(current.texture);
    }

    WGPUPresentMode m_presentMode;
    WGPUInstance m_instance = nullptr;
    WGPUSurface m_surface = nullptr;
    WGPUAdapter m_adapter = nullptr;
    WGPUDevice m_device = nullptr;
    WGPUQueue m_queue = nullptr;
    WGPUTextureFormat m_format = WGPUTextureFormat_Undefined;
    WGPUCompositeAlphaMode m_alphaMode = WGPUCompositeAlphaMode_Auto;
    WGPURenderPipeline m_pipeline = nullptr;
    WGPUBindGroup m_bindGroup = nullptr;
    WGPUTexture m_textures[2] = {nullptr, nullptr};
    bool m_configured = false;
    bool m_framePending = false;
};

// The compose shaders (compose.vert, compose.frag), compiled by
// qt_add_shaders, or by qsb in the Windows cross-build (build-windows.sh).
QShader composeShader(const QString &name)
{
    QFile file(QStringLiteral(":/") + name + QStringLiteral(".qsb"));
    if (!file.open(QIODevice::ReadOnly)) {
        qFatal("no shader %s", qPrintable(name));
    }
    return QShader::fromSerialized(file.readAll());
}

#ifdef WGPU_EMBED_VULKAN
#define VK_CHECK(call)                                                                                                 \
    do {                                                                                                               \
        const VkResult result_ = (call);                                                                               \
        if (result_ != VK_SUCCESS) {                                                                                   \
            qFatal("%s failed: %d", #call, int(result_));                                                              \
        }                                                                                                              \
    } while (0)

QByteArray spirv(const QString &name)
{
    const QByteArray code = composeShader(name).shader(QShaderKey(QShader::SpirvShader, QShaderVersion(100))).shader();
    if (code.isEmpty()) {
        qFatal("no SPIR-V in %s", qPrintable(name));
    }
    return code;
}

// A native child widget whose Wayland surface the application presents to
// with its own Vulkan swapchain, without wgpu in between. The work per frame
// is that of the wgpu canvas: the changed rectangles of the two CPU images go
// through a staging buffer into two textures, and one draw composes them.
// When the surface supports VK_EXT_present_timing, the driver's time of
// every present stage the surface reports is written as
//   vktiming,<frame>,<stage bit>,<time ns>,<time domain>,<complete>
// to compare with the presented line of wp_presentation; the frame is the
// present ID.
class VulkanCanvas : public InputCanvas<QWidget>
{
public:
    VulkanCanvas(QWidget *parent, VkPresentModeKHR presentMode) : InputCanvas(parent), m_presentMode(presentMode)
    {
        setAttribute(Qt::WA_NativeWindow);
        setAttribute(Qt::WA_PaintOnScreen);
        setAttribute(Qt::WA_NoSystemBackground);
        setAttribute(Qt::WA_OpaquePaintEvent);
    }

    QPaintEngine *paintEngine() const override { return nullptr; }

protected:
    void requestFrame() override
    {
        if (m_framePending) {
            return;
        }
        m_framePending = true;
        QMetaObject::invokeMethod(this, [this] { render(); }, Qt::QueuedConnection);
    }

    void paintEvent(QPaintEvent *) override
    {
        m_scene.inkDirty = m_scene.ink.rect();
        m_scene.overlayDirty = m_scene.overlay.rect();
        requestFrame();
    }

    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        m_scene.resize(size(), devicePixelRatioF());
        m_configured = false;
        requestFrame();
    }

private:
    static constexpr int k_slots = 2;
    static constexpr VkFormat k_format = VK_FORMAT_B8G8R8A8_UNORM;

    struct Slot {
        VkCommandBuffer commands = VK_NULL_HANDLE;
        VkFence fence = VK_NULL_HANDLE;
        VkSemaphore acquired = VK_NULL_HANDLE;
        VkBuffer staging = VK_NULL_HANDLE;
        VkDeviceMemory stagingMemory = VK_NULL_HANDLE;
        uchar *mapped = nullptr;
    };

    uint32_t memoryType(uint32_t bits, VkMemoryPropertyFlags flags) const
    {
        VkPhysicalDeviceMemoryProperties properties;
        vkGetPhysicalDeviceMemoryProperties(m_physical, &properties);
        for (uint32_t i = 0; i < properties.memoryTypeCount; ++i) {
            if ((bits & (1u << i)) && (properties.memoryTypes[i].propertyFlags & flags) == flags) {
                return i;
            }
        }
        qFatal("no memory type %x", unsigned(flags));
    }

    VkDeviceMemory allocate(const VkMemoryRequirements &requirements, VkMemoryPropertyFlags flags) const
    {
        VkMemoryAllocateInfo info{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        info.allocationSize = requirements.size;
        info.memoryTypeIndex = memoryType(requirements.memoryTypeBits, flags);
        VkDeviceMemory memory;
        VK_CHECK(vkAllocateMemory(m_device, &info, nullptr, &memory));
        return memory;
    }

    VkShaderModule shaderModule(const QString &name) const
    {
        const QByteArray code = spirv(name);
        VkShaderModuleCreateInfo info{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        info.codeSize = size_t(code.size());
        info.pCode = reinterpret_cast<const uint32_t *>(code.constData());
        VkShaderModule module;
        VK_CHECK(vkCreateShaderModule(m_device, &info, nullptr, &module));
        return module;
    }

    bool ensureDevice()
    {
        if (m_device) {
            return true;
        }
        QWindow *window = windowHandle();
        if (!window || !window->handle()) {
            return false;
        }
        if (QGuiApplication::platformName() != QLatin1String("wayland")) {
            qFatal("the vulkan canvas supports only the wayland platform");
        }
        const char *instanceExtensions[] = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WAYLAND_SURFACE_EXTENSION_NAME,
                                            VK_KHR_GET_SURFACE_CAPABILITIES_2_EXTENSION_NAME};
        VkApplicationInfo application{VK_STRUCTURE_TYPE_APPLICATION_INFO};
        application.apiVersion = VK_API_VERSION_1_1;
        VkInstanceCreateInfo instanceInfo{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
        instanceInfo.pApplicationInfo = &application;
        instanceInfo.enabledExtensionCount = 3;
        instanceInfo.ppEnabledExtensionNames = instanceExtensions;
        VK_CHECK(vkCreateInstance(&instanceInfo, nullptr, &m_instance));

        VkWaylandSurfaceCreateInfoKHR surfaceInfo{VK_STRUCTURE_TYPE_WAYLAND_SURFACE_CREATE_INFO_KHR};
        surfaceInfo.display = qApp->nativeInterface<QNativeInterface::QWaylandApplication>()->display();
        surfaceInfo.surface = waylandSurface(window);
        VK_CHECK(vkCreateWaylandSurfaceKHR(m_instance, &surfaceInfo, nullptr, &m_surface));

        // The integrated GPU that drives the display, as the wgpu canvas
        // chooses with the low-power preference.
        uint32_t count = 0;
        vkEnumeratePhysicalDevices(m_instance, &count, nullptr);
        std::vector<VkPhysicalDevice> devices(count);
        vkEnumeratePhysicalDevices(m_instance, &count, devices.data());
        int bestScore = -1;
        for (VkPhysicalDevice device : devices) {
            uint32_t familyCount = 0;
            vkGetPhysicalDeviceQueueFamilyProperties(device, &familyCount, nullptr);
            std::vector<VkQueueFamilyProperties> families(familyCount);
            vkGetPhysicalDeviceQueueFamilyProperties(device, &familyCount, families.data());
            for (uint32_t family = 0; family < familyCount; ++family) {
                VkBool32 present = VK_FALSE;
                vkGetPhysicalDeviceSurfaceSupportKHR(device, family, m_surface, &present);
                if (!present || !(families[family].queueFlags & VK_QUEUE_GRAPHICS_BIT)) {
                    continue;
                }
                VkPhysicalDeviceProperties properties;
                vkGetPhysicalDeviceProperties(device, &properties);
                const int score = properties.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2 : 1;
                if (score > bestScore) {
                    bestScore = score;
                    m_physical = device;
                    m_family = family;
                }
                break;
            }
        }
        if (!m_physical) {
            qFatal("no Vulkan device presents to this surface");
        }
        VkPhysicalDeviceProperties properties;
        vkGetPhysicalDeviceProperties(m_physical, &properties);

        vkEnumerateDeviceExtensionProperties(m_physical, nullptr, &count, nullptr);
        std::vector<VkExtensionProperties> available(count);
        vkEnumerateDeviceExtensionProperties(m_physical, nullptr, &count, available.data());
        auto has = [&available](const char *name) {
            for (const VkExtensionProperties &extension : available) {
                if (strcmp(extension.extensionName, name) == 0) {
                    return true;
                }
            }
            return false;
        };
        logLine("info,canvas vulkan %s api %u.%u driver %u, present timing extensions:%s%s%s%s", properties.deviceName,
                VK_API_VERSION_MAJOR(properties.apiVersion), VK_API_VERSION_MINOR(properties.apiVersion),
                properties.driverVersion, has("VK_GOOGLE_display_timing") ? " VK_GOOGLE_display_timing" : "",
                has("VK_EXT_present_timing") ? " VK_EXT_present_timing" : "",
                has("VK_KHR_present_id") ? " VK_KHR_present_id" : "",
                has("VK_KHR_present_wait") ? " VK_KHR_present_wait" : "");
        std::vector<const char *> deviceExtensions = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
        // VK_EXT_present_timing needs the surface's support and the
        // presentTiming and presentId2 features.
        VkPresentTimingSurfaceCapabilitiesEXT timingCapabilities{
            VK_STRUCTURE_TYPE_PRESENT_TIMING_SURFACE_CAPABILITIES_EXT};
        VkSurfaceCapabilities2KHR surfaceCapabilities{VK_STRUCTURE_TYPE_SURFACE_CAPABILITIES_2_KHR};
        surfaceCapabilities.pNext = &timingCapabilities;
        VkPhysicalDeviceSurfaceInfo2KHR surfaceQuery{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_SURFACE_INFO_2_KHR};
        surfaceQuery.surface = m_surface;
        VkPhysicalDevicePresentTimingFeaturesEXT timingFeatures{
            VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_TIMING_FEATURES_EXT};
        VkPhysicalDevicePresentId2FeaturesKHR id2Features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PRESENT_ID_2_FEATURES_KHR};
        timingFeatures.pNext = &id2Features;
        VkPhysicalDeviceFeatures2 features{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
        features.pNext = &timingFeatures;
        if (has(VK_EXT_PRESENT_TIMING_EXTENSION_NAME) && has(VK_KHR_PRESENT_ID_2_EXTENSION_NAME)) {
            VK_CHECK(vkGetPhysicalDeviceSurfaceCapabilities2KHR(m_physical, &surfaceQuery, &surfaceCapabilities));
            vkGetPhysicalDeviceFeatures2(m_physical, &features);
            logLine("info,vulkan present timing: surface %u absolute %u relative %u stages 0x%x, features "
                    "timing %u id2 %u",
                    timingCapabilities.presentTimingSupported, timingCapabilities.presentAtAbsoluteTimeSupported,
                    timingCapabilities.presentAtRelativeTimeSupported, timingCapabilities.presentStageQueries,
                    timingFeatures.presentTiming, id2Features.presentId2);
        }
        const bool presentTiming = timingCapabilities.presentTimingSupported && timingFeatures.presentTiming
            && id2Features.presentId2 && timingCapabilities.presentStageQueries;
        if (presentTiming) {
            deviceExtensions.push_back(VK_EXT_PRESENT_TIMING_EXTENSION_NAME);
            deviceExtensions.push_back(VK_KHR_PRESENT_ID_2_EXTENSION_NAME);
            m_presentStages = timingCapabilities.presentStageQueries;
            // Only the two features this canvas uses.
            timingFeatures.presentAtAbsoluteTime = timingFeatures.presentAtRelativeTime = VK_FALSE;
            id2Features.pNext = nullptr;
        }
        const float priority = 1;
        VkDeviceQueueCreateInfo queueInfo{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
        queueInfo.queueFamilyIndex = m_family;
        queueInfo.queueCount = 1;
        queueInfo.pQueuePriorities = &priority;
        VkDeviceCreateInfo deviceInfo{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
        deviceInfo.queueCreateInfoCount = 1;
        deviceInfo.pQueueCreateInfos = &queueInfo;
        deviceInfo.enabledExtensionCount = uint32_t(deviceExtensions.size());
        deviceInfo.ppEnabledExtensionNames = deviceExtensions.data();
        if (presentTiming) {
            features.features = {};
            deviceInfo.pNext = &features;
        }
        VK_CHECK(vkCreateDevice(m_physical, &deviceInfo, nullptr, &m_device));
        vkGetDeviceQueue(m_device, m_family, 0, &m_queue);
        if (presentTiming) {
            m_pastTiming = reinterpret_cast<PFN_vkGetPastPresentationTimingEXT>(
                vkGetDeviceProcAddr(m_device, "vkGetPastPresentationTimingEXT"));
            m_setTimingQueueSize = reinterpret_cast<PFN_vkSetSwapchainPresentTimingQueueSizeEXT>(
                vkGetDeviceProcAddr(m_device, "vkSetSwapchainPresentTimingQueueSizeEXT"));
            m_timeDomains = reinterpret_cast<PFN_vkGetSwapchainTimeDomainPropertiesEXT>(
                vkGetDeviceProcAddr(m_device, "vkGetSwapchainTimeDomainPropertiesEXT"));
        }

        VkCommandPoolCreateInfo poolInfo{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        poolInfo.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        poolInfo.queueFamilyIndex = m_family;
        VK_CHECK(vkCreateCommandPool(m_device, &poolInfo, nullptr, &m_pool));
        for (Slot &slot : m_slots) {
            VkCommandBufferAllocateInfo allocateInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
            allocateInfo.commandPool = m_pool;
            allocateInfo.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
            allocateInfo.commandBufferCount = 1;
            VK_CHECK(vkAllocateCommandBuffers(m_device, &allocateInfo, &slot.commands));
            VkFenceCreateInfo fenceInfo{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
            fenceInfo.flags = VK_FENCE_CREATE_SIGNALED_BIT;
            VK_CHECK(vkCreateFence(m_device, &fenceInfo, nullptr, &slot.fence));
            VkSemaphoreCreateInfo semaphoreInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            VK_CHECK(vkCreateSemaphore(m_device, &semaphoreInfo, nullptr, &slot.acquired));
        }

        VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        samplerInfo.magFilter = samplerInfo.minFilter = VK_FILTER_NEAREST;
        samplerInfo.addressModeU = samplerInfo.addressModeV = samplerInfo.addressModeW =
            VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        VK_CHECK(vkCreateSampler(m_device, &samplerInfo, nullptr, &m_sampler));
        VkDescriptorSetLayoutBinding bindings[2] = {};
        for (int i = 0; i < 2; ++i) {
            bindings[i].binding = uint32_t(i + 1);
            bindings[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            bindings[i].descriptorCount = 1;
            bindings[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
        }
        VkDescriptorSetLayoutCreateInfo setLayoutInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        setLayoutInfo.bindingCount = 2;
        setLayoutInfo.pBindings = bindings;
        VK_CHECK(vkCreateDescriptorSetLayout(m_device, &setLayoutInfo, nullptr, &m_setLayout));
        VkDescriptorPoolSize poolSize{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2};
        VkDescriptorPoolCreateInfo descriptorPoolInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        descriptorPoolInfo.maxSets = 1;
        descriptorPoolInfo.poolSizeCount = 1;
        descriptorPoolInfo.pPoolSizes = &poolSize;
        VK_CHECK(vkCreateDescriptorPool(m_device, &descriptorPoolInfo, nullptr, &m_descriptorPool));
        VkDescriptorSetAllocateInfo setInfo{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        setInfo.descriptorPool = m_descriptorPool;
        setInfo.descriptorSetCount = 1;
        setInfo.pSetLayouts = &m_setLayout;
        VK_CHECK(vkAllocateDescriptorSets(m_device, &setInfo, &m_set));
        VkPipelineLayoutCreateInfo layoutInfo{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        layoutInfo.setLayoutCount = 1;
        layoutInfo.pSetLayouts = &m_setLayout;
        VK_CHECK(vkCreatePipelineLayout(m_device, &layoutInfo, nullptr, &m_pipelineLayout));

        VkAttachmentDescription attachment{};
        attachment.format = k_format;
        attachment.samples = VK_SAMPLE_COUNT_1_BIT;
        attachment.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        attachment.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        attachment.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        attachment.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        attachment.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        VkAttachmentReference reference{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription subpass{};
        subpass.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        subpass.colorAttachmentCount = 1;
        subpass.pColorAttachments = &reference;
        // The layout change of the acquired image waits for the acquire
        // semaphore, which the submit waits for at this stage.
        VkSubpassDependency dependency{};
        dependency.srcSubpass = VK_SUBPASS_EXTERNAL;
        dependency.dstSubpass = 0;
        dependency.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependency.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dependency.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        VkRenderPassCreateInfo renderPassInfo{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        renderPassInfo.attachmentCount = 1;
        renderPassInfo.pAttachments = &attachment;
        renderPassInfo.subpassCount = 1;
        renderPassInfo.pSubpasses = &subpass;
        renderPassInfo.dependencyCount = 1;
        renderPassInfo.pDependencies = &dependency;
        VK_CHECK(vkCreateRenderPass(m_device, &renderPassInfo, nullptr, &m_renderPass));

        VkShaderModule vertex = shaderModule(QStringLiteral("compose.vert"));
        VkShaderModule fragment = shaderModule(QStringLiteral("compose.frag"));
        VkPipelineShaderStageCreateInfo stages[2] = {{VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO},
                                                     {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO}};
        stages[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
        stages[0].module = vertex;
        stages[0].pName = "main";
        stages[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
        stages[1].module = fragment;
        stages[1].pName = "main";
        VkPipelineVertexInputStateCreateInfo vertexInput{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo assembly{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        assembly.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo viewport{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        viewport.viewportCount = 1;
        viewport.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo raster{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        raster.polygonMode = VK_POLYGON_MODE_FILL;
        raster.cullMode = VK_CULL_MODE_NONE;
        raster.lineWidth = 1;
        VkPipelineMultisampleStateCreateInfo multisample{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        multisample.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
        VkPipelineColorBlendAttachmentState blendAttachment{};
        blendAttachment.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT
            | VK_COLOR_COMPONENT_B_BIT | VK_COLOR_COMPONENT_A_BIT;
        VkPipelineColorBlendStateCreateInfo blend{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        blend.attachmentCount = 1;
        blend.pAttachments = &blendAttachment;
        const VkDynamicState dynamicStates[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dynamic{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dynamic.dynamicStateCount = 2;
        dynamic.pDynamicStates = dynamicStates;
        VkGraphicsPipelineCreateInfo pipelineInfo{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        pipelineInfo.stageCount = 2;
        pipelineInfo.pStages = stages;
        pipelineInfo.pVertexInputState = &vertexInput;
        pipelineInfo.pInputAssemblyState = &assembly;
        pipelineInfo.pViewportState = &viewport;
        pipelineInfo.pRasterizationState = &raster;
        pipelineInfo.pMultisampleState = &multisample;
        pipelineInfo.pColorBlendState = &blend;
        pipelineInfo.pDynamicState = &dynamic;
        pipelineInfo.layout = m_pipelineLayout;
        pipelineInfo.renderPass = m_renderPass;
        VK_CHECK(vkCreateGraphicsPipelines(m_device, VK_NULL_HANDLE, 1, &pipelineInfo, nullptr, &m_pipeline));
        vkDestroyShaderModule(m_device, vertex, nullptr);
        vkDestroyShaderModule(m_device, fragment, nullptr);
        return true;
    }

    void releaseSwapchainResources()
    {
        for (VkFramebuffer framebuffer : m_framebuffers) {
            vkDestroyFramebuffer(m_device, framebuffer, nullptr);
        }
        for (VkImageView view : m_imageViews) {
            vkDestroyImageView(m_device, view, nullptr);
        }
        for (VkSemaphore semaphore : m_rendered) {
            vkDestroySemaphore(m_device, semaphore, nullptr);
        }
        m_framebuffers.clear();
        m_imageViews.clear();
        m_rendered.clear();
        for (int i = 0; i < 2; ++i) {
            if (m_textureViews[i]) {
                vkDestroyImageView(m_device, m_textureViews[i], nullptr);
                vkDestroyImage(m_device, m_textures[i], nullptr);
                vkFreeMemory(m_device, m_textureMemory[i], nullptr);
                m_textureViews[i] = VK_NULL_HANDLE;
            }
        }
        for (Slot &slot : m_slots) {
            if (slot.staging) {
                vkDestroyBuffer(m_device, slot.staging, nullptr);
                vkFreeMemory(m_device, slot.stagingMemory, nullptr);
                slot.staging = VK_NULL_HANDLE;
            }
        }
    }

    void configure()
    {
        vkDeviceWaitIdle(m_device);
        releaseSwapchainResources();
        m_extent = {uint32_t(m_scene.ink.width()), uint32_t(m_scene.ink.height())};

        VkSurfaceCapabilitiesKHR capabilities;
        VK_CHECK(vkGetPhysicalDeviceSurfaceCapabilitiesKHR(m_physical, m_surface, &capabilities));
        uint32_t count = 0;
        vkGetPhysicalDeviceSurfacePresentModesKHR(m_physical, m_surface, &count, nullptr);
        std::vector<VkPresentModeKHR> modes(count);
        vkGetPhysicalDeviceSurfacePresentModesKHR(m_physical, m_surface, &count, modes.data());
        QByteArray modeList;
        bool supported = false;
        for (VkPresentModeKHR mode : modes) {
            modeList += ' ' + QByteArray::number(int(mode));
            supported |= mode == m_presentMode;
        }
        // The image count of wgpu-hal's Vulkan swapchain with its default
        // maximum frame latency of 2: three images.
        uint32_t images = qMax(capabilities.minImageCount, 3u);
        if (capabilities.maxImageCount) {
            images = qMin(images, capabilities.maxImageCount);
        }
        logLine("info,vulkan present modes%s, chosen %d, images %u (min %u max %u)", modeList.constData(),
                int(m_presentMode), images, capabilities.minImageCount, capabilities.maxImageCount);
        if (!supported) {
            qFatal("present mode %d is not supported by this surface", int(m_presentMode));
        }

        VkSwapchainCreateInfoKHR swapchainInfo{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
        swapchainInfo.surface = m_surface;
        swapchainInfo.minImageCount = images;
        swapchainInfo.imageFormat = k_format;
        swapchainInfo.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
        swapchainInfo.imageExtent = m_extent;
        swapchainInfo.imageArrayLayers = 1;
        swapchainInfo.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT;
        swapchainInfo.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
        swapchainInfo.preTransform = VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR;
        swapchainInfo.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
        swapchainInfo.presentMode = m_presentMode;
        swapchainInfo.clipped = VK_TRUE;
        swapchainInfo.oldSwapchain = m_swapchain;
        if (m_pastTiming) {
            swapchainInfo.flags = VK_SWAPCHAIN_CREATE_PRESENT_TIMING_BIT_EXT | VK_SWAPCHAIN_CREATE_PRESENT_ID_2_BIT_KHR;
        }
        VkSwapchainKHR swapchain;
        VK_CHECK(vkCreateSwapchainKHR(m_device, &swapchainInfo, nullptr, &swapchain));
        if (m_swapchain) {
            vkDestroySwapchainKHR(m_device, m_swapchain, nullptr);
        }
        m_swapchain = swapchain;
        if (m_pastTiming) {
            VK_CHECK(m_setTimingQueueSize(m_device, m_swapchain, 64));
            // The time domain the stage times come in: CLOCK_MONOTONIC, the
            // clock of wp_presentation on this compositor, when offered.
            VkSwapchainTimeDomainPropertiesEXT domains{VK_STRUCTURE_TYPE_SWAPCHAIN_TIME_DOMAIN_PROPERTIES_EXT};
            uint64_t counter = 0;
            VK_CHECK(m_timeDomains(m_device, m_swapchain, &domains, &counter));
            std::vector<VkTimeDomainKHR> kinds(domains.timeDomainCount);
            std::vector<uint64_t> ids(domains.timeDomainCount);
            domains.pTimeDomains = kinds.data();
            domains.pTimeDomainIds = ids.data();
            VK_CHECK(m_timeDomains(m_device, m_swapchain, &domains, &counter));
            QByteArray list;
            m_timeDomainId = ids.empty() ? 0 : ids[0];
            for (uint32_t i = 0; i < domains.timeDomainCount; ++i) {
                list += ' ' + QByteArray::number(int(kinds[i])) + '/' + QByteArray::number(qulonglong(ids[i]));
                if (kinds[i] == VK_TIME_DOMAIN_CLOCK_MONOTONIC_KHR) {
                    m_timeDomainId = ids[i];
                }
            }
            logLine("info,vulkan time domains (kind/id)%s, chosen id %llu", list.constData(),
                    static_cast<unsigned long long>(m_timeDomainId));
        }

        vkGetSwapchainImagesKHR(m_device, m_swapchain, &count, nullptr);
        std::vector<VkImage> swapchainImages(count);
        vkGetSwapchainImagesKHR(m_device, m_swapchain, &count, swapchainImages.data());
        for (VkImage image : swapchainImages) {
            m_imageViews.push_back(imageView(image));
            VkFramebufferCreateInfo framebufferInfo{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            framebufferInfo.renderPass = m_renderPass;
            framebufferInfo.attachmentCount = 1;
            framebufferInfo.pAttachments = &m_imageViews.back();
            framebufferInfo.width = m_extent.width;
            framebufferInfo.height = m_extent.height;
            framebufferInfo.layers = 1;
            VkFramebuffer framebuffer;
            VK_CHECK(vkCreateFramebuffer(m_device, &framebufferInfo, nullptr, &framebuffer));
            m_framebuffers.push_back(framebuffer);
            VkSemaphoreCreateInfo semaphoreInfo{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
            VkSemaphore semaphore;
            VK_CHECK(vkCreateSemaphore(m_device, &semaphoreInfo, nullptr, &semaphore));
            m_rendered.push_back(semaphore);
        }

        VkDescriptorImageInfo imageInfos[2];
        VkWriteDescriptorSet writes[2] = {{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET},
                                          {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET}};
        for (int i = 0; i < 2; ++i) {
            VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            imageInfo.imageType = VK_IMAGE_TYPE_2D;
            imageInfo.format = k_format;
            imageInfo.extent = {m_extent.width, m_extent.height, 1};
            imageInfo.mipLevels = 1;
            imageInfo.arrayLayers = 1;
            imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
            imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
            imageInfo.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            VK_CHECK(vkCreateImage(m_device, &imageInfo, nullptr, &m_textures[i]));
            VkMemoryRequirements requirements;
            vkGetImageMemoryRequirements(m_device, m_textures[i], &requirements);
            m_textureMemory[i] = allocate(requirements, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
            VK_CHECK(vkBindImageMemory(m_device, m_textures[i], m_textureMemory[i], 0));
            m_textureViews[i] = imageView(m_textures[i]);
            imageInfos[i] = {m_sampler, m_textureViews[i], VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
            writes[i].dstSet = m_set;
            writes[i].dstBinding = uint32_t(i + 1);
            writes[i].descriptorCount = 1;
            writes[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            writes[i].pImageInfo = &imageInfos[i];
        }
        vkUpdateDescriptorSets(m_device, 2, writes, 0, nullptr);
        m_texturesInitialized = false;

        // One staging buffer per frame in flight holds both images, so the
        // copy of a frame never overwrites data the GPU still reads.
        m_imageBytes = VkDeviceSize(m_scene.ink.sizeInBytes());
        for (Slot &slot : m_slots) {
            VkBufferCreateInfo bufferInfo{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
            bufferInfo.size = 2 * m_imageBytes;
            bufferInfo.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT;
            VK_CHECK(vkCreateBuffer(m_device, &bufferInfo, nullptr, &slot.staging));
            VkMemoryRequirements requirements;
            vkGetBufferMemoryRequirements(m_device, slot.staging, &requirements);
            slot.stagingMemory =
                allocate(requirements, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
            VK_CHECK(vkBindBufferMemory(m_device, slot.staging, slot.stagingMemory, 0));
            void *mapped = nullptr;
            VK_CHECK(vkMapMemory(m_device, slot.stagingMemory, 0, VK_WHOLE_SIZE, 0, &mapped));
            slot.mapped = static_cast<uchar *>(mapped);
        }
        m_scene.inkDirty = m_scene.ink.rect();
        m_scene.overlayDirty = m_scene.overlay.rect();
        m_configured = true;
    }

    VkImageView imageView(VkImage image) const
    {
        VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        viewInfo.image = image;
        viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
        viewInfo.format = k_format;
        viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageView view;
        VK_CHECK(vkCreateImageView(m_device, &viewInfo, nullptr, &view));
        return view;
    }

    void barrier(VkCommandBuffer commands, VkImage image, VkImageLayout from, VkImageLayout to,
                 VkPipelineStageFlags srcStage, VkAccessFlags srcAccess, VkPipelineStageFlags dstStage,
                 VkAccessFlags dstAccess)
    {
        VkImageMemoryBarrier imageBarrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        imageBarrier.srcAccessMask = srcAccess;
        imageBarrier.dstAccessMask = dstAccess;
        imageBarrier.oldLayout = from;
        imageBarrier.newLayout = to;
        imageBarrier.srcQueueFamilyIndex = imageBarrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        imageBarrier.image = image;
        imageBarrier.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdPipelineBarrier(commands, srcStage, dstStage, 0, 0, nullptr, 0, nullptr, 1, &imageBarrier);
    }

    void upload(VkCommandBuffer commands, Slot &slot, int index, const QImage &image, const QRect &dirty)
    {
        if (dirty.isEmpty()) {
            if (!m_texturesInitialized) {
                barrier(commands, m_textures[index], VK_IMAGE_LAYOUT_UNDEFINED,
                        VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, 0,
                        VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
            }
            return;
        }
        const VkDeviceSize base = VkDeviceSize(index) * m_imageBytes;
        const qsizetype stride = image.bytesPerLine();
        for (int y = dirty.top(); y <= dirty.bottom(); ++y) {
            const qsizetype offset = y * stride + dirty.x() * 4;
            memcpy(slot.mapped + base + offset, image.constScanLine(y) + dirty.x() * 4, size_t(dirty.width()) * 4);
        }
        barrier(commands, m_textures[index],
                m_texturesInitialized ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, 0,
                VK_PIPELINE_STAGE_TRANSFER_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        VkBufferImageCopy region{};
        region.bufferOffset = base + VkDeviceSize(dirty.y()) * VkDeviceSize(stride) + VkDeviceSize(dirty.x()) * 4;
        region.bufferRowLength = uint32_t(stride / 4);
        region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.imageOffset = {dirty.x(), dirty.y(), 0};
        region.imageExtent = {uint32_t(dirty.width()), uint32_t(dirty.height()), 1};
        vkCmdCopyBufferToImage(commands, slot.staging, m_textures[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                               &region);
        barrier(commands, m_textures[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_PIPELINE_STAGE_TRANSFER_BIT,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT, VK_ACCESS_SHADER_READ_BIT);
    }

    // Writes the stage times of the presents whose results are complete;
    // the driver drops them from its queue once they are read.
    void logPastTimings()
    {
        VkPastPresentationTimingInfoEXT info{VK_STRUCTURE_TYPE_PAST_PRESENTATION_TIMING_INFO_EXT};
        info.swapchain = m_swapchain;
        VkPastPresentationTimingPropertiesEXT properties{VK_STRUCTURE_TYPE_PAST_PRESENTATION_TIMING_PROPERTIES_EXT};
        if (m_pastTiming(m_device, &info, &properties) != VK_SUCCESS || !properties.presentationTimingCount) {
            return;
        }
        const uint32_t count = properties.presentationTimingCount;
        const int stages = qPopulationCount(m_presentStages);
        std::vector<VkPastPresentationTimingEXT> timings(count, {VK_STRUCTURE_TYPE_PAST_PRESENTATION_TIMING_EXT});
        std::vector<VkPresentStageTimeEXT> stageTimes(size_t(count) * size_t(stages));
        for (uint32_t i = 0; i < count; ++i) {
            timings[i].presentStageCount = uint32_t(stages);
            timings[i].pPresentStages = stageTimes.data() + size_t(i) * size_t(stages);
        }
        properties.pPresentationTimings = timings.data();
        const VkResult result = m_pastTiming(m_device, &info, &properties);
        if (result != VK_SUCCESS && result != VK_INCOMPLETE) {
            logLine("info,vkGetPastPresentationTimingEXT %d", int(result));
            return;
        }
        for (uint32_t i = 0; i < properties.presentationTimingCount; ++i) {
            const VkPastPresentationTimingEXT &timing = timings[i];
            for (uint32_t s = 0; s < timing.presentStageCount; ++s) {
                logLine("vktiming,%llu,%u,%llu,%d,%u", static_cast<unsigned long long>(timing.presentId),
                        timing.pPresentStages[s].stage,
                        static_cast<unsigned long long>(timing.pPresentStages[s].time), int(timing.timeDomain),
                        timing.reportComplete);
            }
        }
    }

    void render()
    {
        m_framePending = false;
        const qint64 startNs = nowNs();
        if (m_scene.ink.isNull() || !ensureDevice()) {
            return;
        }
        if (!m_configured) {
            configure();
        }
        Slot &slot = m_slots[m_slot];
        VK_CHECK(vkWaitForFences(m_device, 1, &slot.fence, VK_TRUE, UINT64_MAX));
        uint32_t index = 0;
        const VkResult acquire =
            vkAcquireNextImageKHR(m_device, m_swapchain, UINT64_MAX, slot.acquired, VK_NULL_HANDLE, &index);
        const qint64 acquiredNs = nowNs();
        if (acquire == VK_ERROR_OUT_OF_DATE_KHR) {
            m_configured = false;
            requestFrame();
            return;
        }
        if (acquire != VK_SUCCESS && acquire != VK_SUBOPTIMAL_KHR) {
            qFatal("vkAcquireNextImageKHR failed: %d", int(acquire));
        }
        VK_CHECK(vkResetFences(m_device, 1, &slot.fence));

        VkCommandBuffer commands = slot.commands;
        VK_CHECK(vkResetCommandBuffer(commands, 0));
        VkCommandBufferBeginInfo beginInfo{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        beginInfo.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        VK_CHECK(vkBeginCommandBuffer(commands, &beginInfo));
        upload(commands, slot, 0, m_scene.ink, m_scene.inkDirty);
        upload(commands, slot, 1, m_scene.overlay, m_scene.overlayDirty);
        m_texturesInitialized = true;
        const qint64 shownInputNs = m_scene.oldestInputNs;
        const qint64 newestInputNs = m_scene.newestInputNs;
        m_scene.takeDirty();

        VkRenderPassBeginInfo passInfo{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        passInfo.renderPass = m_renderPass;
        passInfo.framebuffer = m_framebuffers[index];
        passInfo.renderArea = {{0, 0}, m_extent};
        vkCmdBeginRenderPass(commands, &passInfo, VK_SUBPASS_CONTENTS_INLINE);
        vkCmdBindPipeline(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipeline);
        const VkViewport viewport{0, 0, float(m_extent.width), float(m_extent.height), 0, 1};
        vkCmdSetViewport(commands, 0, 1, &viewport);
        const VkRect2D scissor{{0, 0}, m_extent};
        vkCmdSetScissor(commands, 0, 1, &scissor);
        vkCmdBindDescriptorSets(commands, VK_PIPELINE_BIND_POINT_GRAPHICS, m_pipelineLayout, 0, 1, &m_set, 0,
                                nullptr);
        vkCmdDraw(commands, 3, 1, 0, 0);
        vkCmdEndRenderPass(commands);
        VK_CHECK(vkEndCommandBuffer(commands));

        const VkPipelineStageFlags waitStage = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        VkSubmitInfo submitInfo{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submitInfo.waitSemaphoreCount = 1;
        submitInfo.pWaitSemaphores = &slot.acquired;
        submitInfo.pWaitDstStageMask = &waitStage;
        submitInfo.commandBufferCount = 1;
        submitInfo.pCommandBuffers = &commands;
        submitInfo.signalSemaphoreCount = 1;
        submitInfo.pSignalSemaphores = &m_rendered[index];
        VK_CHECK(vkQueueSubmit(m_queue, 1, &submitInfo, slot.fence));
        const qint64 submittedNs = nowNs();

#ifdef WGPU_EMBED_PRESENTATION_FEEDBACK
        PresentationFeedback *feedback = PresentationFeedback::instance();
        const int feedbackFrame = feedback ? feedback->request(waylandSurface(windowHandle())) : 0;
#else
        const int feedbackFrame = 0;
#endif
        VkPresentInfoKHR presentInfo{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
        presentInfo.waitSemaphoreCount = 1;
        presentInfo.pWaitSemaphores = &m_rendered[index];
        presentInfo.swapchainCount = 1;
        presentInfo.pSwapchains = &m_swapchain;
        presentInfo.pImageIndices = &index;
        const uint64_t presentId = uint64_t(feedbackFrame);
        VkPresentId2KHR id2{VK_STRUCTURE_TYPE_PRESENT_ID_2_KHR};
        id2.swapchainCount = 1;
        id2.pPresentIds = &presentId;
        VkPresentTimingInfoEXT timing{VK_STRUCTURE_TYPE_PRESENT_TIMING_INFO_EXT};
        timing.timeDomainId = m_timeDomainId;
        timing.presentStageQueries = m_presentStages;
        VkPresentTimingsInfoEXT timings{VK_STRUCTURE_TYPE_PRESENT_TIMINGS_INFO_EXT};
        timings.pNext = &id2;
        timings.swapchainCount = 1;
        timings.pTimingInfos = &timing;
        if (m_pastTiming && presentId) {
            presentInfo.pNext = &timings;
        }
        const VkResult present = vkQueuePresentKHR(m_queue, &presentInfo);
        const qint64 presentedNs = nowNs();
        if (present == VK_ERROR_OUT_OF_DATE_KHR) {
            m_configured = false;
        } else if (present != VK_SUCCESS && present != VK_SUBOPTIMAL_KHR) {
            qFatal("vkQueuePresentKHR failed: %d", int(present));
        }
        logLine("frame,%lld,%lld", presentedNs, shownInputNs);
        logLine("render,%d,%lld,%lld,%lld,%lld", feedbackFrame, startNs, acquiredNs, submittedNs, presentedNs);
#ifdef WGPU_EMBED_PRESENTATION_FEEDBACK
        if (feedback) {
            feedback->commit(feedbackFrame, newestInputNs);
        }
#endif
        if (m_pastTiming) {
            logPastTimings();
        }
        m_slot = (m_slot + 1) % k_slots;
    }

    VkPresentModeKHR m_presentMode;
    VkInstance m_instance = VK_NULL_HANDLE;
    VkSurfaceKHR m_surface = VK_NULL_HANDLE;
    VkPhysicalDevice m_physical = VK_NULL_HANDLE;
    uint32_t m_family = 0;
    VkDevice m_device = VK_NULL_HANDLE;
    VkQueue m_queue = VK_NULL_HANDLE;
    PFN_vkGetPastPresentationTimingEXT m_pastTiming = nullptr;
    PFN_vkSetSwapchainPresentTimingQueueSizeEXT m_setTimingQueueSize = nullptr;
    PFN_vkGetSwapchainTimeDomainPropertiesEXT m_timeDomains = nullptr;
    VkPresentStageFlagsEXT m_presentStages = 0;
    uint64_t m_timeDomainId = 0;
    VkCommandPool m_pool = VK_NULL_HANDLE;
    Slot m_slots[k_slots];
    int m_slot = 0;
    VkSampler m_sampler = VK_NULL_HANDLE;
    VkDescriptorSetLayout m_setLayout = VK_NULL_HANDLE;
    VkDescriptorPool m_descriptorPool = VK_NULL_HANDLE;
    VkDescriptorSet m_set = VK_NULL_HANDLE;
    VkPipelineLayout m_pipelineLayout = VK_NULL_HANDLE;
    VkRenderPass m_renderPass = VK_NULL_HANDLE;
    VkPipeline m_pipeline = VK_NULL_HANDLE;
    VkSwapchainKHR m_swapchain = VK_NULL_HANDLE;
    VkExtent2D m_extent = {0, 0};
    std::vector<VkImageView> m_imageViews;
    std::vector<VkFramebuffer> m_framebuffers;
    std::vector<VkSemaphore> m_rendered;
    VkImage m_textures[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    VkDeviceMemory m_textureMemory[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    VkImageView m_textureViews[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    VkDeviceSize m_imageBytes = 0;
    bool m_texturesInitialized = false;
    bool m_configured = false;
    bool m_framePending = false;
};
#endif

// A QRhiWidget: the canvas draws into a texture that Qt composes into the
// top-level window with the rest of the widgets, as QOpenGLWidget does, and
// Qt presents the window with the swapchain of the selected RHI backend.
// Widgets over the canvas need no native window.
class RhiCanvas : public InputCanvas<QRhiWidget>
{
public:
    RhiCanvas(QWidget *parent, QRhiWidget::Api api) : InputCanvas(parent)
    {
        setApi(api);
        connect(this, &QRhiWidget::frameSubmitted, this, [this] {
            flushCoreAnimation();
            logLine("frame,%lld,%lld", nowNs(), m_paintedInputNs);
#ifdef WGPU_EMBED_PRESENTATION_FEEDBACK
            // Qt composes this widget into the top-level surface and
            // presents that surface before this signal.
            if (m_feedbackFrame) {
                PresentationFeedback::instance()->commit(m_feedbackFrame, m_paintedNewestInputNs);
                m_feedbackFrame = 0;
            }
#endif
            m_paintedInputNs = 0;
        });
    }

protected:
    void requestFrame() override { update(); }

    void initialize(QRhiCommandBuffer *) override
    {
        QRhi *r = rhi();
        if (!m_pipeline) {
            const QWindow *topLevel = window()->windowHandle();
            const int swapInterval = topLevel ? topLevel->requestedFormat().swapInterval() : -1;
            logLine("info,canvas rhi %s %s, swap interval %d", r->backendName(),
                    r->driverInfo().deviceName.constData(), swapInterval);
        }
        const QSize pixels = colorTexture()->pixelSize();
        m_scene.resize(size(), devicePixelRatioF());
        if (m_scene.ink.size() != pixels) {
            logLine("info,rhi texture %dx%d, scene %dx%d", pixels.width(), pixels.height(), m_scene.ink.width(),
                    m_scene.ink.height());
        }
        for (std::unique_ptr<QRhiTexture> &texture : m_textures) {
            texture.reset(r->newTexture(QRhiTexture::BGRA8, m_scene.ink.size()));
            texture->create();
        }
        if (!m_sampler) {
            m_sampler.reset(r->newSampler(QRhiSampler::Nearest, QRhiSampler::Nearest, QRhiSampler::None,
                                          QRhiSampler::ClampToEdge, QRhiSampler::ClampToEdge));
            m_sampler->create();
        }
        m_bindings.reset(r->newShaderResourceBindings());
        m_bindings->setBindings({
            QRhiShaderResourceBinding::sampledTexture(1, QRhiShaderResourceBinding::FragmentStage,
                                                      m_textures[0].get(), m_sampler.get()),
            QRhiShaderResourceBinding::sampledTexture(2, QRhiShaderResourceBinding::FragmentStage,
                                                      m_textures[1].get(), m_sampler.get()),
        });
        m_bindings->create();
        m_pipeline.reset(r->newGraphicsPipeline());
        m_pipeline->setShaderStages({
            {QRhiShaderStage::Vertex, composeShader(QStringLiteral("compose.vert"))},
            {QRhiShaderStage::Fragment, composeShader(QStringLiteral("compose.frag"))},
        });
        m_pipeline->setVertexInputLayout({});
        m_pipeline->setShaderResourceBindings(m_bindings.get());
        m_pipeline->setRenderPassDescriptor(renderTarget()->renderPassDescriptor());
        m_pipeline->create();
    }

    void render(QRhiCommandBuffer *commands) override
    {
        QRhiResourceUpdateBatch *updates = rhi()->nextResourceUpdateBatch();
        upload(updates, m_textures[0].get(), m_scene.ink, m_scene.inkDirty);
        upload(updates, m_textures[1].get(), m_scene.overlay, m_scene.overlayDirty);
        m_paintedInputNs = m_scene.oldestInputNs;
        m_paintedNewestInputNs = m_scene.newestInputNs;
#ifdef WGPU_EMBED_PRESENTATION_FEEDBACK
        if (PresentationFeedback *feedback = PresentationFeedback::instance()) {
            m_feedbackFrame = feedback->request(waylandSurface(window()->windowHandle()));
        }
#endif
        m_scene.takeDirty();
        const QSize pixels = colorTexture()->pixelSize();
        commands->beginPass(renderTarget(), Qt::white, {1.0f, 0}, updates);
        commands->setGraphicsPipeline(m_pipeline.get());
        commands->setViewport(QRhiViewport(0, 0, pixels.width(), pixels.height()));
        commands->setShaderResources();
        commands->draw(3);
        commands->endPass();
    }

private:
    // The changed rectangle as raw data with the image's row stride: a
    // QImage source would share the image, and the next stroke would then
    // copy the whole image when it paints.
    static void upload(QRhiResourceUpdateBatch *updates, QRhiTexture *texture, const QImage &image,
                       const QRect &dirty)
    {
        if (dirty.isEmpty()) {
            return;
        }
        const qsizetype stride = image.bytesPerLine();
        const quint32 bytes = quint32((dirty.height() - 1) * stride + dirty.width() * 4);
        QRhiTextureSubresourceUploadDescription description(image.constScanLine(dirty.y()) + dirty.x() * 4, bytes);
        description.setDataStride(quint32(stride));
        description.setSourceSize(dirty.size());
        description.setDestinationTopLeft(dirty.topLeft());
        updates->uploadTexture(texture, QRhiTextureUploadDescription({0, 0, description}));
    }

    std::unique_ptr<QRhiTexture> m_textures[2];
    std::unique_ptr<QRhiSampler> m_sampler;
    std::unique_ptr<QRhiShaderResourceBindings> m_bindings;
    std::unique_ptr<QRhiGraphicsPipeline> m_pipeline;
    qint64 m_paintedInputNs = 0;
    qint64 m_paintedNewestInputNs = 0;
    int m_feedbackFrame = 0;
};

#ifdef Q_OS_MACOS
// Metal on the canvas's own NSView, presented as macos_metal_reference_app.m
// does: the macOS check of whether a frame that the wgpu and rhi canvases
// present stays off screen because of Qt's window or because of how wgpu and
// Qt's RHI present. Each frame logs presented,<frame>,<delay ns> (or -1 when
// the drawable was discarded) from the drawable's presented handler.
class MetalCanvas : public InputCanvas<QWidget>
{
public:
    MetalCanvas(QWidget *parent, bool displaySync) : InputCanvas(parent), m_displaySync(displaySync)
    {
        setAttribute(Qt::WA_NativeWindow);
        setAttribute(Qt::WA_PaintOnScreen);
        setAttribute(Qt::WA_NoSystemBackground);
        setAttribute(Qt::WA_OpaquePaintEvent);
    }

    QPaintEngine *paintEngine() const override { return nullptr; }

protected:
    void requestFrame() override
    {
        if (m_framePending) {
            return;
        }
        m_framePending = true;
        QMetaObject::invokeMethod(this, [this] { render(); }, Qt::QueuedConnection);
    }

    void paintEvent(QPaintEvent *) override
    {
        m_scene.inkDirty = m_scene.ink.rect();
        m_scene.overlayDirty = m_scene.overlay.rect();
        requestFrame();
    }

    void resizeEvent(QResizeEvent *event) override
    {
        QWidget::resizeEvent(event);
        m_scene.resize(size(), devicePixelRatioF());
        m_resized = true;
        requestFrame();
    }

private:
    static void report(int frame, long long delayNs)
    {
        logLine("presented,%d,%lld", frame, delayNs);
        if (s_instance) {
            QMetaObject::invokeMethod(s_instance, [] {
                if (--s_instance->m_inFlight == 0 && s_instance->m_deferred) {
                    s_instance->m_deferred = false;
                    s_instance->requestFrame();
                }
            }, Qt::QueuedConnection);
        }
    }

    void upload(int which, const QImage &image, const QRect &dirty)
    {
        if (!dirty.isEmpty()) {
            wgpuEmbedMetalUpload(m_presenter, which, image.constBits(), int(image.bytesPerLine()), dirty.x(), dirty.y(),
                                 dirty.width(), dirty.height());
        }
    }

    void render()
    {
        m_framePending = false;
        if (m_scene.ink.isNull()) {
            return;
        }
        if (!m_presenter) {
            m_presenter = wgpuEmbedMetalCreate(reinterpret_cast<void *>(winId()), m_displaySync);
            logLine("info,canvas metal, display sync %d", int(m_displaySync));
        }
        if (m_resized) {
            wgpuEmbedMetalResize(m_presenter, m_scene.ink.width(), m_scene.ink.height());
            m_scene.inkDirty = m_scene.ink.rect();
            m_scene.overlayDirty = m_scene.overlay.rect();
            m_resized = false;
        }
        if (s_oneInFlight && m_inFlight > 0) {
            m_deferred = true;
            return;
        }
        upload(0, m_scene.ink, m_scene.inkDirty);
        upload(1, m_scene.overlay, m_scene.overlayDirty);
        const qint64 shownInputNs = m_scene.oldestInputNs;
        m_scene.takeDirty();
        ++m_inFlight;
        if (!wgpuEmbedMetalPresent(m_presenter, ++m_frame, &MetalCanvas::report)) {
            logLine("info,no drawable");
            --m_inFlight;
            return;
        }
        logLine("frame,%lld,%lld,%d", nowNs(), shownInputNs, m_frame);
    }

public:
    static inline MetalCanvas *s_instance = nullptr;
    static inline bool s_oneInFlight = false;

private:
    bool m_displaySync;
    int m_inFlight = 0;
    bool m_deferred = false;
    void *m_presenter = nullptr;
    bool m_framePending = false;
    bool m_resized = true;
    int m_frame = 0;
};
#endif

QFrame *overlayWidget(QWidget *parent, const QString &label)
{
    auto *frame = new QFrame(parent);
    frame->setFrameShape(QFrame::Box);
    frame->setAutoFillBackground(true);
    QPalette palette = frame->palette();
    palette.setColor(QPalette::Window, QColor(200, 230, 255));
    frame->setPalette(palette);
    auto *layout = new QVBoxLayout(frame);
    layout->addWidget(new QLabel(label, frame));
    frame->resize(220, 60);
    return frame;
}

QRhiWidget::Api rhiApiFromName(const QString &name)
{
    if (name == QLatin1String("d3d12")) {
        return QRhiWidget::Api::Direct3D12;
    }
    if (name == QLatin1String("d3d11")) {
        return QRhiWidget::Api::Direct3D11;
    }
    if (name == QLatin1String("metal")) {
        return QRhiWidget::Api::Metal;
    }
    if (name == QLatin1String("vulkan")) {
        return QRhiWidget::Api::Vulkan;
    }
    qFatal("unknown rhi api %s", qPrintable(name));
    return QRhiWidget::Api::Null;
}

QString defaultRhiApiName()
{
#if defined(Q_OS_WIN)
    return QStringLiteral("d3d12");
#elif defined(Q_OS_MACOS)
    return QStringLiteral("metal");
#else
    return QStringLiteral("vulkan");
#endif
}

} // namespace

int main(int argc, char **argv)
{
    if (const char *path = getenv("REFERENCE_LOG")) {
        s_log = fopen(path, "w");
        if (s_log) {
            setvbuf(s_log, nullptr, _IOLBF, 0);
        }
    }
    // The product does not wait for the vertical refresh in the swap
    // (KisOpenGL sets the swap interval to 0); the OpenGL canvas does the
    // same, so it compares with the wgpu canvas in the mailbox present mode.
    int swapInterval = 0;
    for (int i = 1; i + 1 < argc; ++i) {
        if (qstrcmp(argv[i], "--swap-interval") == 0) {
            swapInterval = atoi(argv[i + 1]);
        }
    }
    QSurfaceFormat format = QSurfaceFormat::defaultFormat();
    format.setSwapInterval(swapInterval);
    QSurfaceFormat::setDefaultFormat(format);
    // Without it, making the canvas native also makes every sibling widget
    // and every sibling of its ancestors native (QWidgetPrivate::createWinId),
    // and those widgets then show the Wayland flush offset described in
    // check.sh. --native-siblings keeps Qt's default to reproduce that.
    bool nativeSiblings = false;
    for (int i = 1; i < argc; ++i) {
        nativeSiblings |= qstrcmp(argv[i], "--native-siblings") == 0;
    }
    if (!nativeSiblings) {
        QCoreApplication::setAttribute(Qt::AA_DontCreateNativeWidgetSiblings);
    }
    QApplication application(argc, argv);
    QString canvasKind = qEnvironmentVariable("WGPU_EMBED_CANVAS", QStringLiteral("gl"));
    QString rhiApiName = qEnvironmentVariable("WGPU_EMBED_RHI_API");
    QString presentName = qEnvironmentVariable("WGPU_EMBED_PRESENT", QStringLiteral("fifo"));
    bool overlayWidgets = false;
    bool demo = false;
    const QStringList arguments = application.arguments();
    for (int i = 1; i < arguments.size(); ++i) {
        if (arguments[i] == QLatin1String("--canvas") && i + 1 < arguments.size()) {
            canvasKind = arguments[++i];
        } else if (arguments[i] == QLatin1String("--rhi-api") && i + 1 < arguments.size()) {
            rhiApiName = arguments[++i];
        } else if (arguments[i] == QLatin1String("--present") && i + 1 < arguments.size()) {
            presentName = arguments[++i];
        } else if (arguments[i] == QLatin1String("--one-in-flight")) {
#ifdef Q_OS_MACOS
            MetalCanvas::s_oneInFlight = true;
#endif
        } else if (arguments[i] == QLatin1String("--ca-flush")) {
            s_caFlush = true;
        } else if (arguments[i] == QLatin1String("--swap-interval") && i + 1 < arguments.size()) {
            ++i;
        } else if (arguments[i] == QLatin1String("--demo")) {
            demo = true;
        } else if (arguments[i] == QLatin1String("--overlay-widgets")) {
            overlayWidgets = true;
        } else if (arguments[i] == QLatin1String("--native-siblings")
                   || arguments[i] == QLatin1String("--nosplash")) {
        } else if (arguments[i].startsWith(QLatin1String("--")) || i + 1 < arguments.size()) {
            qFatal("unknown argument %s", qPrintable(arguments[i]));
        }
    }

    if (rhiApiName.isEmpty()) {
        rhiApiName = defaultRhiApiName();
    }
    const QRhiWidget::Api rhiApi = rhiApiFromName(rhiApiName);

    const WGPUPresentMode presentMode = presentName == QLatin1String("mailbox") ? WGPUPresentMode_Mailbox
        : presentName == QLatin1String("immediate")                         ? WGPUPresentMode_Immediate
                                                                            : WGPUPresentMode_Fifo;

    QMainWindow window;
    window.setWindowTitle(QStringLiteral("wgpu embed check"));
    QWidget *canvas = nullptr;
    DemoCanvas *demoCanvas = nullptr;
    if (canvasKind == QLatin1String("wgpu")) {
        canvas = new WgpuCanvas(&window, presentMode);
    } else if (canvasKind == QLatin1String("gl")) {
        canvas = new GlCanvas(&window);
    } else if (canvasKind == QLatin1String("glchild")) {
        auto *glWindow = new GlChildCanvas();
        canvas = QWidget::createWindowContainer(glWindow, &window);
        demoCanvas = glWindow;
#ifdef WGPU_EMBED_VULKAN
    } else if (canvasKind == QLatin1String("vulkan")) {
        canvas = new VulkanCanvas(&window, presentName == QLatin1String("mailbox") ? VK_PRESENT_MODE_MAILBOX_KHR
                                               : presentName == QLatin1String("immediate")
                                               ? VK_PRESENT_MODE_IMMEDIATE_KHR
                                               : VK_PRESENT_MODE_FIFO_KHR);
#endif
    } else if (canvasKind == QLatin1String("rhi")) {
        canvas = new RhiCanvas(&window, rhiApi);
#ifdef Q_OS_MACOS
    } else if (canvasKind == QLatin1String("metal")) {
        MetalCanvas::s_instance = new MetalCanvas(&window, presentName != QLatin1String("immediate"));
        canvas = MetalCanvas::s_instance;
#endif
    } else {
        qFatal("unknown canvas %s", qPrintable(canvasKind));
    }
    if (!demoCanvas) {
        demoCanvas = dynamic_cast<DemoCanvas *>(canvas);
    }
    window.setCentralWidget(canvas);
    QString canvasDetail;
    if (canvasKind == QLatin1String("wgpu") || canvasKind == QLatin1String("vulkan")
        || canvasKind == QLatin1String("metal")) {
        canvasDetail = QStringLiteral(" ") + presentName;
    } else if (canvasKind == QLatin1String("rhi")) {
        canvasDetail = QStringLiteral(" ") + rhiApiName;
    }
    const QString status = QStringLiteral("platform %1, canvas %2%3")
                               .arg(QGuiApplication::platformName(), canvasKind, canvasDetail);
    window.statusBar()->showMessage(status);
    logLine("info,%s", qPrintable(status));

    const QRect screen = window.screen()->availableGeometry();
    window.resize(screen.size() * 0.8);
    window.move(screen.center() - window.rect().center());
    window.show();

    if (demo) {
        QTimer::singleShot(500, canvas, [demoCanvas] { demoCanvas->runDemo(); });
    }
    if (overlayWidgets) {
        QFrame *child = overlayWidget(canvas, QStringLiteral("child of the canvas"));
        child->move(canvas->width() - child->width() - 20, 20);
        child->show();
        QFrame *sibling = overlayWidget(&window, QStringLiteral("sibling over the canvas"));
        sibling->move(window.width() - sibling->width() - 20, 100);
        sibling->raise();
        sibling->show();
        QTimer::singleShot(1000, [&window, canvas, child, sibling] {
            logLine("info,native window: status bar %d, canvas %d, child %d, sibling %d, central %d",
                    window.statusBar()->internalWinId() != 0, canvas->internalWinId() != 0,
                    child->internalWinId() != 0, sibling->internalWinId() != 0,
                    window.centralWidget()->internalWinId() != 0);
        });
    }
    const int result = application.exec();
    if (s_log) {
        fclose(s_log);
    }
    return result;
}
