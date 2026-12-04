/*
 *  SPDX-FileCopyrightText: 2026 LibrePaint contributors
 *  SPDX-License-Identifier: GPL-2.0-or-later
 */

#include "KisWgpuCanvas.h"

#include <QApplication>
#include <QBrush>
#include <QByteArray>
#include <QColor>
#include <QElapsedTimer>
#include <QHideEvent>
#include <QImage>
#include <QPainter>
#include <QPaintEvent>
#include <QPolygonF>
#include <QRegion>
#include <QResizeEvent>
#include <QShowEvent>
#include <QTimer>
#include <QTransform>
#include <QVariant>

#include <cmath>

#include <windows.h>

#include <webgpu/webgpu.h>
#include <webgpu/wgpu.h>

#include <kis_debug.h>
#include <KisLatencyProbe.h>
#include <application/kis_config.h>

#include "KisWraparoundAxis.h"
#include "kis_canvas_widget_base.h"
#include "kis_coordinates_converter.h"
#include "kis_canvas2.h"
#include "kis_prescaled_projection.h"
#include "kis_projection_update_info.h"
#include "kis_qpainter_canvas_draw_image.h"
#include "kis_display_filter.h"
#include "kis_qpainter_projection_factory.h"
#include "kis_config_notifier.h"
#include "kis_update_info.h"
#include <kis_image.h>

#include <canvas/KisDisplayConfig.h>

namespace
{
QByteArray text(WGPUStringView message)
{
    return message.data
        ? QByteArray(message.data,
                     message.length == WGPU_STRLEN ? qstrlen(message.data) : int(message.length))
        : QByteArray();
}

WGPUStringView view(const char *value)
{
    return WGPUStringView{value, WGPU_STRLEN};
}

const char *const k_shader = R"(
@group(0) @binding(0) var canvas: texture_2d<f32>;
@vertex fn vs(@builtin(vertex_index) i: u32) -> @builtin(position) vec4f {
    var p = array<vec2f, 6>(
        vec2f(-1.0, -1.0), vec2f(1.0, -1.0), vec2f(-1.0, 1.0),
        vec2f(-1.0, 1.0), vec2f(1.0, -1.0), vec2f(1.0, 1.0));
    return vec4f(p[i], 0.0, 1.0);
}
@fragment fn fs(@builtin(position) position: vec4f) -> @location(0) vec4f {
    return textureLoad(canvas, vec2i(position.xy), 0);
}
)";

WGPUPresentMode requestedPresentMode()
{
    const QByteArray value = qgetenv("LIBREPAINT_WGPU_PRESENT").trimmed().toLower();
    if (value.isEmpty() || value == "immediate") return WGPUPresentMode_Immediate;
    if (value == "mailbox") return WGPUPresentMode_Mailbox;
    if (value == "fifo") return WGPUPresentMode_Fifo;
    warnKrita << "wgpu canvas: unknown LIBREPAINT_WGPU_PRESENT value" << value << "- using fifo";
    return WGPUPresentMode_Fifo;
}

const char *presentModeName(WGPUPresentMode mode)
{
    switch (mode) {
    case WGPUPresentMode_Immediate:
        return "immediate";
    case WGPUPresentMode_Mailbox:
        return "mailbox";
    case WGPUPresentMode_Fifo:
        return "fifo";
    default:
        return "unknown";
    }
}
}

class KisWgpuCanvas::Private
{
public:
    KisPrescaledProjectionSP prescaledProjection;
    QBrush checkBrush;
    bool scrollCheckers = false;

    QImage image;
    bool fullRepaint = true;

    bool deviceFailed = false;
    WGPUInstance instance = nullptr;
    WGPUAdapter adapter = nullptr;
    WGPUDevice device = nullptr;
    WGPUQueue queue = nullptr;
    QByteArray adapterName;
    int backendType = 0;

