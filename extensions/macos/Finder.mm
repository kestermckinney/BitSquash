#import "OpenInBitSquash.h"
#import "../../src/platform/FinderProgressProtocol.h"

#import <FinderSync/FinderSync.h>
#import <CoreFoundation/CoreFoundation.h>

#include <pwd.h>
#include <unistd.h>

@interface BSFinder : FIFinderSync
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSURL*>* visibleFiles;
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSNumber*>* activeJobs;
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSDate*>* updates;
@end

@implementation BSFinder

- (instancetype)init {
    self = [super init];
    if (!self) return nil;
    auto* directories = [NSMutableSet<NSURL*> set];
    const auto* user = getpwuid(getuid());
    if (user && user->pw_dir) {
        NSURL* home = [NSURL fileURLWithFileSystemRepresentation:user->pw_dir isDirectory:YES relativeToURL:nil];
        for (NSString* folder in @[@"Desktop", @"Documents", @"Downloads"]) {
            [directories addObject:[home URLByAppendingPathComponent:folder isDirectory:YES]];
        }
    }
    auto* defaults = CFPreferencesCopyAppValue(CFSTR("favoriteFolderVisibility"), CFSTR("org.bitsquash.BitSquash"));
    if (defaults && CFGetTypeID(defaults) == CFDictionaryGetTypeID()) {
        auto* folders = (__bridge NSDictionary*)defaults;
        for (NSString* path in folders) {
            if ([folders[path] respondsToSelector:@selector(intValue)] && ([folders[path] intValue] & 4)) {
                auto* url = [NSURL fileURLWithPath:path isDirectory:YES];
                if (url.isFileURL) [directories addObject:url];
            }
        }
    }
    if (defaults) CFRelease(defaults);
    auto* controller = FIFinderSyncController.defaultController;
    controller.directoryURLs = directories;
    self.visibleFiles = [NSMutableDictionary dictionary];
    self.activeJobs = [NSMutableDictionary dictionary];
    self.updates = [NSMutableDictionary dictionary];
    [controller setBadgeImage:[NSImage imageWithSystemSymbolName:@"clock" accessibilityDescription:@"Working"]
                    label:@"BitSquash is working" forBadgeIdentifier:@"pending"];
    for (int step = 0; step <= 10; ++step) {
        NSString* identifier = [NSString stringWithFormat:@"progress-%d", step];
        NSString* label = [NSString stringWithFormat:@"BitSquash progress: %d%%", step * 10];
        auto* image = [NSImage imageWithSize:NSMakeSize(20, 20) flipped:NO drawingHandler:^BOOL(NSRect bounds) {
            [[NSColor controlAccentColor] setStroke];
            auto* ring = [NSBezierPath bezierPathWithOvalInRect:NSInsetRect(bounds, 3, 3)];
            ring.lineWidth = 2;
            [ring stroke];
            if (step > 0) {
                [[NSColor controlAccentColor] setFill];
                const auto center = NSMakePoint(NSMidX(bounds), NSMidY(bounds));
                auto* sector = [NSBezierPath bezierPath];
                [sector moveToPoint:center];
                [sector appendBezierPathWithArcWithCenter:center radius:5 startAngle:90 endAngle:90 - step * 36 clockwise:YES];
                [sector closePath];
                [sector fill];
            }
            return YES;
        }];
        [controller setBadgeImage:image label:label forBadgeIdentifier:identifier];
    }
    [NSDistributedNotificationCenter.defaultCenter addObserver:self selector:@selector(receiveProgress:)
        name:bs::finderProgressNotification object:nil suspensionBehavior:NSNotificationSuspensionBehaviorDeliverImmediately];
    return self;
}

- (void)dealloc {
    [NSDistributedNotificationCenter.defaultCenter removeObserver:self];
}

- (void)applyProgress:(NSNumber*)progress toURL:(NSURL*)url {
    NSString* badge = @"";
    if (progress && progress.intValue >= 0) badge = [NSString stringWithFormat:@"progress-%d", progress.intValue];
    else if (progress) badge = @"pending";
    [FIFinderSyncController.defaultController setBadgeIdentifier:badge forURL:url];
}

