// SPDX-License-Identifier: GPL-3.0-or-later
//
// UI tests that send synthesized Apple Pencil strokes on the iPad for the pen
// latency measurement (run-ipad.sh), and testDrive, which performs the taps,
// typing and screenshots that drive.sh sends for checks on the device.
//
// XCTest synthesizes only finger touches. The strokes are built with Recap,
// the private event stream framework of the system, from its pencil
// digitizer sender, and handed to testmanagerd through the runner's private
// daemon proxy (_XCT_playBackHIDEventRecordingFromData:reply:). The public
// wrappers of that call (XCUIDevice and XCUIElement) refuse it on devices
// without Apple's internal security policies; testmanagerd itself plays the
// stream.
//
// testmanagerd plays the stream through a unit frame and then divides the
// locations by the panel's size in its native portrait orientation, while
// Recap writes locations as fractions of that size. stretchedForPlayback:
// multiplies the locations by the size first. Locations here are therefore
// native portrait points; testCalibrate maps them to window points.
//
// Pressure is set per sample on the stylus child event (field 0xB000A) on
// the device's scale of 0 to 700; UIKit reports force = pressure / 120.
#import <XCTest/XCTest.h>
#import <objc/message.h>
#import <objc/runtime.h>
#include <dlfcn.h>

typedef struct __IOHIDEvent *IOHIDEventRef;
// IOKit's HID event accessors, looked up at run time so the test bundle links
// only XCTest.
static void (*IOHIDEventSetFloatValue)(IOHIDEventRef, uint32_t, double);
static int64_t (*IOHIDEventGetIntegerValue)(IOHIDEventRef, uint32_t);
static CFArrayRef (*IOHIDEventGetChildren)(IOHIDEventRef);
enum { kFieldTouch = 0xB0009, kFieldPressure = 0xB000A };

static void loadFrameworks(void)
{
    void *iokit = dlopen("/System/Library/Frameworks/IOKit.framework/IOKit", RTLD_NOW);
    IOHIDEventSetFloatValue = dlsym(iokit, "IOHIDEventSetFloatValue");
    IOHIDEventGetIntegerValue = dlsym(iokit, "IOHIDEventGetIntegerValue");
    IOHIDEventGetChildren = dlsym(iokit, "IOHIDEventGetChildren");
    dlopen("/System/Library/PrivateFrameworks/Recap.framework/Recap", RTLD_NOW);
}

@interface PencilProbeTests : XCTestCase
@property XCUIApplication *app;
@end

// Qt's text input is no accessibility element with keyboard focus, so
// typeText: finds nothing to type into. Press the keys of the software
// keyboard instead, which shows once the text field has been tapped. A
// character that the current plane of the keyboard lacks is looked up after
// switching through the shift and number planes. "\b" deletes and "\n"
// presses return.
static XCUIElement *keyboardKey(XCUIElement *keyboard, NSString *label)
{
    XCUIElement *key = keyboard.keys[label];
    if (key.exists) return key;
    key = keyboard.buttons[label];
    return key.exists ? key : nil;
}

static NSString *typeOnKeyboard(XCUIApplication *app, NSString *text)
{
    XCUIElement *keyboard = app.keyboards.firstMatch;
    if (!keyboard.exists) return @"no keyboard: tap the text field first";
    NSArray<NSString *> *planeKeys = @[@"shift", @"more", @"shift", @"more"];
    __block NSString *failure = nil;
    [text enumerateSubstringsInRange:NSMakeRange(0, text.length)
                             options:NSStringEnumerationByComposedCharacterSequences
                          usingBlock:^(NSString *character, NSRange, NSRange, BOOL *stop) {
        NSString *label = character;
        if ([character isEqualToString:@"\b"]) label = @"delete";
        else if ([character isEqualToString:@"\n"]) label = @"Return";
        else if ([character isEqualToString:@" "]) label = @"space";
        XCUIElement *key = keyboardKey(keyboard, label);
        for (NSUInteger i = 0; !key && i < planeKeys.count; ++i) {
            XCUIElement *plane = keyboardKey(keyboard, planeKeys[i]);
            if (!plane) continue;
            [plane tap];
            key = keyboardKey(keyboard, label);
        }
        if (!key) {
            failure = [NSString stringWithFormat:@"no key %@ on the keyboard", label];
            *stop = YES;
            return;
        }
        [key tap];
    }];
    return failure ?: @"ok";
}

@implementation PencilProbeTests