    bool surfaceFailed = false;
    WGPUSurface surface = nullptr;
    WId surfaceWindowId = 0;
    QSize physicalSize;
    qreal surfaceDevicePixelRatio = 0;
    WGPUPresentMode presentMode = WGPUPresentMode_Fifo;
    WGPUTextureFormat format = WGPUTextureFormat_Undefined;
    WGPUCompositeAlphaMode alphaMode = WGPUCompositeAlphaMode_Auto;
    bool surfaceConfigured = false;

    WGPURenderPipeline pipeline = nullptr;
    WGPUTextureFormat pipelineFormat = WGPUTextureFormat_Undefined;
    WGPUTexture texture = nullptr;
    WGPUBindGroup bindGroup = nullptr;
};

KisWgpuCanvas::KisWgpuCanvas(KisCanvas2 *canvas, KisCoordinatesConverter *coordinatesConverter, QWidget *parent)
    : QWidget(parent)
    , KisCanvasWidgetBase(canvas, coordinatesConverter)
    , m_d(new Private())
{
    // The native surface is drawn by wgpu, so Qt must not attach its own
    // backing store and must not paint anything over it. Only this widget gets
    // native attributes; the ancestors and the siblings keep Qt's raster path.
    setAttribute(Qt::WA_NativeWindow);
    setAttribute(Qt::WA_DontCreateNativeAncestors);
    setAttribute(Qt::WA_PaintOnScreen);
    setAttribute(Qt::WA_NoSystemBackground);

    setAutoFillBackground(false);
    setAcceptDrops(true);
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_InputMethodEnabled, true);
    setAttribute(Qt::WA_AcceptTouchEvents, true);

    connect(KisConfigNotifier::instance(), SIGNAL(configChanged()), SLOT(slotConfigChanged()));
    slotConfigChanged();
}

KisWgpuCanvas::~KisWgpuCanvas()
{
    if (m_d->bindGroup) {
        wgpuBindGroupRelease(m_d->bindGroup);
    }
    if (m_d->texture) {
        wgpuTextureRelease(m_d->texture);
    }
    if (m_d->pipeline) {
        wgpuRenderPipelineRelease(m_d->pipeline);
    }
    if (m_d->surface) {
        wgpuSurfaceRelease(m_d->surface);
    }
    if (m_d->device) {
        wgpuDeviceRelease(m_d->device);
    }
    if (m_d->adapter) {
        wgpuAdapterRelease(m_d->adapter);
    }
    if (m_d->instance) {
        wgpuInstanceRelease(m_d->instance);
    }
    delete m_d;
}

void KisWgpuCanvas::setPrescaledProjection(KisPrescaledProjectionSP prescaledProjection)
{
    m_d->prescaledProjection = prescaledProjection;
}

