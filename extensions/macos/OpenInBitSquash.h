#pragma once

#import <AppKit/AppKit.h>
#import "../../src/platform/SharedSettings.h"

static inline NSURL* BSContainingApp(void) {
    NSURL* url = NSBundle.mainBundle.bundleURL;
    for (int depth = 0; depth < 5 && url; ++depth) {
        if ([url.pathExtension isEqualToString:@"app"]) return url;
        url = url.URLByDeletingLastPathComponent;
    }
    return nil;
}

// One preset that the app published for the extensions.
@interface BSPreset : NSObject
@property(nonatomic, copy) NSString* identifier;
@property(nonatomic, copy) NSString* name;
@end

// Presets of one kind, "save" or "extract". Empty until the app has run once.
static inline NSArray<BSPreset*>* BSPresets(NSString* kind) {
    id stored = CFBridgingRelease(bs::copySharedSetting(
        (__bridge CFStringRef)[NSString stringWithFormat:@"extensions/%@-presets", kind]));
    // QSettings stores a list with one item as a plain string.
    if ([stored isKindOfClass:NSString.class]) stored = @[stored];
    auto* presets = [NSMutableArray<BSPreset*> array];
    for (id line in [stored isKindOfClass:NSArray.class] ? stored : @[]) {
        if (![line isKindOfClass:NSString.class]) continue;
        const auto split = [line rangeOfString:@"|"];
        if (split.location == NSNotFound || split.location == 0) continue;
        auto* preset = [[BSPreset alloc] init];
        preset.identifier = [line substringToIndex:split.location];
        preset.name = [line substringFromIndex:split.location + 1];
        [presets addObject:preset];
    }
    return presets;
}

// Builds the link that asks the app to work on files. Options are values such as preset and to.
static inline NSURL* BSAppLink(NSString* action, NSArray<NSURL*>* files, NSDictionary<NSString*, NSString*>* options,
                               NSArray<NSString*>* items) {
    auto* components = [[NSURLComponents alloc] init];
    components.scheme = @"bitsquash";
    components.host = action;
    auto* parameters = [NSMutableArray<NSURLQueryItem*> array];
    for (NSURL* file in files) {
        if (!file.isFileURL) continue;
        // Finder can supply file reference URLs. Send the path URL resolved on this Mac.
        NSURL* pathURL = file.filePathURL;
        if (!pathURL) pathURL = file;
        [parameters addObject:[NSURLQueryItem queryItemWithName:@"file" value:pathURL.absoluteString]];
    }
    if (parameters.count == 0) return nil;
    for (NSString* name in options) [parameters addObject:[NSURLQueryItem queryItemWithName:name value:options[name]]];
    for (NSString* item in items) [parameters addObject:[NSURLQueryItem queryItemWithName:@"item" value:item]];
    // The key shows the app that this link does not come from a web page.
    id key = CFBridgingRelease(bs::copySharedSetting(CFSTR("links/key")));
    if ([key isKindOfClass:NSString.class]) [parameters addObject:[NSURLQueryItem queryItemWithName:@"key" value:key]];
    components.queryItems = parameters;
    return components.URL;
}

static inline void BSOpenLink(NSURL* link) {
    NSURL* app = BSContainingApp();
    if (!app || !link) return;
    [NSWorkspace.sharedWorkspace openURLs:@[link] withApplicationAtURL:app
        configuration:[NSWorkspaceOpenConfiguration configuration] completionHandler:nil];
}

static inline void BSOpenInApp(NSString* action, NSArray<NSURL*>* files) {
    BSOpenLink(BSAppLink(action, files, nil, nil));
}