- (void)setUp
{
    self.continueAfterFailure = NO;
    loadFrameworks();
    XCTAssertNotEqual(IOHIDEventSetFloatValue, NULL);
    XCTAssertNotNil(NSClassFromString(@"RCPSyntheticEventStream"));
    // testPlayPlan draws into the measured application and testFlash starts
    // the probe in flash mode, so neither uses this default application.
    // testDrive drives whichever application drive.sh names.
    if ([self.name containsString:@"testPlayPlan"] || [self.name containsString:@"testFlash"] ||
        [self.name containsString:@"testDrive"]) return;
    self.app = [XCUIApplication new];
    [self.app launch];
    XCTAssertTrue([self.app.staticTexts[@"status"] waitForExistenceWithTimeout:10]);
}

- (NSString *)status
{
    XCUIElement *label = self.app.staticTexts[@"status"];
    return [NSString stringWithFormat:@"%@ | %@", label.label, label.value];
}

- (id)daemonProxy
{
    id session = [NSClassFromString(@"XCTRunnerDaemonSession") performSelector:@selector(sharedSession)];
    return [session performSelector:@selector(daemonProxy)];
}

- (id)pencilSender
{
    return [NSClassFromString(@"RCPEventSenderProperties") performSelector:@selector(pencilDigitizerSender)];
}

- (CGSize)nativeSize
{
    id environment = [NSClassFromString(@"RCPEventEnvironment") performSelector:@selector(currentEnvironment)];
    id screen = [[environment performSelector:@selector(screens)] firstObject];
    return ((CGSize(*)(id, SEL))objc_msgSend)(screen, @selector(pointSize));
}

- (NSData *)stretchedForPlayback:(id)stream
{
    const CGSize native = [self nativeSize];
    const CGAffineTransform stretch = {native.width, 0, 0, native.height, 0, 0};
    ((void(*)(id, SEL, CGAffineTransform))objc_msgSend)(stream, @selector(transformDigitizerEventLocationsWithTransform:), stretch);
    return [stream performSelector:@selector(dataRepresentation)];
}

- (void)play:(id)stream
{
    XCTestExpectation *played = [self expectationWithDescription:@"playback"];
    ((void(*)(id, SEL, id, id))objc_msgSend)([self daemonProxy], NSSelectorFromString(@"_XCT_playBackHIDEventRecordingFromData:reply:"),
        [self stretchedForPlayback:stream], ^(NSError *error) {
            if (error) NSLog(@"PencilProbe playback error %@", error);
            [played fulfill];
        });
    [self waitForExpectations:@[played] timeout:120];
}

// Taps three native points into the probe application and logs where its
// window receives them: ipad_measure.py calibration reads the CAL lines.
- (void)testCalibrate
{
    const CGSize size = self.app.frame.size;
    NSLog(@"PencilProbe app frame %gx%g orientation %ld", size.width, size.height, (long)[XCUIDevice sharedDevice].orientation);
    const CGSize native = [self nativeSize];
    const double points[3][2] = {{0.25, 0.25}, {0.75, 0.25}, {0.25, 0.75}};
    id pencil = [self pencilSender];
    for (int i = 0; i < 3; i++) {
        const CGPoint point = CGPointMake(native.width * points[i][0], native.height * points[i][1]);
        id stream = ((id(*)(id, SEL, id))objc_msgSend)(NSClassFromString(@"RCPSyntheticEventStream"), @selector(eventStreamWithEventActions:), ^(id composer) {
            ((void(*)(id, SEL, id, id))objc_msgSend)(composer, @selector(composeWithSender:actionBlock:), pencil, ^(id p) {
                ((void(*)(id, SEL, CGPoint, CGPoint, double, double))objc_msgSend)(p, @selector(dragWithStartPoint:endPoint:duration:pressure:), point, point, 0.1, 0.5);
            });
        });
        [self play:stream];
        [NSThread sleepForTimeInterval:1];
        NSLog(@"PencilProbe CAL point %g,%g -> %@", point.x, point.y, [self status]);
    }
}