bool KisWgpuCanvas::initializeDevice()
{
    if (m_d->device) {
        return true;
    }
    if (m_d->deviceFailed) {
        return false;
    }

    m_d->presentMode = requestedPresentMode();
    m_d->instance = wgpuCreateInstance(nullptr);
    if (!m_d->instance) {
        warnKrita << "wgpu canvas: wgpuCreateInstance failed";
        m_d->deviceFailed = true;
        return false;
    }

    struct AdapterRequest {
        WGPUAdapter adapter = nullptr;
        bool done = false;
    };
    AdapterRequest adapterRequest;
    WGPURequestAdapterOptions adapterOptions = WGPU_REQUEST_ADAPTER_OPTIONS_INIT;
    // The GPU that drives the display, as the OpenGL canvas uses on a machine
    // with an integrated and a discrete GPU. The surface does not exist yet,
    // so this request cannot pass compatibleSurface; the surface creation
    // below uses the same adapter.
    adapterOptions.powerPreference = WGPUPowerPreference_LowPower;
    WGPURequestAdapterCallbackInfo adapterCallback = WGPU_REQUEST_ADAPTER_CALLBACK_INFO_INIT;
    adapterCallback.mode = WGPUCallbackMode_AllowSpontaneous;
    adapterCallback.callback = [](WGPURequestAdapterStatus status,
                                  WGPUAdapter adapter,
                                  WGPUStringView message,
                                  void *userdata,
                                  void *) {
        auto *request = static_cast<AdapterRequest *>(userdata);
        request->adapter = adapter;
        if (status != WGPURequestAdapterStatus_Success) {
            warnKrita << "wgpu canvas: no adapter:" << text(message);
        }
        request->done = true;
    };
    adapterCallback.userdata1 = &adapterRequest;
    wgpuInstanceRequestAdapter(m_d->instance, &adapterOptions, adapterCallback);
    while (!adapterRequest.done) {
        wgpuInstanceProcessEvents(m_d->instance);
    }
    if (!adapterRequest.adapter) {
        warnKrita << "wgpu canvas: no adapter is available";
        m_d->deviceFailed = true;
        return false;
    }
    m_d->adapter = adapterRequest.adapter;

    WGPUAdapterInfo info = WGPU_ADAPTER_INFO_INIT;
    wgpuAdapterGetInfo(m_d->adapter, &info);
    m_d->adapterName = text(info.device);
    m_d->backendType = int(info.backendType);
    wgpuAdapterInfoFreeMembers(info);

    struct DeviceRequest {
        WGPUDevice device = nullptr;
        bool done = false;
    };
    DeviceRequest deviceRequest;
    WGPUDeviceDescriptor deviceDescriptor = WGPU_DEVICE_DESCRIPTOR_INIT;
    deviceDescriptor.uncapturedErrorCallbackInfo.callback = [](WGPUDevice const *,
                                                               WGPUErrorType type,
                                                               WGPUStringView message,
                                                               void *,
                                                               void *) {
        warnKrita << "wgpu canvas: device error" << int(type) << text(message);
    };
    WGPURequestDeviceCallbackInfo deviceCallback = WGPU_REQUEST_DEVICE_CALLBACK_INFO_INIT;
    deviceCallback.mode = WGPUCallbackMode_AllowSpontaneous;
    deviceCallback.callback = [](WGPURequestDeviceStatus status,
                                 WGPUDevice device,
                                 WGPUStringView message,
                                 void *userdata,
                                 void *) {
        auto *request = static_cast<DeviceRequest *>(userdata);
        request->device = device;
        if (status != WGPURequestDeviceStatus_Success) {
            warnKrita << "wgpu canvas: no device:" << text(message);
        }
        request->done = true;
    };
    deviceCallback.userdata1 = &deviceRequest;
    wgpuAdapterRequestDevice(m_d->adapter, &deviceDescriptor, deviceCallback);
    while (!deviceRequest.done) {
        wgpuInstanceProcessEvents(m_d->instance);
    }
    if (!deviceRequest.device) {
        warnKrita << "wgpu canvas: no device is available";
        m_d->deviceFailed = true;
        return false;
    }
    m_d->device = deviceRequest.device;
    m_d->queue = wgpuDeviceGetQueue(m_d->device);
    return true;
}

void KisWgpuCanvas::paintEvent(QPaintEvent *ev)
{
    KisImageWSP image = canvas()->image();
    if (image == 0 || m_d->surfaceFailed || !ensureSurface()) {
        return;
    }
    if (!m_d->surfaceConfigured) {
        configure();
    }
    if (m_d->surfaceFailed || !m_d->surfaceConfigured) {
        return;
    }

    QElapsedTimer timer;
    timer.start();
    const QRect dirty = paintImage(ev->region());
    const qreal paintMicros = timer.nsecsElapsed() / 1000.0;
    if (dirty.isEmpty()) {
        return;
    }

    timer.restart();
    upload(dirty);
    const qreal transferMicros = timer.nsecsElapsed() / 1000.0;
    KisLatencyProbe::mark("wgpu_frame",
                          paintMicros,
                          transferMicros,
                          qint64(dirty.width()) * qint64(dirty.height()));

    present();
}

