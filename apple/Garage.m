/* Garage on iPhone, iPad and Mac: the same pages as the Android app (../web, through ../web/build-web.py) in a WKWebView, with the
   garage in an SQLite file of its own (store.c). The recorder and the database viewer are not here.

   Nothing here connects to anything, and the pages cannot either: they come out of the app's own folder through the scheme
   "garage:", every http, https, ws and wss load is blocked by a content rule, the pages' own policy (CSP) allows no connection,
   and a link to anywhere else is refused.

   GARAGE_TEST builds run testflow.js in the page and write its report to the Documents folder; see test.sh. */
#import <Foundation/Foundation.h>
#import <TargetConditionals.h>
#import <WebKit/WebKit.h>
#if TARGET_OS_OSX
#import <AppKit/AppKit.h>
#else
#import <UIKit/UIKit.h>
#endif
#include "store.h"

static NSString *const START = @"garage://app/index.html";
static NSString *const POLICY = @"default-src 'none'; script-src 'self' garage: 'wasm-unsafe-eval'; style-src 'self' garage: 'unsafe-inline'; "
                                 "img-src 'self' garage: data: blob:; connect-src 'none'; form-action 'none'; base-uri 'none'; frame-src 'none'";
static NSString *const BLOCK = @"[{\"trigger\":{\"url-filter\":\"^https?://\"},\"action\":{\"type\":\"block\"}},"
                                "{\"trigger\":{\"url-filter\":\"^wss?://\"},\"action\":{\"type\":\"block\"}}]";

/* window.scheduleNative is what ../web/store.js and app.js look for: the garage's file, and saving a file. "" is success. */
static NSString *const BRIDGE =
    @"window.scheduleNative = {"
     "request: (method, path, body) => webkit.messageHandlers.garageStore.postMessage({method, path, body: body === null ? '' : JSON.stringify(body)}),"
     "saveFile: (name, text) => webkit.messageHandlers.garageSave.postMessage({name, text}).then((wrong) => { if (wrong) throw Error(wrong); })};";

@interface Garage : NSObject <WKScriptMessageHandlerWithReply, WKURLSchemeHandler, WKNavigationDelegate, WKUIDelegate>
@property(strong) WKWebView *web;
@property(copy) void (^save)(NSString *name, NSData *data, void (^done)(NSString *wrong));
@end

@implementation Garage {
    sqlite3 *db;
    NSString *wrong;
    dispatch_queue_t disk;
}

- (instancetype)init {
    self = [super init];
    disk = dispatch_queue_create("garage.disk", DISPATCH_QUEUE_SERIAL);
    NSFileManager *files = NSFileManager.defaultManager;
    NSURL *folder = [files URLsForDirectory:NSApplicationSupportDirectory inDomains:NSUserDomainMask].firstObject;
#ifdef GARAGE_TEST
    folder = [folder URLByAppendingPathComponent:@"GarageTest" isDirectory:YES];
#else
    folder = [folder URLByAppendingPathComponent:@"Garage" isDirectory:YES];
#endif
    NSError *error = nil;
    if (![files createDirectoryAtURL:folder withIntermediateDirectories:YES attributes:@{NSFilePosixPermissions : @0700} error:&error])
        wrong = error.localizedDescription;
    else {
        int rc = garage_open([folder URLByAppendingPathComponent:@"garage.sqlite3"].path.fileSystemRepresentation, &db);
        if (rc != SQLITE_OK) wrong = [NSString stringWithFormat:@"The garage's file could not be opened: %s.", sqlite3_errstr(rc)];
    }
    WKWebViewConfiguration *c = [WKWebViewConfiguration new];
    [c setURLSchemeHandler:self forURLScheme:@"garage"];
    WKUserContentController *content = c.userContentController;
    for (NSString *name in @[ @"garageStore", @"garageSave", @"garageTest" ])
        [content addScriptMessageHandlerWithReply:self contentWorld:WKContentWorld.pageWorld name:name];
    [content addUserScript:[[WKUserScript alloc] initWithSource:BRIDGE injectionTime:WKUserScriptInjectionTimeAtDocumentStart forMainFrameOnly:YES]];
    self.web = [[WKWebView alloc] initWithFrame:CGRectZero configuration:c];
    self.web.navigationDelegate = self;
    self.web.UIDelegate = self;
    [WKContentRuleListStore.defaultStore compileContentRuleListForIdentifier:@"no-network" encodedContentRuleList:BLOCK
        completionHandler:^(WKContentRuleList *rules, NSError *problem) {
            if (!rules) {   /* without the block the pages are not opened */
                [self.web loadHTMLString:[NSString stringWithFormat:@"<p>Garage could not block network loads: %@</p>", problem.localizedDescription] baseURL:nil];
                return;
            }
            [content addContentRuleList:rules];
            [self.web loadRequest:[NSURLRequest requestWithURL:[NSURL URLWithString:START]]];
        }];
    return self;
}

