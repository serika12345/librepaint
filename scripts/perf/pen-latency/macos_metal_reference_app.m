// SPDX-License-Identifier: GPL-3.0-or-later
//
// Metal pointer drawing window with presentation times: the macOS reference
// that checks the capture-based measurement against the time each frame was
// actually shown (MTLDrawable presentedTime).
//
// Like reference_app.py, it draws a black 21 px square at the hover position
// and a 20 px line while the button is held, on white. The presentation mode
// is chosen with --present=<mode>:
//   per-input (the default) presents a new frame on every mouse event;
//   display-link draws input into the ink texture and presents one frame per
//   display tick, from CAMetalDisplayLink (macOS 14 and later) or CVDisplayLink
//   relayed to the main thread, with two drawables in the layer;
//   display-link-late is display-link but waits until 2 ms before the target
//   presentation time and records the wait.
// With REFERENCE_LOG set it writes the format of wayland_reference_app.c,
// which presentation_check.py reads:
//   input,<time_ns>,<x>,<y>,<pressed>
//   commit,<time_ns>,<frame>,<input_ns>
//   presented,<frame>,<time_ns>,0,0
//   discarded,<frame>
// display-link-late adds:
//   wait,<tick_ns>,<target_ns>,<wanted_ns>,<slept_ns>
// Times are mach_absolute_time in nanoseconds (presentedTime uses the same
// clock as CACurrentMediaTime), the clock of macos_capture.mm.
//
// Build: clang -fobjc-arc -O2 macos_metal_reference_app.m -framework AppKit
//        -framework Metal -framework QuartzCore -framework CoreVideo
//        -o macos_metal_reference_app

#import <AppKit/AppKit.h>
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#import <CoreVideo/CoreVideo.h>
#include <simd/simd.h>
#include <mach/mach_time.h>
#include <stdio.h>
#include <string.h>
#include <time.h>
#include <errno.h>

typedef NS_ENUM(NSInteger, PresentationMode) {
    PresentationModePerInput,
    PresentationModeDisplayLink,
    PresentationModeDisplayLinkLate,
};

static mach_timebase_info_data_t timebase;
static uint64_t nowNs(void) { return mach_absolute_time() * timebase.numer / timebase.denom; }
static FILE *logFile;
static PresentationMode presentationMode;

static NSString *const shaderSource =
    @"#include <metal_stdlib>\n"
     "using namespace metal;\n"
     "vertex float4 v(uint id [[vertex_id]], constant float4 *rects [[buffer(0)]], uint inst [[instance_id]]) {\n"
     "  float4 r = rects[inst];\n"
     "  float2 c[4] = { r.xy, float2(r.z, r.y), float2(r.x, r.w), r.zw };\n"
     "  return float4(c[id], 0, 1);\n"
     "}\n"
     "fragment float4 f() { return float4(0, 0, 0, 1); }\n";

@interface MetalView : NSView <CAMetalDisplayLinkDelegate>
@property(nonatomic) CAMetalLayer *metalLayer;
@property(nonatomic) id<MTLDevice> device;
@property(nonatomic) id<MTLCommandQueue> queue;
@property(nonatomic) id<MTLRenderPipelineState> pipeline;
@property(nonatomic) id<MTLTexture> ink;
@property(nonatomic) NSPoint hover;
@property(nonatomic) NSPoint last;
@property(nonatomic) BOOL pressed;
@property(nonatomic) BOOL hovering;
@property(nonatomic) uint64_t inputNs;
@property(nonatomic) uint32_t frameCounter;
@property(nonatomic) PresentationMode mode;
@property(nonatomic) id metalLink;
@property(nonatomic) CVDisplayLinkRef cvLink;
@property(nonatomic) BOOL linkStarted;
- (void)presentWithDrawable:(id<CAMetalDrawable>)drawable;
- (void)tickWithDrawable:(id<CAMetalDrawable>)drawable targetNs:(uint64_t)targetNs;
- (void)presentIfPerInput;
@end