// Flashes the probe window for the clock calibration. The probe writes the
// samples under the identifier and the test logs that identifier, so
// run-ipad.sh copies the file after the last capture instead of launching the
// probe through devicectl or copying the file while the capture runs.
- (void)testFlash
{
    // The identifier names the probe file, and the test log carries it back so
    // run-ipad.sh can copy the file after the last capture.
    NSString *identifier = [NSString stringWithFormat:@"%lld", (long long)([NSDate date].timeIntervalSince1970 * 1000)];
    NSLog(@"PencilProbe FLASHID %@", identifier);
    XCUIApplication *probe = [[XCUIApplication alloc] initWithBundleIdentifier:@"local.librepaint.pencilprobe"];
    probe.launchArguments = @[@"-flash", @"-flash-id", identifier];
    [probe launch];
    [NSThread sleepForTimeInterval:12];
    [probe terminate];
}

// Plays the strokes of tmp/plan.json (ipad_measure.py plan) into the
// application named there, one playback per stroke:
// {"bundle": "...", "rate": 240, "gap": 1.0, "pressure": 350,
//  "strokes": [{"from": [x, y], "to": [x, y], "seconds": s, "dwell": d}]}
// Points are native portrait points. Each stroke touches down, rests for
// dwell, moves at constant speed for seconds, rests again and lifts.
- (void)testPlayPlan
{
    NSData *json = [NSData dataWithContentsOfFile:[NSTemporaryDirectory() stringByAppendingPathComponent:@"plan.json"]];
    XCTAssertNotNil(json);
    NSDictionary *plan = [NSJSONSerialization JSONObjectWithData:json options:0 error:NULL];
    XCUIApplication *target = [[XCUIApplication alloc] initWithBundleIdentifier:plan[@"bundle"]];
    [target activate];
    [NSThread sleepForTimeInterval:2];
    const long rate = [plan[@"rate"] longValue];
    const double pressure = [plan[@"pressure"] doubleValue], gap = [plan[@"gap"] doubleValue];
    id pencil = [self pencilSender];
    int index = 0;
    for (NSDictionary *stroke in plan[@"strokes"]) {
        const CGPoint a = CGPointMake([stroke[@"from"][0] doubleValue], [stroke[@"from"][1] doubleValue]);
        const CGPoint b = CGPointMake([stroke[@"to"][0] doubleValue], [stroke[@"to"][1] doubleValue]);
        const double seconds = [stroke[@"seconds"] doubleValue], dwell = [stroke[@"dwell"] doubleValue];
        id stream = ((id(*)(id, SEL, id))objc_msgSend)(NSClassFromString(@"RCPSyntheticEventStream"), @selector(eventStreamWithEventActions:), ^(id composer) {
            ((void(*)(id, SEL, id, id))objc_msgSend)(composer, @selector(composeWithSender:actionBlock:), pencil, ^(id p) {
                ((void(*)(id, SEL, long))objc_msgSend)(p, @selector(setTouchFrequency:), rate);
                CGPoint start[1] = {a};
                ((void(*)(id, SEL, CGPoint *, unsigned long))objc_msgSend)(p, @selector(touchDownAtPoints:touchCount:), start, 1);
                ((void(*)(id, SEL, CGPoint, double))objc_msgSend)(p, @selector(moveToPoint:duration:), a, dwell);
                ((void(*)(id, SEL, CGPoint, double))objc_msgSend)(p, @selector(moveToPoint:duration:), b, seconds);
                ((void(*)(id, SEL, CGPoint, double))objc_msgSend)(p, @selector(moveToPoint:duration:), b, dwell);
                ((void(*)(id, SEL))objc_msgSend)(p, @selector(liftUpAtAllActivePoints));
            });
        });
        NSArray *events = [stream performSelector:@selector(events)];
        int touching = 0;
        for (id event in events) {
            IOHIDEventRef hid = (IOHIDEventRef)((void *(*)(id, SEL))objc_msgSend)(event, @selector(hidEvent));
            CFArrayRef children = IOHIDEventGetChildren(hid);
            if (!children || !CFArrayGetCount(children)) continue;
            IOHIDEventRef stylus = (IOHIDEventRef)CFArrayGetValueAtIndex(children, 0);
            if (IOHIDEventGetIntegerValue(stylus, kFieldTouch)) {
                IOHIDEventSetFloatValue(stylus, kFieldPressure, pressure);
                touching++;
            }
        }
        [self play:stream];
        NSLog(@"PencilProbe PLAN stroke %d events %lu touching %d", index++, (unsigned long)events.count, touching);
        [NSThread sleepForTimeInterval:gap];
    }
}