bool KisWgpuCanvas::ensureSurface()
{
    if (!m_d->device || m_d->surfaceFailed) {
        return false;
    }

    const WId windowId = winId();
    HWND hwnd = reinterpret_cast<HWND>(windowId);
    RECT client;
    if (!GetClientRect(hwnd, &client)) {
        warnKrita << "wgpu canvas: GetClientRect failed" << GetLastError();
        m_d->surfaceFailed = true;
        return false;
    }
    const QSize physicalSize(client.right - client.left, client.bottom - client.top);
    if (physicalSize.isEmpty()) {
        return false;
    }
    const qreal devicePixelRatio = devicePixelRatioF();

    if (m_d->surface && m_d->surfaceWindowId == windowId
        && m_d->physicalSize == physicalSize
        && qFuzzyCompare(m_d->surfaceDevicePixelRatio, devicePixelRatio)) {
        syncImage(physicalSize, devicePixelRatio);
        return true;
    }

    destroySurface();
    m_d->surfaceWindowId = windowId;
    m_d->physicalSize = physicalSize;
    m_d->surfaceDevicePixelRatio = devicePixelRatio;

    WGPUSurfaceDescriptor surfaceDescriptor = WGPU_SURFACE_DESCRIPTOR_INIT;
    WGPUSurfaceSourceWindowsHWND source = WGPU_SURFACE_SOURCE_WINDOWS_HWND_INIT;
    source.hinstance = GetModuleHandleW(nullptr);
    source.hwnd = hwnd;
    surfaceDescriptor.nextInChain = &source.chain;
    m_d->surface = wgpuInstanceCreateSurface(m_d->instance, &surfaceDescriptor);
    if (!m_d->surface) {
        warnKrita << "wgpu canvas: wgpuInstanceCreateSurface failed";
        m_d->surfaceFailed = true;
        return false;
    }

    WGPUSurfaceCapabilities capabilities = WGPU_SURFACE_CAPABILITIES_INIT;
    wgpuSurfaceGetCapabilities(m_d->surface, m_d->adapter, &capabilities);
    if (capabilities.formatCount == 0 || capabilities.presentModeCount == 0) {
        warnKrita << "wgpu canvas: the surface has no usable format or present mode";
        wgpuSurfaceCapabilitiesFreeMembers(capabilities);
        m_d->surfaceFailed = true;
        return false;
    }

    m_d->format = capabilities.formats[0];
    for (size_t i = 0; i < capabilities.formatCount; ++i) {
        if (capabilities.formats[i] == WGPUTextureFormat_BGRA8Unorm) {
            m_d->format = WGPUTextureFormat_BGRA8Unorm;
        }
    }

    bool presentModeSupported = false;
    for (size_t i = 0; i < capabilities.presentModeCount; ++i) {
        presentModeSupported |= capabilities.presentModes[i] == m_d->presentMode;
    }
    if (!presentModeSupported) {
        warnKrita << "wgpu canvas: present mode" << presentModeName(m_d->presentMode)
                  << "is not supported by the surface - using fifo";
        m_d->presentMode = WGPUPresentMode_Fifo;
    }
    presentModeSupported = false;
    for (size_t i = 0; i < capabilities.presentModeCount; ++i) {
        presentModeSupported |= capabilities.presentModes[i] == m_d->presentMode;
    }
    m_d->alphaMode = capabilities.alphaModes[0];
    wgpuSurfaceCapabilitiesFreeMembers(capabilities);
    if (!presentModeSupported) {
        warnKrita << "wgpu canvas: the surface supports neither the requested present mode nor fifo";
        m_d->surfaceFailed = true;
        return false;
    }

    warnKrita << "wgpu canvas:" << m_d->adapterName
              << "backend" << int(m_d->backendType)
              << "present" << presentModeName(m_d->presentMode)
              << "format" << int(m_d->format)
              << "size" << physicalSize;

    syncImage(physicalSize, devicePixelRatio);
    m_d->fullRepaint = true;
    return true;
}

void KisWgpuCanvas::syncImage(const QSize &physicalSize, qreal devicePixelRatio)
{
    if (m_d->image.size() != physicalSize) {
        m_d->image = QImage(physicalSize, QImage::Format_ARGB32_Premultiplied);
        m_d->image.fill(Qt::transparent);
        m_d->fullRepaint = true;
    }
    if (!qFuzzyCompare(m_d->image.devicePixelRatio(), devicePixelRatio)) {
        m_d->image.setDevicePixelRatio(devicePixelRatio);
        m_d->fullRepaint = true;
    }
}

