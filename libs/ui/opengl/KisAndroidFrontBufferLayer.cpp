/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "opengl/KisAndroidFrontBufferLayer.h"

#include "opengl/KisAndroidFrontBufferGeometry.h"

#include <KisL1Switches.h>
#include <KisLatencyProbe.h>
#include <kis_debug.h>

#include <QSizeF>
#include <QTabletEvent>
#include <QWindow>

#include <android/api-level.h>
#include <android/native_window.h>

#include <dlfcn.h>

#include <cstring>

namespace
{

// android/hardware_buffer.h: AHARDWAREBUFFER_FORMAT_R8G8B8A8_UNORM = 1.
constexpr quint32 BufferFormatRgba8888 = 1;
constexpr qint32 NoFence = -1;
// android/surface_control.h: ASURFACE_TRANSACTION_VISIBILITY_SHOW.
constexpr qint32 VisibilityShow = 1;

// android/hardware_buffer.h: AHardwareBuffer_Desc.
struct HardwareBufferDesc
{
    quint32 width;
    quint32 height;
    quint32 layers;
    quint32 format;
    quint64 usage;
    quint32 stride;
    quint32 rfu0;
    quint64 rfu1;
};

/**
 * The API 29 surface control entry points and the buffer functions, looked up
 * with dlsym so the libraries still load on a device that has no surface
 * controls.
 */
struct Api
{
    qint32 (*allocate)(const HardwareBufferDesc *, void **) = nullptr;
    void (*describe)(const void *, HardwareBufferDesc *) = nullptr;
    qint32 (*lock)(void *, quint64, qint32, const void *, void **) = nullptr;
    qint32 (*unlock)(void *, qint32 *) = nullptr;
    void (*releaseBuffer)(void *) = nullptr;
    void *(*createFromWindow)(ANativeWindow *, const char *) = nullptr;
    void *(*createTransaction)() = nullptr;
    void (*setVisibility)(void *, void *, qint32) = nullptr;
    void (*setBuffer)(void *, void *, void *) = nullptr;
    qint32 (*apply)(void *, qint32, qint64) = nullptr;
    void (*deleteTransaction)(void *) = nullptr;
    void (*releaseControl)(void *) = nullptr;

    bool load()
    {
        void *library = dlopen("libandroid.so", RTLD_NOW | RTLD_LOCAL);
        if (!library) {
            return false;
        }

        allocate = reinterpret_cast<decltype(allocate)>(
            dlsym(library, "AHardwareBuffer_allocate"));
        describe = reinterpret_cast<decltype(describe)>(
            dlsym(library, "AHardwareBuffer_describe"));
        lock = reinterpret_cast<decltype(lock)>(
            dlsym(library, "AHardwareBuffer_lock"));
        unlock = reinterpret_cast<decltype(unlock)>(
            dlsym(library, "AHardwareBuffer_unlock"));
        releaseBuffer = reinterpret_cast<decltype(releaseBuffer)>(
            dlsym(library, "AHardwareBuffer_release"));
        createFromWindow = reinterpret_cast<decltype(createFromWindow)>(
            dlsym(library, "ASurfaceControl_createFromWindow"));
        createTransaction = reinterpret_cast<decltype(createTransaction)>(
            dlsym(library, "ASurfaceTransaction_create"));
        setVisibility = reinterpret_cast<decltype(setVisibility)>(
            dlsym(library, "ASurfaceTransaction_setVisibility"));
        setBuffer = reinterpret_cast<decltype(setBuffer)>(
            dlsym(library, "ASurfaceTransaction_setBuffer"));
        apply = reinterpret_cast<decltype(apply)>(
            dlsym(library, "ASurfaceTransaction_apply"));
        deleteTransaction = reinterpret_cast<decltype(deleteTransaction)>(
            dlsym(library, "ASurfaceTransaction_delete"));
        releaseControl = reinterpret_cast<decltype(releaseControl)>(
            dlsym(library, "ASurfaceControl_release"));

        return allocate && describe && lock && unlock && releaseBuffer &&
               createFromWindow && createTransaction && setVisibility &&
               setBuffer && apply && deleteTransaction && releaseControl;
    }
};

Api *api()
{
    static Api instance;
    static const bool loaded = instance.load();
    return loaded ? &instance : nullptr;
}

void logAllocation(bool ok)
{
    qInfo().noquote() << QStringLiteral("Front buffer layer: alloc=%1 usage=0x%2 api=%3")
                             .arg(ok ? QStringLiteral("ok") : QStringLiteral("failed"))
                             .arg(KisAndroidFrontBuffer::Usage, 0, 16)
                             .arg(android_get_device_api_level());
}

/// Writes zeros into the whole buffer, which the RGBA format shows as
/// transparent.
bool zeroBuffer(Api *table, void *buffer)
{
    void *pixels = nullptr;
    if (table->lock(buffer, KisAndroidFrontBuffer::UsageCpuWriteOften, NoFence,
                    nullptr, &pixels) != 0 ||
        !pixels) {
        return false;
    }
    HardwareBufferDesc desc = {};
    table->describe(buffer, &desc);
    std::memset(pixels, 0, size_t(desc.stride) * size_t(desc.height) * 4);
    return table->unlock(buffer, nullptr) == 0;
}

} // namespace

