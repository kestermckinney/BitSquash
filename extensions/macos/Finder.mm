#import "OpenInBitSquash.h"
#import "../../src/platform/FinderProgressProtocol.h"
#import "../../src/platform/SharedSettings.h"

#import <FinderSync/FinderSync.h>
#import <CoreFoundation/CoreFoundation.h>

#include <pwd.h>
#include <unistd.h>

static BOOL finderSetting(NSString* key, BOOL fallback) {
    id value = CFBridgingRelease(bs::copySharedSetting(
        (__bridge CFStringRef)[@"preferences/prefs-finder/" stringByAppendingString:key]));
    return [value respondsToSelector:@selector(boolValue)] ? [value boolValue] : fallback;
}

@interface BSFinder : FIFinderSync
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSURL*>* visibleFiles;
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSNumber*>* activeJobs;
@property(nonatomic, strong) NSMutableDictionary<NSString*, NSDate*>* updates;
@end

@implementation BSFinder

- (void)loadFolders {
    auto* directories = [NSMutableSet<NSURL*> set];
    if (finderSetting(@"only-work-in-these-folders", NO)) {
        id chosen = CFBridgingRelease(bs::copySharedSetting(CFSTR("preferences/prefs-finder/folders")));
        // QSettings stores a list with one item as a plain string.
        if ([chosen isKindOfClass:NSString.class]) chosen = @[chosen];
        for (id path in [chosen isKindOfClass:NSArray.class] ? chosen : @[]) {
            if ([path isKindOfClass:NSString.class]) [directories addObject:[NSURL fileURLWithPath:path isDirectory:YES]];
        }
        FIFinderSyncController.defaultController.directoryURLs = directories;
        return;
    }
    const auto* user = getpwuid(getuid());
    if (user && user->pw_dir) {
        NSURL* home = [NSURL fileURLWithFileSystemRepresentation:user->pw_dir isDirectory:YES relativeToURL:nil];
        for (NSString* folder in @[@"Desktop", @"Documents", @"Downloads"]) {
            [directories addObject:[home URLByAppendingPathComponent:folder isDirectory:YES]];
        }
    }
    auto* defaults = bs::copySharedSetting(CFSTR("favoriteFolderVisibility"));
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
    FIFinderSyncController.defaultController.directoryURLs = directories;
}

- (void)settingsChanged:(NSNotification*)notice {
    dispatch_async(dispatch_get_main_queue(), ^{ [self loadFolders]; });
}

- (instancetype)init {
    self = [super init];
    if (!self) return nil;
    [self loadFolders];
    auto* controller = FIFinderSyncController.defaultController;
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
    [NSDistributedNotificationCenter.defaultCenter addObserver:self selector:@selector(settingsChanged:)
        name:bs::finderSettingsNotification object:nil suspensionBehavior:NSNotificationSuspensionBehaviorDeliverImmediately];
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
    auto* artwork = [NSImage imageWithSize:NSMakeSize(20, 20) flipped:NO drawingHandler:^BOOL(NSRect) {
        [NSColor.blackColor setFill];

        auto* squash = [NSBezierPath bezierPath];
        [squash moveToPoint:NSMakePoint(9, 15.5)];
        [squash curveToPoint:NSMakePoint(7.2, 10.2) controlPoint1:NSMakePoint(7.2, 14.7)
                      controlPoint2:NSMakePoint(8, 12)];
        [squash curveToPoint:NSMakePoint(3.5, 5.4) controlPoint1:NSMakePoint(6.3, 8.5)
                      controlPoint2:NSMakePoint(3.5, 8.2)];
        [squash curveToPoint:NSMakePoint(10, 1.7) controlPoint1:NSMakePoint(3.5, 2.7)
                      controlPoint2:NSMakePoint(6.3, 1.7)];
        [squash curveToPoint:NSMakePoint(16.5, 5.4) controlPoint1:NSMakePoint(13.7, 1.7)
                      controlPoint2:NSMakePoint(16.5, 2.7)];
        [squash curveToPoint:NSMakePoint(12.7, 10.2) controlPoint1:NSMakePoint(16.5, 8.2)
                      controlPoint2:NSMakePoint(13.6, 8.5)];
        [squash curveToPoint:NSMakePoint(11, 15.5) controlPoint1:NSMakePoint(11.9, 12)
                      controlPoint2:NSMakePoint(12.8, 14.7)];
        [squash closePath];
        [squash fill];

        auto* stem = [NSBezierPath bezierPath];
        [stem moveToPoint:NSMakePoint(9.4, 15.1)];
        [stem curveToPoint:NSMakePoint(11.4, 18.8) controlPoint1:NSMakePoint(9.1, 16.7)
                    controlPoint2:NSMakePoint(10.2, 18.5)];
        [stem lineToPoint:NSMakePoint(12.2, 17.7)];
        [stem curveToPoint:NSMakePoint(10.9, 15.1) controlPoint1:NSMakePoint(11.3, 17.2)
                    controlPoint2:NSMakePoint(10.9, 16.3)];
        [stem closePath];
        [stem fill];
        return YES;
    }];
    // Finder receives a concrete image representation across the extension boundary.
    auto* icon = [[NSImage alloc] initWithData:artwork.TIFFRepresentation];
    icon.size = artwork.size;
    [icon setTemplate:YES];
    icon.accessibilityDescription = @"BitSquash";
    return icon;
}