- (void)dealloc {
    sqlite3_close(db);
}

/* ---- the app's own pages, and no other file */
- (void)webView:(WKWebView *)view startURLSchemeTask:(id<WKURLSchemeTask>)task {
    (void)view;
    NSString *name = task.request.URL.path.lastPathComponent;
    NSDictionary *types = @{@"html" : @"text/html", @"js" : @"application/javascript", @"css" : @"text/css"};
    NSString *type = types[name.pathExtension];
    NSData *data = nil;
    if (type && [task.request.URL.host isEqualToString:@"app"] && [task.request.URL.path isEqualToString:[@"/" stringByAppendingString:name]])
        data = [NSData dataWithContentsOfURL:[[NSBundle.mainBundle.resourceURL URLByAppendingPathComponent:@"web"] URLByAppendingPathComponent:name]];
    NSDictionary *head = @{
        @"Content-Type" : [type ?: @"text/plain" stringByAppendingString:@"; charset=utf-8"],
        @"Content-Length" : [NSString stringWithFormat:@"%lu", (unsigned long)data.length],
        @"Content-Security-Policy" : POLICY,
        @"Cache-Control" : @"no-store"
    };
    [task didReceiveResponse:[[NSHTTPURLResponse alloc] initWithURL:task.request.URL statusCode:data ? 200 : 404 HTTPVersion:@"HTTP/1.1" headerFields:head]];
    [task didReceiveData:data ?: NSData.data];
    [task didFinish];
}
- (void)webView:(WKWebView *)view stopURLSchemeTask:(id<WKURLSchemeTask>)task {
    (void)view, (void)task;   /* every task is finished inside the call that starts it */
}
- (void)webView:(WKWebView *)view decidePolicyForNavigationAction:(WKNavigationAction *)action decisionHandler:(void (^)(WKNavigationActionPolicy))decide {
    (void)view;
    NSString *scheme = action.request.URL.scheme;
    decide([scheme isEqualToString:@"garage"] || [scheme isEqualToString:@"about"] ? WKNavigationActionPolicyAllow : WKNavigationActionPolicyCancel);
}
- (void)webViewWebContentProcessDidTerminate:(WKWebView *)view {
    [view loadRequest:[NSURLRequest requestWithURL:[NSURL URLWithString:START]]];   /* ended by the system for its memory: the garage is in the file */
}