KisAndroidFrontBufferLayer::KisAndroidFrontBufferLayer(QWindow *surface, QObject *parent)
    : QObject(parent)
    , m_surface(surface)
{
}

KisAndroidFrontBufferLayer::~KisAndroidFrontBufferLayer()
{
    release();
}

void KisAndroidFrontBufferLayer::installOn(QObject *receiver)
{
    if (!receiver) {
        return;
    }
    // Installing an already installed filter removes it and puts it back in
    // front, so each call also restores the order after the input manager
    // reinstalls its own filter.
    receiver->installEventFilter(this);
}

bool KisAndroidFrontBufferLayer::eventFilter(QObject *watched, QEvent *event)
{
    Q_UNUSED(watched);
    if (!m_surface) {
        return false;
    }

    switch (event->type()) {
    case QEvent::TabletPress:
    case QEvent::TabletMove: {
        const QTabletEvent *tablet = static_cast<QTabletEvent *>(event);
        if (tablet->buttons() != Qt::NoButton) {
            writePenSquare(tablet->position());
        }
        break;
    }
    case QEvent::TabletRelease:
        clearPenSquare();
        break;
    default:
        break;
    }

    // The prototype only observes the pen; the input manager still needs the
    // event.
    return false;
}

bool KisAndroidFrontBufferLayer::isEnabled()
{
    // The layer is a child of the child window canvas, so the prototype needs
    // that canvas as well as its own switch.
    return KisL1Switches::androidFrontBuffer() &&
           qEnvironmentVariableIntValue("LIBREPAINT_CANVAS_CHILD_WINDOW") == 1;
}

bool KisAndroidFrontBufferLayer::ensure(const QSize &pixelSize)
{
    release();

    Api *table = api();
    ANativeWindow *window =
        m_surface ? reinterpret_cast<ANativeWindow *>(m_surface->winId()) : nullptr;
    if (!table || !window || pixelSize.isEmpty()) {
        if (!m_allocationLogged) {
            m_allocationLogged = true;
            logAllocation(false);
        }
        return false;
    }

    m_control = table->createFromWindow(window, "librepaint_front_buffer");

    HardwareBufferDesc desc = {};
    desc.width = quint32(pixelSize.width());
    desc.height = quint32(pixelSize.height());
    desc.layers = 1;
    desc.format = BufferFormatRgba8888;
    desc.usage = KisAndroidFrontBuffer::Usage;

    void *buffer = nullptr;
    bool ok = m_control && table->allocate(&desc, &buffer) == 0 && buffer;
    if (ok) {
        m_buffer = buffer;
        m_width = pixelSize.width();
        m_height = pixelSize.height();
        ok = zeroBuffer(table, m_buffer);
    }

    if (ok) {
        // The transaction hands the buffer to the layer once and shows the
        // layer: a new surface control starts hidden, so the square would
        // never reach the display without this. The layer is a child of the
        // canvas window's surface, so it draws above the canvas. The
        // prototype then relies on the front buffer usage for the later
        // writes.
        void *transaction = table->createTransaction();
        ok = transaction != nullptr;
        if (transaction) {
            table->setVisibility(transaction, m_control, VisibilityShow);
            table->setBuffer(transaction, m_control, m_buffer);
            table->apply(transaction, NoFence, 0);
            table->deleteTransaction(transaction);
        }
    }

    if (!m_allocationLogged) {
        m_allocationLogged = true;
        logAllocation(ok);
    }

    if (ok) {
        // The analyzer needs the buffer height in the same pixels as the
        // front_write marks to place the written row in the scan.
        KisLatencyProbe::mark("front_buffer_size", m_width, m_height);
    }

    if (!ok) {
        release();
    }
    return ok;
}