void KisWgpuCanvas::configure()
{
    WGPUSurfaceConfiguration configuration = WGPU_SURFACE_CONFIGURATION_INIT;
    configuration.device = m_d->device;
    configuration.format = m_d->format;
    configuration.usage = WGPUTextureUsage_RenderAttachment;
    configuration.width = uint32_t(m_d->image.width());
    configuration.height = uint32_t(m_d->image.height());
    configuration.alphaMode = m_d->alphaMode;
    configuration.presentMode = m_d->presentMode;
    wgpuSurfaceConfigure(m_d->surface, &configuration);

    if (m_d->pipelineFormat != m_d->format) {
        if (m_d->pipeline) {
            wgpuRenderPipelineRelease(m_d->pipeline);
            m_d->pipeline = nullptr;
        }
        WGPUShaderSourceWGSL wgsl = WGPU_SHADER_SOURCE_WGSL_INIT;
        wgsl.code = view(k_shader);
        WGPUShaderModuleDescriptor shaderDescriptor = WGPU_SHADER_MODULE_DESCRIPTOR_INIT;
        shaderDescriptor.nextInChain = &wgsl.chain;
        WGPUShaderModule shader = wgpuDeviceCreateShaderModule(m_d->device, &shaderDescriptor);

        WGPUColorTargetState target = WGPU_COLOR_TARGET_STATE_INIT;
        target.format = m_d->format;
        WGPUFragmentState fragment = WGPU_FRAGMENT_STATE_INIT;
        fragment.module = shader;
        fragment.entryPoint = view("fs");
        fragment.targetCount = 1;
        fragment.targets = &target;
        WGPURenderPipelineDescriptor pipelineDescriptor = WGPU_RENDER_PIPELINE_DESCRIPTOR_INIT;
        pipelineDescriptor.vertex.module = shader;
        pipelineDescriptor.vertex.entryPoint = view("vs");
        pipelineDescriptor.fragment = &fragment;
        m_d->pipeline = wgpuDeviceCreateRenderPipeline(m_d->device, &pipelineDescriptor);
        wgpuShaderModuleRelease(shader);
        if (!m_d->pipeline) {
            warnKrita << "wgpu canvas: render pipeline creation failed";
            m_d->pipelineFormat = WGPUTextureFormat_Undefined;
            m_d->surfaceFailed = true;
            return;
        }
        m_d->pipelineFormat = m_d->format;
    }

    if (m_d->texture) {
        wgpuTextureRelease(m_d->texture);
        m_d->texture = nullptr;
    }
    WGPUTextureDescriptor textureDescriptor = WGPU_TEXTURE_DESCRIPTOR_INIT;
    textureDescriptor.usage = WGPUTextureUsage_TextureBinding | WGPUTextureUsage_CopyDst;
    textureDescriptor.size = {uint32_t(m_d->image.width()), uint32_t(m_d->image.height()), 1};
    textureDescriptor.format = WGPUTextureFormat_BGRA8Unorm;
    m_d->texture = wgpuDeviceCreateTexture(m_d->device, &textureDescriptor);
    if (!m_d->texture) {
        warnKrita << "wgpu canvas: texture creation failed";
        m_d->surfaceFailed = true;
        return;
    }

    if (m_d->bindGroup) {
        wgpuBindGroupRelease(m_d->bindGroup);
    }
    WGPUTextureView textureView = wgpuTextureCreateView(m_d->texture, nullptr);
    WGPUBindGroupEntry entry = WGPU_BIND_GROUP_ENTRY_INIT;
    entry.binding = 0;
    entry.textureView = textureView;
    WGPUBindGroupLayout layout = wgpuRenderPipelineGetBindGroupLayout(m_d->pipeline, 0);
    WGPUBindGroupDescriptor bindGroupDescriptor = WGPU_BIND_GROUP_DESCRIPTOR_INIT;
    bindGroupDescriptor.layout = layout;
    bindGroupDescriptor.entryCount = 1;
    bindGroupDescriptor.entries = &entry;
    m_d->bindGroup = wgpuDeviceCreateBindGroup(m_d->device, &bindGroupDescriptor);
    wgpuBindGroupLayoutRelease(layout);
    wgpuTextureViewRelease(textureView);

    m_d->surfaceConfigured = true;
    m_d->fullRepaint = true;
}