/* ---- what the page asks for */
- (void)userContentController:(WKUserContentController *)content didReceiveScriptMessage:(WKScriptMessage *)message
                 replyHandler:(void (^)(id, NSString *))reply {
    (void)content;
    NSDictionary *m = [message.body isKindOfClass:NSDictionary.class] ? message.body : @{};
    for (NSString *key in m)
        if (![m[key] isKindOfClass:NSString.class]) return reply(nil, @"Invalid request");
    if (!message.frameInfo.isMainFrame || ![message.frameInfo.securityOrigin.protocol isEqualToString:@"garage"]) return reply(nil, @"Not from this app");
    if ([message.name isEqualToString:@"garageStore"]) {
        if (wrong) return reply([[NSString alloc] initWithData:[NSJSONSerialization dataWithJSONObject:@{@"error" : wrong} options:0 error:nil] encoding:NSUTF8StringEncoding], nil);
        NSString *method = m[@"method"] ?: @"", *path = m[@"path"] ?: @"", *body = m[@"body"] ?: @"";
        dispatch_async(disk, ^{
            char *out = NULL;
            garage_call(self->db, method.UTF8String, path.UTF8String, body.UTF8String, &out);
            NSString *text = out ? @(out) : @"{\"error\":\"Out of memory\"}";
            sqlite3_free(out);
            dispatch_async(dispatch_get_main_queue(), ^{ reply(text, nil); });
        });
    } else if ([message.name isEqualToString:@"garageSave"]) {
        NSString *name = [m[@"name"] lastPathComponent];
        NSData *data = [m[@"text"] dataUsingEncoding:NSUTF8StringEncoding];
        if (!name.length || [name hasPrefix:@"."] || !data) return reply(nil, @"Invalid file");
        self.save(name, data, ^(NSString *problem) { reply(problem ?: @"", nil); });
    } else {
#ifdef GARAGE_TEST
        NSURL *documents = [NSFileManager.defaultManager URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject;
        [m[@"report"] writeToURL:[documents URLByAppendingPathComponent:@"garage-test.json"] atomically:YES encoding:NSUTF8StringEncoding error:nil];
#endif
        reply(@"", nil);
    }
}
#ifdef GARAGE_TEST
- (void)webView:(WKWebView *)view didFinishNavigation:(WKNavigation *)navigation {
    (void)navigation;
    NSString *flow = [NSString stringWithContentsOfURL:[NSBundle.mainBundle URLForResource:@"testflow" withExtension:@"js"] encoding:NSUTF8StringEncoding error:nil];
    [view evaluateJavaScript:flow completionHandler:nil];
}
#endif
@end

#if TARGET_OS_OSX

@interface App : NSObject <NSApplicationDelegate>
@property(strong) NSWindow *window;
@property(strong) Garage *garage;
@end
@implementation App
- (void)applicationDidFinishLaunching:(NSNotification *)n {
    (void)n;
    self.garage = [Garage new];
    NSWindowStyleMask style = NSWindowStyleMaskTitled | NSWindowStyleMaskClosable | NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable;
    self.window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 1024, 720) styleMask:style backing:NSBackingStoreBuffered defer:NO];
    self.window.releasedWhenClosed = NO;
    self.window.title = @"Garage";
    self.window.contentView = self.garage.web;
    [self.window center];
    [self.window makeKeyAndOrderFront:nil];
    NSWindow *window = self.window;
    self.garage.save = ^(NSString *name, NSData *data, void (^done)(NSString *)) {
        NSSavePanel *panel = [NSSavePanel savePanel];
        panel.nameFieldStringValue = name;
        [panel beginSheetModalForWindow:window completionHandler:^(NSModalResponse r) {
            NSError *error = nil;
            BOOL saved = r != NSModalResponseOK || [data writeToURL:panel.URL options:NSDataWritingAtomic error:&error];
            done(saved ? nil : error.localizedDescription);
        }];
    };
    [NSApp activateIgnoringOtherApps:YES];
}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication *)app {
    (void)app;
    return YES;
}
@end

@interface Garage (Mac)
@end
@implementation Garage (Mac)
- (void)webView:(WKWebView *)view runOpenPanelWithParameters:(WKOpenPanelParameters *)parameters initiatedByFrame:(WKFrameInfo *)frame
    completionHandler:(void (^)(NSArray<NSURL *> *))done {
    (void)frame;
    NSOpenPanel *panel = [NSOpenPanel openPanel];
    panel.allowsMultipleSelection = parameters.allowsMultipleSelection;
    [panel beginSheetModalForWindow:view.window completionHandler:^(NSModalResponse r) { done(r == NSModalResponseOK ? panel.URLs : nil); }];
}
@end

static void menus(void) {   /* Quit, and the usual keys in a text field */
    NSMenu *bar = [NSMenu new], *app = [NSMenu new], *edit = [[NSMenu alloc] initWithTitle:@"Edit"];
    [bar addItemWithTitle:@"Garage" action:nil keyEquivalent:@""].submenu = app;
    [bar addItemWithTitle:@"Edit" action:nil keyEquivalent:@""].submenu = edit;
    [app addItemWithTitle:@"Quit Garage" action:@selector(terminate:) keyEquivalent:@"q"];
    [edit addItemWithTitle:@"Undo" action:@selector(undo:) keyEquivalent:@"z"];
    [edit addItemWithTitle:@"Cut" action:@selector(cut:) keyEquivalent:@"x"];
    [edit addItemWithTitle:@"Copy" action:@selector(copy:) keyEquivalent:@"c"];
    [edit addItemWithTitle:@"Paste" action:@selector(paste:) keyEquivalent:@"v"];
    [edit addItemWithTitle:@"Select All" action:@selector(selectAll:) keyEquivalent:@"a"];
    NSApp.mainMenu = bar;
}

