#pragma once

#import <AppKit/AppKit.h>

static inline NSURL* BSContainingApp(void) {
    NSURL* url = NSBundle.mainBundle.bundleURL;
    for (int depth = 0; depth < 5 && url; ++depth) {
        if ([url.pathExtension isEqualToString:@"app"]) return url;
        url = url.URLByDeletingLastPathComponent;
    }
    return nil;
}

static inline void BSOpenInApp(NSString* action, NSArray<NSURL*>* files) {
    NSURL* app = BSContainingApp();
    if (!app || files.count == 0) return;
    auto* components = [[NSURLComponents alloc] init];
    components.scheme = @"bitsquash";
    components.host = action;
    auto* parameters = [NSMutableArray<NSURLQueryItem*> array];
    for (NSURL* file in files) {
        if (file.isFileURL) [parameters addObject:[NSURLQueryItem queryItemWithName:@"file" value:file.absoluteString]];
    }
    if (parameters.count == 0) return;
    components.queryItems = parameters;
    [NSWorkspace.sharedWorkspace openURLs:@[components.URL] withApplicationAtURL:app
        configuration:[NSWorkspaceOpenConfiguration configuration] completionHandler:nil];
}