// Performs the commands that drive.sh writes as tmp/drive/cmd-<n>.json, one
// at a time from n = 1, and answers each with tmp/drive/done-<n> holding "ok"
// or the failure. A screenshot goes to tmp/drive/shot-<n>.png. The test ends
// at a quit command or after an hour.
- (void)testDrive
{
    NSFileManager *fm = NSFileManager.defaultManager;
    NSString *dir = [NSTemporaryDirectory() stringByAppendingPathComponent:@"drive"];
    // Answers left by an earlier run would reach drive.sh before this run acts.
    [fm removeItemAtPath:dir error:NULL];
    [fm createDirectoryAtPath:dir withIntermediateDirectories:YES attributes:nil error:NULL];
    NSString *(^path)(NSString *, long) = ^(NSString *kind, long n) {
        return [dir stringByAppendingPathComponent:[NSString stringWithFormat:@"%@-%ld", kind, n]];
    };
    XCUIApplication *target = nil;
    NSDate *deadline = [NSDate dateWithTimeIntervalSinceNow:3600];
    for (long n = 1; deadline.timeIntervalSinceNow > 0;) {
        NSString *cmdPath = [path(@"cmd", n) stringByAppendingString:@".json"];
        NSData *json = [NSData dataWithContentsOfFile:cmdPath];
        if (!json) {
            [NSThread sleepForTimeInterval:0.2];
            continue;
        }
        NSDictionary *cmd = [NSJSONSerialization JSONObjectWithData:json options:0 error:NULL];
        NSString *op = cmd[@"op"];
        NSString *result = @"ok";
        BOOL quit = NO;
        @try {
            if (cmd[@"bundle"]) target = [[XCUIApplication alloc] initWithBundleIdentifier:cmd[@"bundle"]];
            XCUICoordinate *origin = [target coordinateWithNormalizedOffset:CGVectorMake(0, 0)];
            XCUICoordinate *(^at)(NSString *, NSString *) = ^(NSString *x, NSString *y) {
                return [origin coordinateWithOffset:CGVectorMake([cmd[x] doubleValue], [cmd[y] doubleValue])];
            };
            if ([op isEqualToString:@"quit"]) {
                quit = YES;
            } else if ([op isEqualToString:@"shot"]) {
                // The screenshot is in device pixels. The answer carries the
                // screen size in points, which drive.sh scales the image to,
                // because this bundle links only XCTest and cannot draw it.
                // PNGRepresentation keeps the pixels in the panel's own
                // orientation and drops the image orientation, so the answer
                // also carries the clockwise turn that shows the screen
                // upright.
                XCUIScreenshot *shot = XCUIScreen.mainScreen.screenshot;
                [shot.PNGRepresentation writeToFile:[path(@"shot", n) stringByAppendingString:@".png"] atomically:YES];
                const CGSize size = [[XCUIApplication alloc] initWithBundleIdentifier:@"com.apple.springboard"].frame.size;
                int degrees = 0;
                switch (shot.image.imageOrientation) {
                case UIImageOrientationRight: degrees = 90; break;
                case UIImageOrientationDown: degrees = 180; break;
                case UIImageOrientationLeft: degrees = 270; break;
                default: break;
                }
                result = [NSString stringWithFormat:@"ok %.0f %d", MAX(size.width, size.height), degrees];
            } else if (!target) {
                result = @"no application: send launch or activate with a bundle first";
            } else if ([op isEqualToString:@"launch"]) {
                if (cmd[@"args"]) target.launchArguments = cmd[@"args"];
                [target launch];
            } else if ([op isEqualToString:@"activate"]) {
                [target activate];
            } else if ([op isEqualToString:@"terminate"]) {
                [target terminate];
            } else if ([op isEqualToString:@"tap"]) {
                [at(@"x", @"y") tap];
            } else if ([op isEqualToString:@"press"]) {
                [at(@"x", @"y") pressForDuration:[cmd[@"seconds"] doubleValue]];
            } else if ([op isEqualToString:@"drag"]) {
                [at(@"x", @"y") pressForDuration:0.1 thenDragToCoordinate:at(@"x2", @"y2")];
            } else if ([op isEqualToString:@"type"]) {
                result = typeOnKeyboard(target, cmd[@"text"]);
            } else {
                result = [NSString stringWithFormat:@"unknown op %@", op];
            }
        } @catch (NSException *e) {
            result = [NSString stringWithFormat:@"exception %@", e.reason];
        }
        [fm removeItemAtPath:cmdPath error:NULL];
        [result writeToFile:path(@"done", n) atomically:YES encoding:NSUTF8StringEncoding error:NULL];
        if (quit) return;
        n++;
    }
}

@end