void KisAndroidFrontBufferLayer::writePenSquare(const QPointF &logicalPosition)
{
    if (!m_surface) {
        return;
    }
    const qreal devicePixelRatio = m_surface->devicePixelRatio();
    if (devicePixelRatio <= 0) {
        return;
    }

    const QSize pixelSize = (QSizeF(m_surface->size()) * devicePixelRatio).toSize();
    if (!m_buffer || QSize(m_width, m_height) != pixelSize) {
        if (!ensure(pixelSize)) {
            return;
        }
    }

    const QPointF positionPixels(logicalPosition.x() * devicePixelRatio,
                                 logicalPosition.y() * devicePixelRatio);
    KisLatencyProbe::mark("front_write_begin", positionPixels.x(), positionPixels.y());

    Api *table = api();
    void *pixels = nullptr;
    bool written = false;
    if (table &&
        table->lock(m_buffer, KisAndroidFrontBuffer::UsageCpuWriteOften, NoFence,
                    nullptr, &pixels) == 0 &&
        pixels) {
        HardwareBufferDesc desc = {};
        table->describe(m_buffer, &desc);

        const QPoint topLeft =
            KisAndroidFrontBuffer::squareTopLeft(positionPixels, QSize(m_width, m_height));
        const size_t rowBytes = size_t(desc.stride) * 4;
        uchar *base = static_cast<uchar *>(pixels);
        for (int row = 0; row < KisAndroidFrontBuffer::SquareSize; ++row) {
            const int y = topLeft.y() + row;
            if (y >= m_height) {
                break;
            }
            uchar *pixel = base + size_t(y) * rowBytes + size_t(topLeft.x()) * 4;
            for (int column = 0; column < KisAndroidFrontBuffer::SquareSize; ++column) {
                if (topLeft.x() + column >= m_width) {
                    break;
                }
                // Black, opaque: RGBA8888 in memory order.
                pixel[0] = 0;
                pixel[1] = 0;
                pixel[2] = 0;
                pixel[3] = 255;
                pixel += 4;
            }
        }
        written = table->unlock(m_buffer, nullptr) == 0;
    }

    if (written) {
        KisLatencyProbe::mark("front_write_done", positionPixels.x(), positionPixels.y());
    } else if (!m_writeFailureLogged) {
        m_writeFailureLogged = true;
        qWarning() << "Front buffer layer: the buffer lock or unlock failed";
    }
}

void KisAndroidFrontBufferLayer::clearPenSquare()
{
    if (!m_buffer) {
        return;
    }
    Api *table = api();
    if (table) {
        zeroBuffer(table, m_buffer);
    }
}

void KisAndroidFrontBufferLayer::release()
{
    Api *table = api();
    if (table) {
        if (m_control) {
            table->releaseControl(m_control);
        }
        if (m_buffer) {
            table->releaseBuffer(m_buffer);
        }
    }
    m_control = nullptr;
    m_buffer = nullptr;
    m_width = 0;
    m_height = 0;
}