void KisWgpuCanvas::destroySurface()
{
    if (m_d->bindGroup) {
        wgpuBindGroupRelease(m_d->bindGroup);
        m_d->bindGroup = nullptr;
    }
    if (m_d->texture) {
        wgpuTextureRelease(m_d->texture);
        m_d->texture = nullptr;
    }
    if (m_d->surface) {
        wgpuSurfaceRelease(m_d->surface);
        m_d->surface = nullptr;
    }
    m_d->surfaceConfigured = false;
}

QRect KisWgpuCanvas::paintImage(const QRegion &region)
{
    const qreal devicePixelRatio = m_d->image.devicePixelRatio();
    const QRect logicalRegion = region.boundingRect();
    QRect dirty;
    if (m_d->fullRepaint) {
        dirty = m_d->image.rect();
    } else {
        const int left = int(std::floor(logicalRegion.left() * devicePixelRatio));
        const int top = int(std::floor(logicalRegion.top() * devicePixelRatio));
        const int right = int(std::ceil(logicalRegion.right() * devicePixelRatio));
        const int bottom = int(std::ceil(logicalRegion.bottom() * devicePixelRatio));
        dirty = QRect(left, top, right - left, bottom - top)
                    .adjusted(-1, -1, 1, 1)
                    .intersected(m_d->image.rect());
    }
    m_d->fullRepaint = false;
    if (dirty.isEmpty()) {
        return dirty;
    }

    const QRectF logicalDirty(dirty.x() / devicePixelRatio,
                              dirty.y() / devicePixelRatio,
                              dirty.width() / devicePixelRatio,
                              dirty.height() / devicePixelRatio);
    const QRect logicalUpdate = logicalDirty.adjusted(-1, -1, 1, 1).toAlignedRect();

    KisCoordinatesConverter *converter = coordinatesConverter();
    QPainter gc(&m_d->image);
    gc.setClipRect(logicalUpdate);

    gc.save();
    gc.setCompositionMode(QPainter::CompositionMode_Source);
    gc.fillRect(logicalUpdate, borderColor());

    QTransform checkersTransform;
    QPointF brushOrigin;
    QPolygonF polygon;
    converter->getQPainterCheckersInfo(&checkersTransform, &brushOrigin, &polygon, m_d->scrollCheckers);
    gc.setPen(Qt::NoPen);
    gc.setBrush(m_d->checkBrush);
    gc.setBrushOrigin(brushOrigin);
    gc.setTransform(checkersTransform);
    gc.drawPolygon(polygon);

    KisQPainterCanvasImage::draw(gc,
                                 *converter,
                                 m_d->prescaledProjection->prescaledQImage(),
                                 logicalUpdate);
    gc.restore();

    drawDecorations(gc, logicalUpdate);
    return dirty;
}

void KisWgpuCanvas::upload(const QRect &dirty)
{
    WGPUTexelCopyTextureInfo destination = WGPU_TEXEL_COPY_TEXTURE_INFO_INIT;
    destination.texture = m_d->texture;
    destination.origin = {uint32_t(dirty.x()), uint32_t(dirty.y()), 0};
    WGPUTexelCopyBufferLayout layout = WGPU_TEXEL_COPY_BUFFER_LAYOUT_INIT;
    layout.bytesPerRow = uint32_t(m_d->image.bytesPerLine());
    layout.rowsPerImage = uint32_t(dirty.height());
    const WGPUExtent3D extent = {uint32_t(dirty.width()), uint32_t(dirty.height()), 1};
    const size_t bytes = size_t(dirty.height() - 1) * m_d->image.bytesPerLine()
        + size_t(dirty.width()) * 4;
    wgpuQueueWriteTexture(m_d->queue,
                          &destination,
                          m_d->image.constScanLine(dirty.y()) + dirty.x() * 4,
                          bytes,
                          &layout,
                          &extent);
}