int main(void) {
    @autoreleasepool {
        NSApplication *app = NSApplication.sharedApplication;
        __attribute__((objc_precise_lifetime)) App *delegate = [App new];
        app.delegate = delegate;
        [app setActivationPolicy:NSApplicationActivationPolicyRegular];
        menus();
        [app run];
    }
    return 0;
}

#else

/* Info.plist names this class: one window, the garage's */
@interface SceneDelegate : UIResponder <UIWindowSceneDelegate, UIDocumentPickerDelegate>
@property(nonatomic, strong) UIWindow *window;
@property(strong) Garage *garage;
@property(copy) void (^saved)(void);
@end
@implementation SceneDelegate
- (void)scene:(UIScene *)scene willConnectToSession:(UISceneSession *)session options:(UISceneConnectionOptions *)options {
    (void)session, (void)options;
    self.garage = [Garage new];
    UIViewController *screen = [UIViewController new];
    screen.view.backgroundColor = [UIColor colorWithRed:0x18 / 255.0 green:0x18 / 255.0 blue:0x18 / 255.0 alpha:1];
    screen.overrideUserInterfaceStyle = UIUserInterfaceStyleDark;   /* the pages are dark: white clock and battery */
    WKWebView *web = self.garage.web;
    web.translatesAutoresizingMaskIntoConstraints = NO;
    web.opaque = NO;
    web.backgroundColor = screen.view.backgroundColor;
    [screen.view addSubview:web];
    UILayoutGuide *area = screen.view.safeAreaLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[
        [web.topAnchor constraintEqualToAnchor:area.topAnchor], [web.bottomAnchor constraintEqualToAnchor:area.bottomAnchor],
        [web.leadingAnchor constraintEqualToAnchor:area.leadingAnchor], [web.trailingAnchor constraintEqualToAnchor:area.trailingAnchor]
    ]];
    self.window = [[UIWindow alloc] initWithWindowScene:(UIWindowScene *)scene];
    self.window.rootViewController = screen;
    [self.window makeKeyAndVisible];
    __weak SceneDelegate *me = self;
    self.garage.save = ^(NSString *name, NSData *data, void (^done)(NSString *)) {
        SceneDelegate *own = me;
        NSURL *copy = [NSURL fileURLWithPath:[NSTemporaryDirectory() stringByAppendingPathComponent:name]];
        NSError *error = nil;
        if (!own || own.saved) return done(@"Finish the open export first.");
        if (![data writeToURL:copy options:NSDataWritingAtomic error:&error]) return done(error.localizedDescription);
        own.saved = ^{
            [NSFileManager.defaultManager removeItemAtURL:copy error:nil];
            done(nil);
        };
        UIDocumentPickerViewController *picker = [[UIDocumentPickerViewController alloc] initForExportingURLs:@[ copy ] asCopy:YES];
        picker.delegate = own;
        [own.window.rootViewController presentViewController:picker animated:YES completion:nil];
    };
}
- (void)finish {
    void (^end)(void) = self.saved;
    self.saved = nil;
    if (end) end();
}
- (void)documentPicker:(UIDocumentPickerViewController *)picker didPickDocumentsAtURLs:(NSArray<NSURL *> *)urls {
    (void)picker, (void)urls;
    [self finish];
}
- (void)documentPickerWasCancelled:(UIDocumentPickerViewController *)picker {
    (void)picker;
    [self finish];
}
@end

@interface AppDelegate : UIResponder <UIApplicationDelegate>
@end
@implementation AppDelegate
@end

int main(int argc, char **argv) {
    @autoreleasepool {
        /* the class is named: with nil UIKit takes Info.plist's NSPrincipalClass, which is the Mac's NSApplication, and stops at launch */
        return UIApplicationMain(argc, argv, NSStringFromClass(UIApplication.class), NSStringFromClass(AppDelegate.class));
    }
}
#endif