- (NSMenu*)menuForMenuKind:(FIMenuKind)kind {
    return [self menuForFiles:FIFinderSyncController.defaultController.selectedItemURLs kind:kind];
}

- (NSMenu*)menuForFiles:(NSArray<NSURL*>*)selected kind:(FIMenuKind)kind {
    auto* menu = [[NSMenu alloc] initWithTitle:@"BitSquash"];
    if (selected.count == 0) return menu;
    if (kind != FIMenuKindToolbarItemMenu && !finderSetting(@"menu-when-i-right-click", YES)) return menu;
    const BOOL onlyDefault = finderSetting(@"only-the-default-action", NO);
    const BOOL bothKinds = finderSetting(@"always-list-both-kinds-of-preset", NO);
    const BOOL extras = !onlyDefault && finderSetting(@"extra-actions-open-test-collect-checksums", YES);
    auto* archives = [NSSet setWithArray:@[@"zip", @"7z", @"rar", @"tar", @"gz", @"tgz", @"bz2", @"xz",
        @"tbz", @"txz", @"zst", @"xar", @"iso", @"cbz", @"cbr", @"001"]];
    id excluded = CFBridgingRelease(bs::copySharedSetting(CFSTR("preferences/prefs-archive-types/never-treat-these-as-archives")));
    auto* never = [NSMutableSet<NSString*> set];
    if ([excluded isKindOfClass:NSString.class]) {
        for (NSString* part in [[excluded lowercaseString] componentsSeparatedByCharactersInSet:
                [NSCharacterSet characterSetWithCharactersInString:@",; "]]) {
            [never addObject:[part stringByTrimmingCharactersInSet:[NSCharacterSet characterSetWithCharactersInString:@"."]]];
        }
    }
    BOOL isArchive = YES;
    for (NSURL* url in selected) {
        NSString* extension = url.pathExtension.lowercaseString;
        isArchive &= [archives containsObject:extension] && ![never containsObject:extension];
    }
    if (isArchive) {
        if (extras) [self addAction:@"Open in BitSquash" selector:@selector(openArchives:) toMenu:menu];
        [self addAction:@"Extract…" selector:@selector(extractArchives:) toMenu:menu];
        if (!onlyDefault) {
            auto* places = [self addSubmenu:@"Extract To" toMenu:menu];
            [self addAction:@"This Folder" selector:@selector(extractHere:) toMenu:places];
            [self addAction:@"Desktop" selector:@selector(extractToDesktop:) toMenu:places];
            [self addPresets:@"extract" title:@"Extract With" selector:@selector(extractWithPreset:) toMenu:menu];
            if (bothKinds) [self addPresets:@"save" title:@"Compress With" selector:@selector(compressWithPreset:) toMenu:menu];
        }
        if (extras) [self addAction:@"Test Archives…" selector:@selector(testArchives:) toMenu:menu];
    } else {
        [self addAction:@"Compress…" selector:@selector(compressFiles:) toMenu:menu];
        if (!onlyDefault) {
            [self addPresets:@"save" title:@"Compress With" selector:@selector(compressWithPreset:) toMenu:menu];
            if (bothKinds) [self addPresets:@"extract" title:@"Extract With" selector:@selector(extractWithPreset:) toMenu:menu];
            [self addAction:@"Add to New Archive…" selector:@selector(addToNewArchive:) toMenu:menu];
        }
        if (extras) [self addAction:@"Start Collecting" selector:@selector(startCollecting:) toMenu:menu];
    }
    if (extras) [self addAction:@"Checksums…" selector:@selector(checksums:) toMenu:menu];
    return menu;
}