void KisWgpuCanvas::present()
{
    if (!m_d->surfaceConfigured) {
        configure();
    }
    if (m_d->surfaceFailed || !m_d->pipeline || !m_d->bindGroup || !m_d->texture) {
        return;
    }

    WGPUSurfaceTexture current = WGPU_SURFACE_TEXTURE_INIT;
    wgpuSurfaceGetCurrentTexture(m_d->surface, &current);
    if (current.status != WGPUSurfaceGetCurrentTextureStatus_SuccessOptimal
        && current.status != WGPUSurfaceGetCurrentTextureStatus_SuccessSuboptimal) {
        if (current.texture) {
            wgpuTextureRelease(current.texture);
        }
        if (int(current.status) == int(WGPUSurfaceGetCurrentTextureStatus_Occluded)) {
            QTimer::singleShot(100, this, [this] { update(); });
            return;
        }
        if (current.status == WGPUSurfaceGetCurrentTextureStatus_Outdated
            || current.status == WGPUSurfaceGetCurrentTextureStatus_Lost) {
            m_d->surfaceConfigured = false;
            m_d->fullRepaint = true;
            update();
            return;
        }
        warnKrita << "wgpu canvas: wgpuSurfaceGetCurrentTexture failed" << int(current.status);
        m_d->surfaceFailed = true;
        return;
    }

    WGPUTextureView target = wgpuTextureCreateView(current.texture, nullptr);
    WGPUCommandEncoder encoder = wgpuDeviceCreateCommandEncoder(m_d->device, nullptr);
    WGPURenderPassColorAttachment attachment = WGPU_RENDER_PASS_COLOR_ATTACHMENT_INIT;
    attachment.view = target;
    attachment.loadOp = WGPULoadOp_Clear;
    attachment.storeOp = WGPUStoreOp_Store;
    attachment.clearValue = {1, 1, 1, 1};
    WGPURenderPassDescriptor pass = WGPU_RENDER_PASS_DESCRIPTOR_INIT;
    pass.colorAttachmentCount = 1;
    pass.colorAttachments = &attachment;
    WGPURenderPassEncoder encoderPass = wgpuCommandEncoderBeginRenderPass(encoder, &pass);
    wgpuRenderPassEncoderSetPipeline(encoderPass, m_d->pipeline);
    wgpuRenderPassEncoderSetBindGroup(encoderPass, 0, m_d->bindGroup, 0, nullptr);
    wgpuRenderPassEncoderDraw(encoderPass, 6, 1, 0, 0);
    wgpuRenderPassEncoderEnd(encoderPass);
    wgpuRenderPassEncoderRelease(encoderPass);
    WGPUCommandBuffer commands = wgpuCommandEncoderFinish(encoder, nullptr);
    wgpuQueueSubmit(m_d->queue, 1, &commands);
    wgpuSurfacePresent(m_d->surface);

    wgpuCommandBufferRelease(commands);
    wgpuCommandEncoderRelease(encoder);
    wgpuTextureViewRelease(target);
    wgpuTextureRelease(current.texture);
    wgpuDevicePoll(m_d->device, false, nullptr);
}

void KisWgpuCanvas::resizeEvent(QResizeEvent *e)
{
    QSize size(e->size());
    if (size.width() <= 0) {
        size.setWidth(1);
    }
    if (size.height() <= 0) {
        size.setHeight(1);
    }

    m_d->prescaledProjection->notifyCanvasSizeChanged(size);
    destroySurface();
    m_d->fullRepaint = true;
    update();
}

void KisWgpuCanvas::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
    notifyDecorationsWindowMinimized(false);
    m_d->fullRepaint = true;
    update();
}

