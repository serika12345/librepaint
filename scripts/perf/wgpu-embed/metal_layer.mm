// SPDX-License-Identifier: GPL-3.0-or-later
//
// macOS part of wgpu_embed_check: gives the canvas's NSView a CAMetalLayer
// for the wgpu surface. The view belongs to a native child widget with
// Qt::WA_PaintOnScreen, so Qt paints nothing into it.

#import <AppKit/AppKit.h>
#import <QuartzCore/CAMetalLayer.h>
#import <QuartzCore/CATransaction.h>

void *wgpuEmbedMetalLayer(void *nsView)
{
    NSView *view = (__bridge NSView *)nsView;
    CAMetalLayer *layer = [CAMetalLayer layer];
    layer.contentsScale = view.window.backingScaleFactor;
    layer.opaque = YES;
    view.wantsLayer = YES;
    view.layer = layer;
    return (__bridge void *)layer;
}

// Sends the pending Core Animation changes of this thread to the window
// server now instead of at the end of the run loop pass (--ca-flush).
void wgpuEmbedFlushTransaction()
{
    [CATransaction flush];
}

// --canvas metal: Metal on the canvas's NSView without wgpu or Qt's RHI, as
// macos_metal_reference_app.m presents, inside a Qt window. Each drawable
// reports whether it was shown, so a frame that does not reach the screen is
// told apart from one that the capture misses.
#import <Metal/Metal.h>

static NSString *const s_composeSource =
    @"#include <metal_stdlib>\n"
     "using namespace metal;\n"
     "vertex float4 v(uint id [[vertex_id]]) {\n"
     "  float2 p = float2((id << 1) & 2, id & 2);\n"
     "  return float4(p * 2.0 - 1.0, 0, 1);\n"
     "}\n"
     "fragment float4 f(float4 pos [[position]], texture2d<float> ink [[texture(0)]],\n"
     "                  texture2d<float> over [[texture(1)]]) {\n"
     "  uint2 c = uint2(pos.xy);\n"
     "  float4 i = ink.read(c);\n"
     "  float4 o = over.read(c);\n"
     "  return float4(o.rgb + i.rgb * (1.0 - o.a), 1.0);\n"
     "}\n";

@interface WgpuEmbedMetalPresenter : NSObject
@property(nonatomic) CAMetalLayer *layer;
@property(nonatomic) id<MTLDevice> device;
@property(nonatomic) id<MTLCommandQueue> queue;
@property(nonatomic) id<MTLRenderPipelineState> pipeline;
@property(nonatomic) id<MTLTexture> ink;
@property(nonatomic) id<MTLTexture> over;
@end
@implementation WgpuEmbedMetalPresenter
@end

void *wgpuEmbedMetalCreate(void *nsView, bool displaySync)
{
    WgpuEmbedMetalPresenter *p = [WgpuEmbedMetalPresenter new];
    p.layer = (__bridge CAMetalLayer *)wgpuEmbedMetalLayer(nsView);
    p.device = MTLCreateSystemDefaultDevice();
    p.queue = [p.device newCommandQueue];
    p.layer.device = p.device;
    p.layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    p.layer.displaySyncEnabled = displaySync;
    NSError *error = nil;
    id<MTLLibrary> library = [p.device newLibraryWithSource:s_composeSource options:nil error:&error];
    MTLRenderPipelineDescriptor *desc = [MTLRenderPipelineDescriptor new];
    desc.vertexFunction = [library newFunctionWithName:@"v"];
    desc.fragmentFunction = [library newFunctionWithName:@"f"];
    desc.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
    p.pipeline = [p.device newRenderPipelineStateWithDescriptor:desc error:&error];
    if (!p.pipeline) NSLog(@"metal pipeline: %@", error);
    return (__bridge_retained void *)p;
}

void wgpuEmbedMetalResize(void *presenter, int width, int height)
{
    WgpuEmbedMetalPresenter *p = (__bridge WgpuEmbedMetalPresenter *)presenter;
    p.layer.drawableSize = CGSizeMake(width, height);
    MTLTextureDescriptor *desc = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                     width:width height:height mipmapped:NO];
    desc.usage = MTLTextureUsageShaderRead;
    p.ink = [p.device newTextureWithDescriptor:desc];
    p.over = [p.device newTextureWithDescriptor:desc];
}

void wgpuEmbedMetalUpload(void *presenter, int which, const void *bits, int stride, int x, int y, int width, int height)
{
    WgpuEmbedMetalPresenter *p = (__bridge WgpuEmbedMetalPresenter *)presenter;
    id<MTLTexture> texture = which ? p.over : p.ink;
    const char *origin = static_cast<const char *>(bits) + size_t(y) * stride + size_t(x) * 4;
    [texture replaceRegion:MTLRegionMake2D(x, y, width, height) mipmapLevel:0 withBytes:origin bytesPerRow:stride];
}

// report(frame, delay_ns): time from the commit until the drawable was shown,
// or -1 when it was discarded.
bool wgpuEmbedMetalPresent(void *presenter, int frame, void (*report)(int, long long))
{
    WgpuEmbedMetalPresenter *p = (__bridge WgpuEmbedMetalPresenter *)presenter;
    id<CAMetalDrawable> drawable = [p.layer nextDrawable];
    if (!drawable) return false;
    id<MTLCommandBuffer> cmd = [p.queue commandBuffer];
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = drawable.texture;
    pass.colorAttachments[0].loadAction = MTLLoadActionDontCare;
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> enc = [cmd renderCommandEncoderWithDescriptor:pass];
    [enc setRenderPipelineState:p.pipeline];
    [enc setFragmentTexture:p.ink atIndex:0];
    [enc setFragmentTexture:p.over atIndex:1];
    [enc drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:3];
    [enc endEncoding];
    const CFTimeInterval committed = CACurrentMediaTime();
    [drawable addPresentedHandler:^(id<MTLDrawable> d) {
        report(frame, d.presentedTime > 0 ? (long long)((d.presentedTime - committed) * 1e9) : -1);
    }];
    [cmd presentDrawable:drawable];
    [cmd commit];
    return true;
}
