// SPDX-License-Identifier: BSD-2-Clause
// Load only the bundled local scene in an offscreen, nonpersistent web view.
#import <Cocoa/Cocoa.h>
#import <WebKit/WebKit.h>
#include <unistd.h>

@interface Probe : NSObject <WKNavigationDelegate>
@property(nonatomic, strong) WKWebView *view;
@end

@implementation Probe
- (void)webView:(WKWebView *)web didFinishNavigation:(WKNavigation *)nav {
    (void)nav;
    [web evaluateJavaScript:@"document.getElementById('result').textContent"
         completionHandler:^(id value,NSError *error){
             if (error || ![value isKindOfClass:NSString.class]) exit(2);
             printf("%s\n",[(NSString *)value UTF8String]);
             exit(0);
         }];
}
- (void)webViewWebContentProcessDidTerminate:(WKWebView *)web { (void)web; exit(3); }
- (void)webView:(WKWebView *)web didFailNavigation:(WKNavigation *)nav withError:(NSError *)err {
    (void)web; (void)nav; (void)err; exit(4);
}
@end

int main(int argc,char **argv) { @autoreleasepool {
    if (argc!=2 || geteuid()==0) return 64;
    if (NSProcessInfo.processInfo.thermalState>=NSProcessInfoThermalStateSerious) return 75;
    [NSApplication sharedApplication];
    [NSApp setActivationPolicy:NSApplicationActivationPolicyProhibited];
    NSString *html=[NSString stringWithContentsOfFile:@(argv[1]) encoding:NSUTF8StringEncoding error:nil];
    if (!html) return 5;
    WKWebViewConfiguration *config=[WKWebViewConfiguration new];
    config.websiteDataStore=WKWebsiteDataStore.nonPersistentDataStore;
    Probe *probe=[Probe new];
    probe.view=[[WKWebView alloc] initWithFrame:NSMakeRect(0,0,128,72) configuration:config];
    probe.view.navigationDelegate=probe;
    [probe.view loadHTMLString:html baseURL:nil];
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW,40*NSEC_PER_SEC),dispatch_get_main_queue(),^{ exit(75); });
    [NSApp run];
    [probe.view stopLoading];
    return 6;
}}