- (void)addAction:(NSString*)title selector:(SEL)selector toMenu:(NSMenu*)menu {
    auto* item = [menu addItemWithTitle:title action:selector keyEquivalent:@""];
    item.target = self;
    if (finderSetting(@"icon-beside-the-menu", YES)) item.image = [self toolbarItemImage];
}

- (NSMenu*)addSubmenu:(NSString*)title toMenu:(NSMenu*)menu {
    auto* item = [menu addItemWithTitle:title action:nil keyEquivalent:@""];
    if (finderSetting(@"icon-beside-the-menu", YES)) item.image = [self toolbarItemImage];
    item.submenu = [[NSMenu alloc] initWithTitle:title];
    return item.submenu;
}

- (void)addPresets:(NSString*)kind title:(NSString*)title selector:(SEL)selector toMenu:(NSMenu*)menu {
    auto* presets = BSPresets(kind);
    if (presets.count == 0) return;
    auto* submenu = [self addSubmenu:title toMenu:menu];
    for (NSUInteger index = 0; index < presets.count; ++index) {
        auto* item = [submenu addItemWithTitle:presets[index].name action:selector keyEquivalent:@""];
        item.target = self;
        item.tag = static_cast<NSInteger>(index);
    }
}

// The title decides, because presets can change while the menu is open. The tag separates equal names.
- (NSString*)presetForItem:(NSMenuItem*)item kind:(NSString*)kind {
    auto* presets = BSPresets(kind);
    const auto index = static_cast<NSUInteger>(item.tag);
    if (index < presets.count && [presets[index].name isEqualToString:item.title]) return presets[index].identifier;
    for (BSPreset* preset in presets) if ([preset.name isEqualToString:item.title]) return preset.identifier;
    return nil;
}

- (void)runActionNamed:(NSString*)action options:(NSDictionary<NSString*, NSString*>*)options {
    BSOpenLink(BSAppLink(action, FIFinderSyncController.defaultController.selectedItemURLs, options, nil));
}

- (void)extractHere:(id)sender { [self runActionNamed:@"extract" options:@{@"to": @"here"}]; }
- (void)extractToDesktop:(id)sender { [self runActionNamed:@"extract" options:@{@"to": @"desktop"}]; }
- (void)extractWithPreset:(NSMenuItem*)sender {
    auto* preset = [self presetForItem:sender kind:@"extract"];
    if (preset) [self runActionNamed:@"extract" options:@{@"preset": preset}];
}
- (void)compressWithPreset:(NSMenuItem*)sender {
    auto* preset = [self presetForItem:sender kind:@"save"];
    if (preset) [self runActionNamed:@"compress" options:@{@"preset": preset}];
}
- (void)startCollecting:(id)sender { [self runActionNamed:@"collect"]; }

// Finder proxies menu items across processes and can omit representedObject.
- (void)runActionNamed:(NSString*)action {
    BSOpenInApp(action, FIFinderSyncController.defaultController.selectedItemURLs);
}

- (void)openArchives:(id)sender { [self runActionNamed:@"open"]; }
- (void)extractArchives:(id)sender { [self runActionNamed:@"extract"]; }
- (void)testArchives:(id)sender { [self runActionNamed:@"test"]; }
- (void)compressFiles:(id)sender { [self runActionNamed:@"compress"]; }
- (void)addToNewArchive:(id)sender { [self runActionNamed:@"add-to-new"]; }
- (void)checksums:(id)sender { [self runActionNamed:@"checksums"]; }
@end