// CVDisplayLink notifies on its own thread; the tick runs on the main thread
// so that drawing and presentation stay where the per-input mode runs them.
static CVReturn tickFromDisplayLink(CVDisplayLinkRef link, const CVTimeStamp *now,
                                    const CVTimeStamp *outputTime, CVOptionFlags flagsIn,
                                    CVOptionFlags *flagsOut, void *context) {
    MetalView *view = (__bridge MetalView *)context;
    uint64_t targetNs = (uint64_t)(outputTime->hostTime * (double)timebase.numer
                                   / (double)timebase.denom);
    dispatch_async(dispatch_get_main_queue(), ^{
        [view tickWithDrawable:nil targetNs:targetNs];
    });
    return kCVReturnSuccess;
}

@implementation MetalView
- (instancetype)initWithFrame:(NSRect)frame {
    self = [super initWithFrame:frame];
    self.device = MTLCreateSystemDefaultDevice();
    self.queue = [self.device newCommandQueue];
    self.wantsLayer = YES;
    self.mode = presentationMode;
    self.metalLayer = [CAMetalLayer layer];
    self.metalLayer.device = self.device;
    self.metalLayer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    self.metalLayer.framebufferOnly = NO;
    if (self.mode != PresentationModePerInput) self.metalLayer.maximumDrawableCount = 2;
    self.layer = self.metalLayer;
    NSError *error = nil;
    id<MTLLibrary> library = [self.device newLibraryWithSource:shaderSource options:nil error:&error];
    MTLRenderPipelineDescriptor *desc = [MTLRenderPipelineDescriptor new];
    desc.vertexFunction = [library newFunctionWithName:@"v"];
    desc.fragmentFunction = [library newFunctionWithName:@"f"];
    desc.colorAttachments[0].pixelFormat = MTLPixelFormatBGRA8Unorm;
    self.pipeline = [self.device newRenderPipelineStateWithDescriptor:desc error:&error];
    if (!self.pipeline) NSLog(@"pipeline: %@", error);
    return self;
}
- (BOOL)acceptsFirstMouse:(NSEvent *)event { return YES; }
- (void)updateTrackingAreas {
    [super updateTrackingAreas];
    for (NSTrackingArea *area in self.trackingAreas) [self removeTrackingArea:area];
    [self addTrackingArea:[[NSTrackingArea alloc] initWithRect:self.bounds
                                                       options:NSTrackingMouseMoved | NSTrackingActiveAlways | NSTrackingInVisibleRect
                                                         owner:self userInfo:nil]];
}
- (void)viewDidChangeBackingProperties {
    self.metalLayer.contentsScale = self.window.backingScaleFactor;
    [self resize];
}
- (void)setFrameSize:(NSSize)size { [super setFrameSize:size]; [self resize]; }
- (void)resize {
    CGFloat scale = self.window ? self.window.backingScaleFactor : 2;
    CGSize pixels = CGSizeMake(self.bounds.size.width * scale, self.bounds.size.height * scale);
    if (pixels.width < 1 || pixels.height < 1) return;
    self.metalLayer.drawableSize = pixels;
    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                                                  width:(NSUInteger)pixels.width
                                                                                 height:(NSUInteger)pixels.height
                                                                              mipmapped:NO];
    td.usage = MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead;
    self.ink = [self.device newTextureWithDescriptor:td];
    [self renderTo:self.ink clear:YES rects:nil count:0];
    [self present];
}
// Points in view coordinates (origin bottom-left) to normalized device rectangles.
- (simd_float4)rectAt:(NSPoint)p half:(CGFloat)half {
    CGFloat w = self.bounds.size.width, h = self.bounds.size.height;
    return (simd_float4){(float)((p.x - half) / w * 2 - 1), (float)((p.y - half) / h * 2 - 1),
                         (float)((p.x + half) / w * 2 - 1), (float)((p.y + half) / h * 2 - 1)};
}
- (void)renderTo:(id<MTLTexture>)texture clear:(BOOL)clear rects:(const simd_float4 *)rects count:(NSUInteger)count {
    id<MTLCommandBuffer> cmd = [self.queue commandBuffer];
    [self encodeTo:texture clear:clear rects:rects count:count in:cmd];
    [cmd commit];
}
- (void)encodeTo:(id<MTLTexture>)texture clear:(BOOL)clear rects:(const simd_float4 *)rects count:(NSUInteger)count
              in:(id<MTLCommandBuffer>)cmd {
    MTLRenderPassDescriptor *pass = [MTLRenderPassDescriptor renderPassDescriptor];
    pass.colorAttachments[0].texture = texture;
    pass.colorAttachments[0].loadAction = clear ? MTLLoadActionClear : MTLLoadActionLoad;
    pass.colorAttachments[0].clearColor = MTLClearColorMake(1, 1, 1, 1);
    pass.colorAttachments[0].storeAction = MTLStoreActionStore;
    id<MTLRenderCommandEncoder> enc = [cmd renderCommandEncoderWithDescriptor:pass];
    if (count) {
        [enc setRenderPipelineState:self.pipeline];
        [enc setVertexBytes:rects length:sizeof(simd_float4) * count atIndex:0];
        [enc drawPrimitives:MTLPrimitiveTypeTriangleStrip vertexStart:0 vertexCount:4 instanceCount:count];
    }
    [enc endEncoding];
}
- (void)strokeTo:(NSPoint)p {
    CGFloat dx = p.x - self.last.x, dy = p.y - self.last.y;
    NSUInteger steps = (NSUInteger)(sqrt(dx * dx + dy * dy) / 2) + 1;
    simd_float4 *rects = calloc(steps + 1, sizeof(simd_float4));
    for (NSUInteger i = 0; i <= steps; ++i)
        rects[i] = [self rectAt:NSMakePoint(self.last.x + dx * i / steps, self.last.y + dy * i / steps) half:10];
    [self renderTo:self.ink clear:NO rects:rects count:steps + 1];
    free(rects);
    self.last = p;
}
- (void)present {
    [self presentWithDrawable:[self.metalLayer nextDrawable]];
}
- (void)presentWithDrawable:(id<CAMetalDrawable>)drawable {
    if (!drawable || !self.ink) return;
    id<MTLCommandBuffer> cmd = [self.queue commandBuffer];
    id<MTLBlitCommandEncoder> blit = [cmd blitCommandEncoder];
    [blit copyFromTexture:self.ink toTexture:drawable.texture];
    [blit endEncoding];
    simd_float4 square = [self rectAt:self.hover half:10.5];
    [self encodeTo:drawable.texture clear:NO rects:&square count:(self.hovering && !self.pressed) ? 1 : 0 in:cmd];
    uint32_t frame = ++self.frameCounter;
    [drawable addPresentedHandler:^(id<MTLDrawable> d) {
        if (!logFile) return;
        if (d.presentedTime > 0)
            fprintf(logFile, "presented,%u,%llu,0,0\n", frame, (unsigned long long)(d.presentedTime * 1e9));
        else
            fprintf(logFile, "discarded,%u\n", frame);
    }];
    [cmd presentDrawable:drawable];
    [cmd commit];
    if (logFile) fprintf(logFile, "commit,%llu,%u,%llu\n", (unsigned long long)nowNs(), frame, (unsigned long long)self.inputNs);
}
// One tick of the display: in the late mode wait until 2 ms before the target
// presentation time and record the wait, then present once. CAMetalDisplayLink
// hands over the drawable it reserved for this tick, which is the one drawable
// of the tick; CVDisplayLink only notifies, so the drawable is taken here.
- (void)tickWithDrawable:(id<CAMetalDrawable>)drawable targetNs:(uint64_t)targetNs {
    uint64_t tick = nowNs();
    if (self.mode == PresentationModeDisplayLinkLate) {
        int64_t wanted = (int64_t)targetNs - 2000000 - (int64_t)tick;
        uint64_t slept = 0;
        if (wanted > 0) {
            uint64_t start = nowNs();
            struct timespec ts = {(time_t)(wanted / 1000000000), (long)(wanted % 1000000000)};
            while (nanosleep(&ts, &ts) == -1 && errno == EINTR) {}
            slept = nowNs() - start;
        }
        if (logFile)
            fprintf(logFile, "wait,%llu,%llu,%lld,%llu\n", (unsigned long long)tick,
                    (unsigned long long)targetNs, (long long)wanted, (unsigned long long)slept);
    }
    if (!drawable) drawable = [self.metalLayer nextDrawable];
    [self presentWithDrawable:drawable];
}
- (void)metalDisplayLink:(CAMetalDisplayLink *)link needsUpdate:(CAMetalDisplayLinkUpdate *)update {
    uint64_t targetNs = (uint64_t)(update.targetPresentationTimestamp * 1e9);
    [self tickWithDrawable:update.drawable targetNs:targetNs];
}
- (void)startPresentation {
    if (self.mode == PresentationModePerInput || self.linkStarted) return;
    self.linkStarted = YES;
    if (@available(macOS 14.0, *)) {
        CAMetalDisplayLink *link = [[CAMetalDisplayLink alloc] initWithMetalLayer:self.metalLayer];
        link.delegate = self;
        [link addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
        self.metalLink = link;
    } else {
        CVDisplayLinkRef link = NULL;
        CVDisplayLinkCreateWithActiveCGDisplays(&link);
        CVDisplayLinkSetOutputCallback(link, tickFromDisplayLink, (__bridge void *)self);
        CVDisplayLinkStart(link);
        self.cvLink = link;
    }
}
- (void)dealloc {
    if (self.metalLink) [(CAMetalDisplayLink *)self.metalLink invalidate];
    if (self.cvLink) {
        CVDisplayLinkStop(self.cvLink);
        CVDisplayLinkRelease(self.cvLink);
    }
}
- (void)presentIfPerInput {
    if (self.mode == PresentationModePerInput) [self present];
}
- (void)record:(NSPoint)p {
    self.inputNs = nowNs();
    if (logFile) fprintf(logFile, "input,%llu,%.2f,%.2f,%d\n", (unsigned long long)self.inputNs, p.x, p.y, self.pressed);
}
- (NSPoint)at:(NSEvent *)event { return [self convertPoint:event.locationInWindow fromView:nil]; }
- (void)mouseMoved:(NSEvent *)event {
    self.hover = [self at:event]; self.hovering = YES; [self record:self.hover]; [self presentIfPerInput];
}
- (void)mouseDown:(NSEvent *)event {
    self.pressed = YES; self.last = [self at:event]; [self record:self.last]; [self strokeTo:self.last]; [self presentIfPerInput];
}
- (void)mouseDragged:(NSEvent *)event {
    NSPoint p = [self at:event]; [self record:p]; [self strokeTo:p]; [self presentIfPerInput];
}
- (void)mouseUp:(NSEvent *)event { self.pressed = NO; [self mouseMoved:event]; }
@end

int main(int argc, char **argv) {
    @autoreleasepool {
        presentationMode = PresentationModePerInput;
        for (int i = 1; i < argc; ++i) {
            if (strncmp(argv[i], "--present=", 10) != 0) continue;
            const char *value = argv[i] + 10;
            if (strcmp(value, "per-input") == 0) presentationMode = PresentationModePerInput;
            else if (strcmp(value, "display-link") == 0) presentationMode = PresentationModeDisplayLink;
            else if (strcmp(value, "display-link-late") == 0) presentationMode = PresentationModeDisplayLinkLate;
            else { fprintf(stderr, "unknown --present mode: %s\n", value); return 2; }
        }
        mach_timebase_info(&timebase);
        const char *path = getenv("REFERENCE_LOG");
        if (path) { logFile = fopen(path, "w"); setvbuf(logFile, NULL, _IOLBF, 0); }
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        NSRect screen = [NSScreen mainScreen].visibleFrame;
        NSRect frame = NSInsetRect(screen, screen.size.width * 0.1, screen.size.height * 0.1);
        NSWindow *window = [[NSWindow alloc] initWithContentRect:frame
                                                       styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable
                                                         backing:NSBackingStoreBuffered defer:NO];
        MetalView *view = [[MetalView alloc] initWithFrame:NSMakeRect(0, 0, frame.size.width, frame.size.height)];
        window.contentView = view;
        window.acceptsMouseMovedEvents = YES;
        [window makeKeyAndOrderFront:nil];
        [NSApp activateIgnoringOtherApps:YES];
        [view startPresentation];
        [NSApp run];
    }
    return 0;
}