- (void)requestBadgeIdentifierForURL:(NSURL*)url {
    const auto identifier = bs::finderFileIdentifier(url.path);
    if (self.visibleFiles.count > 2500) [self.visibleFiles removeAllObjects];
    self.visibleFiles[identifier] = url;
    [self applyProgress:self.activeJobs[identifier] toURL:url];
}

- (void)receiveProgress:(NSNotification*)notice {
    if (![notice.object isKindOfClass:NSString.class] || ![notice.userInfo[@"progress"] isKindOfClass:NSNumber.class]) return;
    NSString* identifier = notice.object;
    if (identifier.length != CC_SHA256_DIGEST_LENGTH * 2) return;
    NSNumber* value = notice.userInfo[@"progress"];
    if (value.intValue < -2 || value.intValue > 10) return;
    dispatch_async(dispatch_get_main_queue(), ^{
        if (value.intValue == -2) {
            [self.activeJobs removeObjectForKey:identifier];
            [self.updates removeObjectForKey:identifier];
        }
        else self.activeJobs[identifier] = value;
        NSURL* url = self.visibleFiles[identifier];
        if (url) [self applyProgress:self.activeJobs[identifier] toURL:url];
        if (value.intValue == -2) return;
        // The queue refreshes active badges, so stale notifications expire when the app quits.
        [self scheduleExpiryFor:identifier timestamp:[NSDate date]];
    });
}

- (void)scheduleExpiryFor:(NSString*)identifier timestamp:(NSDate*)timestamp {
    // Store a unique timestamp alongside each value so identical progress updates extend its life.
    self.updates[identifier] = timestamp;
    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 8 * NSEC_PER_SEC), dispatch_get_main_queue(), ^{
        if (self.updates[identifier] != timestamp) return;
        [self.updates removeObjectForKey:identifier];
        [self.activeJobs removeObjectForKey:identifier];
        NSURL* file = self.visibleFiles[identifier];
        if (file) [self applyProgress:nil toURL:file];
    });
}

- (NSString*)toolbarItemName { return @"BitSquash"; }
- (NSString*)toolbarItemToolTip { return @"Archive actions"; }
- (NSImage*)toolbarItemImage {
    return [NSImage imageWithSystemSymbolName:@"archivebox" accessibilityDescription:@"BitSquash"];
}

- (NSMenu*)menuForMenuKind:(FIMenuKind)kind {
    auto* selected = FIFinderSyncController.defaultController.selectedItemURLs;
    auto* menu = [[NSMenu alloc] initWithTitle:@"BitSquash"];
    if (selected.count == 0) return menu;
    auto* archives = [NSSet setWithArray:@[@"zip", @"7z", @"rar", @"tar", @"gz", @"tgz", @"bz2", @"xz",
        @"tbz", @"txz", @"zst", @"xar", @"iso", @"cbz", @"cbr", @"001"]];
    BOOL isArchive = YES;
    for (NSURL* url in selected) isArchive &= [archives containsObject:url.pathExtension.lowercaseString];
    NSArray<NSArray<NSString*>*>* actions = isArchive
        ? @[@[@"Open in BitSquash", @"open"], @[@"Extract…", @"extract"], @[@"Test Archives…", @"test"]]
        : @[@[@"Compress…", @"compress"], @[@"Add to New Archive…", @"compress"]];
    for (NSArray<NSString*>* action in [actions arrayByAddingObject:@[@"Checksums…", @"checksums"]]) {
        auto* item = [menu addItemWithTitle:action.firstObject action:@selector(runAction:) keyEquivalent:@""];
        item.target = self;
        item.representedObject = action.lastObject;
    }
    return menu;
}

- (void)runAction:(NSMenuItem*)sender {
    auto* files = FIFinderSyncController.defaultController.selectedItemURLs;
    if (files) BSOpenInApp(sender.representedObject, files);
}
@end

