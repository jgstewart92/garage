#import <Foundation/Foundation.h>
#import <WebKit/WebKit.h>
#import <TargetConditionals.h>
#import <stdbool.h>
#if TARGET_OS_OSX
#import <AppKit/AppKit.h>
#define APPKIT 1
#else
#import <UIKit/UIKit.h>
#define APPKIT 0
#endif
extern int schedule_serve(const char *,const char *,int,bool,bool);
extern void schedule_request_stop(void);
extern void schedule_set_ready(void (*)(int));
static WKWebView *web;
static int localPort;
static NSURL *reportDirectory(void){
    NSURL *d=[[NSFileManager defaultManager] URLsForDirectory:NSDocumentDirectory inDomains:NSUserDomainMask].firstObject;
#if APPKIT
    d=[d URLByAppendingPathComponent:@"Schedule Acceptance" isDirectory:YES];
#endif
    [[NSFileManager defaultManager] createDirectoryAtURL:d withIntermediateDirectories:YES attributes:nil error:nil];
    return d;
}
static void ready(int port){
    dispatch_async(dispatch_get_main_queue(),^{
        localPort=port;
        NSURL *u=[NSURL URLWithString:[NSString stringWithFormat:@"http://127.0.0.1:%d/",port]];
        [web loadRequest:[NSURLRequest requestWithURL:u]];
    });
}
#if APPKIT
@interface ScheduleApp : NSObject<NSApplicationDelegate,WKScriptMessageHandler,WKNavigationDelegate,WKUIDelegate>
@property(strong) NSWindow *window;
#else
@interface ScheduleApp : UIResponder<UIApplicationDelegate,WKScriptMessageHandler,WKNavigationDelegate,WKUIDelegate,UIDocumentPickerDelegate>
@property(strong) UIWindow *window;
@property(strong) UIViewController *screen;
@property(strong) NSURL *exported;
#endif
@end
@implementation ScheduleApp
- (void)makeGarage {
    WKWebViewConfiguration *config=[WKWebViewConfiguration new];
    [config.userContentController addScriptMessageHandler:self name:@"scheduleFile"];
#ifdef SCHEDULE_ACCEPTANCE
    [config.userContentController addScriptMessageHandler:self name:@"scheduleTest"];
#endif
    web=[[WKWebView alloc] initWithFrame:CGRectZero configuration:config];web.navigationDelegate=self;web.UIDelegate=self;
#if APPKIT
    self.window=[[NSWindow alloc] initWithContentRect:NSMakeRect(0,0,1024,720) styleMask:NSWindowStyleMaskTitled|NSWindowStyleMaskClosable|NSWindowStyleMaskMiniaturizable|NSWindowStyleMaskResizable backing:NSBackingStoreBuffered defer:NO];
    self.window.title=@"Schedule";self.window.contentView=web;[self.window center];[self.window makeKeyAndOrderFront:nil];[NSApp activateIgnoringOtherApps:YES];
#else
    self.window=[[UIWindow alloc] initWithFrame:UIScreen.mainScreen.bounds];self.screen=[UIViewController new];self.screen.view.backgroundColor=UIColor.blackColor;
    self.window.rootViewController=self.screen;[self.window makeKeyAndVisible];[self.screen.view addSubview:web];web.translatesAutoresizingMaskIntoConstraints=NO;
    UILayoutGuide *area=self.screen.view.safeAreaLayoutGuide;
    [NSLayoutConstraint activateConstraints:@[[web.topAnchor constraintEqualToAnchor:area.topAnchor],[web.bottomAnchor constraintEqualToAnchor:area.bottomAnchor],[web.leadingAnchor constraintEqualToAnchor:area.leadingAnchor],[web.trailingAnchor constraintEqualToAnchor:area.trailingAnchor]]];
#endif
    NSURL *base=[[NSFileManager defaultManager] URLsForDirectory:NSApplicationSupportDirectory inDomains:NSUserDomainMask].firstObject;
#ifdef SCHEDULE_ACCEPTANCE
    base=[base URLByAppendingPathComponent:@"ScheduleAcceptance" isDirectory:YES];
#else
    base=[base URLByAppendingPathComponent:@"Schedule" isDirectory:YES];
#endif
    NSError *err=nil;
    if(![[NSFileManager defaultManager] createDirectoryAtURL:base withIntermediateDirectories:YES attributes:@{NSFilePosixPermissions:@0700} error:&err]){
        [web loadHTMLString:@"<p>Could not open the local garage folder.</p>" baseURL:nil];return;}
    NSString *db=[[base URLByAppendingPathComponent:@"garage.sqlite3"] path];
    NSString *assets=[NSBundle.mainBundle.resourcePath stringByAppendingPathComponent:@"web"];
    schedule_set_ready(ready);
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED,0),^{
        int result=schedule_serve(db.fileSystemRepresentation,assets.fileSystemRepresentation,
#ifdef SCHEDULE_ACCEPTANCE
        48745,
#else
        48743,
#endif
        false,false);
        if(result)dispatch_async(dispatch_get_main_queue(),^{[web loadHTMLString:@"<p>Schedule could not open its database or its local port.</p>" baseURL:nil];});
    });
}
#if APPKIT
- (void)applicationDidFinishLaunching:(NSNotification*)n{(void)n;[self makeGarage];}
- (BOOL)applicationShouldTerminateAfterLastWindowClosed:(NSApplication*)s{(void)s;return YES;}
- (void)applicationWillTerminate:(NSNotification*)n{(void)n;schedule_request_stop();}
- (void)webView:(WKWebView*)w runOpenPanelWithParameters:(WKOpenPanelParameters*)params initiatedByFrame:(WKFrameInfo*)frame completionHandler:(void(^)(NSArray<NSURL*>*))done{
    (void)w;(void)frame;NSOpenPanel *panel=[NSOpenPanel openPanel];panel.allowsMultipleSelection=params.allowsMultipleSelection;
    [panel beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse response){done(response==NSModalResponseOK?panel.URLs:nil);}];
}
#else
- (BOOL)application:(UIApplication*)app didFinishLaunchingWithOptions:(NSDictionary*)opts{(void)app;(void)opts;[self makeGarage];return YES;}
- (void)applicationWillTerminate:(UIApplication*)app{(void)app;schedule_request_stop();}
- (void)documentPickerWasCancelled:(UIDocumentPickerViewController*)p{(void)p;if(self.exported)[[NSFileManager defaultManager]removeItemAtURL:self.exported error:nil];self.exported=nil;}
- (void)documentPicker:(UIDocumentPickerViewController*)p didPickDocumentsAtURLs:(NSArray<NSURL*>*)urls{(void)p;(void)urls;if(self.exported)[[NSFileManager defaultManager]removeItemAtURL:self.exported error:nil];self.exported=nil;}
#endif
- (void)webView:(WKWebView*)w decidePolicyForNavigationAction:(WKNavigationAction*)a decisionHandler:(void(^)(WKNavigationActionPolicy))done{
    (void)w;NSURL *u=a.request.URL;bool allow=[u.host isEqualToString:@"127.0.0.1"] && u.port.intValue==localPort;
    done(allow||[u.scheme isEqualToString:@"about"]?WKNavigationActionPolicyAllow:WKNavigationActionPolicyCancel);
}
- (void)userContentController:(WKUserContentController*)c didReceiveScriptMessage:(WKScriptMessage*)m{
    (void)c;if(!m.frameInfo.isMainFrame || ![m.frameInfo.securityOrigin.host isEqualToString:@"127.0.0.1"] || m.frameInfo.securityOrigin.port!=localPort)return;
#ifdef SCHEDULE_ACCEPTANCE
    if([m.name isEqualToString:@"scheduleTest"] && [m.body isKindOfClass:NSString.class]){
        [(NSString*)m.body writeToURL:[reportDirectory() URLByAppendingPathComponent:@"schedule-test.json"] atomically:YES encoding:NSUTF8StringEncoding error:nil];return;}
#endif
    if(![m.name isEqualToString:@"scheduleFile"] || ![m.body isKindOfClass:NSDictionary.class])return;
    NSString *name=m.body[@"name"],*text=m.body[@"text"];if(![name isKindOfClass:NSString.class]||![text isKindOfClass:NSString.class])return;
    name=name.lastPathComponent;if(!name.length||[name isEqualToString:@"."]||[name isEqualToString:@".."])return;
    NSData *data=[text dataUsingEncoding:NSUTF8StringEncoding];
#if APPKIT
    NSSavePanel *panel=[NSSavePanel savePanel];panel.nameFieldStringValue=name;[panel beginSheetModalForWindow:self.window completionHandler:^(NSModalResponse r){
        if(r==NSModalResponseOK){NSError *error=nil;if(![data writeToURL:panel.URL options:NSDataWritingAtomic error:&error])[NSApp presentError:error];}
    }];
#else
    NSURL *tmp=[NSURL fileURLWithPath:[NSTemporaryDirectory() stringByAppendingPathComponent:name]];NSError *error=nil;
    if(![data writeToURL:tmp options:NSDataWritingAtomic error:&error])return;
    self.exported=tmp;UIDocumentPickerViewController *picker=[[UIDocumentPickerViewController alloc] initForExportingURLs:@[tmp] asCopy:YES];picker.delegate=self;[self.screen presentViewController:picker animated:NO completion:nil];
#endif
}
#ifdef SCHEDULE_ACCEPTANCE
- (void)webView:(WKWebView*)w didFinishNavigation:(WKNavigation*)n{
    (void)n;NSString *script=[NSString stringWithContentsOfFile:[NSBundle.mainBundle pathForResource:@"testflow" ofType:@"js"] encoding:NSUTF8StringEncoding error:nil];
    if(script)[w evaluateJavaScript:script completionHandler:nil];
}
#endif
@end
int main(int argc,char **argv){
    @autoreleasepool{
#if APPKIT
        (void)argc;(void)argv;NSApplication *app=[NSApplication sharedApplication];__attribute__((objc_precise_lifetime)) ScheduleApp *delegate=[ScheduleApp new];app.delegate=delegate;[app setActivationPolicy:NSApplicationActivationPolicyRegular];[app run];return 0;
#else
        return UIApplicationMain(argc,argv,nil,NSStringFromClass(ScheduleApp.class));
#endif
    }
}