void KisWgpuCanvas::hideEvent(QHideEvent *e)
{
    QWidget::hideEvent(e);
    notifyDecorationsWindowMinimized(true);
}

QPaintEngine *KisWgpuCanvas::paintEngine() const
{
    return nullptr;
}

bool KisWgpuCanvas::event(QEvent *event)
{
    const bool handled = QWidget::event(event);
    if (event->type() == QEvent::WinIdChange || event->type() == QEvent::DevicePixelRatioChange) {
        destroySurface();
        m_d->fullRepaint = true;
        update();
    }
    return handled;
}

QVariant KisWgpuCanvas::inputMethodQuery(Qt::InputMethodQuery query) const
{
    return processInputMethodQuery(query);
}

void KisWgpuCanvas::inputMethodEvent(QInputMethodEvent *event)
{
    processInputMethodEvent(event);
}

void KisWgpuCanvas::focusInEvent(QFocusEvent *event)
{
    processFocusInEvent(event);
}

void KisWgpuCanvas::focusOutEvent(QFocusEvent *event)
{
    processFocusOutEvent(event);
}

void KisWgpuCanvas::channelSelectionChanged(const QBitArray &channelFlags)
{
    Q_ASSERT(m_d->prescaledProjection);
    m_d->prescaledProjection->setChannelFlags(channelFlags);
}

void KisWgpuCanvas::setDisplayConfig(const KisDisplayConfig &config)
{
    Q_ASSERT(m_d->prescaledProjection);
    m_d->prescaledProjection->setMonitorProfile(config.profile,
                                                config.intent,
                                                config.conversionFlags);
}

void KisWgpuCanvas::setDisplayFilter(QSharedPointer<KisDisplayFilter> displayFilter)
{
    Q_ASSERT(m_d->prescaledProjection);
    m_d->prescaledProjection->setDisplayFilter(displayFilter);
    canvas()->startUpdateInPatches(canvas()->image()->bounds());
}

void KisWgpuCanvas::notifyImageColorSpaceChanged(const KoColorSpace *cs)
{
    Q_UNUSED(cs);
    canvas()->startUpdateInPatches(canvas()->image()->bounds());
}

void KisWgpuCanvas::setWrapAroundViewingMode(bool value)
{
    Q_UNUSED(value);
    dbgKrita << "Wrap around viewing mode not implemented in wgpu Canvas.";
}

bool KisWgpuCanvas::wrapAroundViewingMode() const
{
    return false;
}

void KisWgpuCanvas::setWrapAroundViewingModeAxis(WrapAroundAxis value)
{
    Q_UNUSED(value);
    dbgKrita << "Wrap around viewing mode not implemented in wgpu Canvas.";
}

WrapAroundAxis KisWgpuCanvas::wrapAroundViewingModeAxis() const
{
    return WRAPAROUND_BOTH;
}

void KisWgpuCanvas::finishResizingImage(qint32 w, qint32 h)
{
    m_d->prescaledProjection->slotImageSizeChanged(w, h);
}

KisUpdateInfoSP KisWgpuCanvas::startUpdateCanvasProjection(const QRect &rc)
{
    return m_d->prescaledProjection->updateCache(rc);
}

QRect KisWgpuCanvas::updateCanvasProjection(KisUpdateInfoSP info)
{
    bool isProjectionUpdateInfo = dynamic_cast<KisProjectionUpdateInfo *>(info.data());
    if (isProjectionUpdateInfo) {
        m_d->prescaledProjection->recalculateCache(info);
        return info->dirtyViewportRect();
    } else {
        return QRect();
    }
}

void KisWgpuCanvas::slotConfigChanged()
{
    KisConfig cfg(true);

    m_d->checkBrush = QBrush(createCheckersImage());
    m_d->scrollCheckers = cfg.scrollCheckers();
    if (m_d->prescaledProjection) {
        m_d->prescaledProjection->setUpdatePatchSize(qPainterProjectionUpdatePatchSize());
    }
    notifyConfigChanged();
}

bool KisWgpuCanvas::callFocusNextPrevChild(bool next)
{
    return focusNextPrevChild(next);
}
