#import "OpenInBitSquash.h"
#import "../../src/platform/SharedSettings.h"

#import <QuickLookUI/QuickLookUI.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <CoreFoundation/CoreFoundation.h>

#include <cstring>
#include <initializer_list>

namespace {

NSError* previewError(NSString* message) {
    return [NSError errorWithDomain:@"org.bitsquash.BitSquash.QuickLook" code:1
                           userInfo:@{NSLocalizedDescriptionKey:message}];
}

id setting(NSString* key) {
    return CFBridgingRelease(bs::copySharedSetting(
        (__bridge CFStringRef)[@"preferences/prefs-quick-look/" stringByAppendingString:key]));
}

BOOL flag(NSString* key, BOOL fallback) {
    id value = setting(key);
    return [value respondsToSelector:@selector(boolValue)] ? [value boolValue] : fallback;
}

// Runs the helper. It prints the contents of the archive as JSON, or the bytes of one entry.
NSData* runHelper(NSURL* file, NSString* entry, NSUInteger maxOutput, NSError** error) {
    NSURL* tool = [BSContainingApp() URLByAppendingPathComponent:@"Contents/Helpers/bitsquash-preview"];
    if (!tool) {
        if (error) *error = previewError(@"The BitSquash preview helper is unavailable.");
        return nil;
    }
    auto* process = [[NSTask alloc] init];
    process.executableURL = tool;
    id limit = setting(@"size-in-mb");
    const auto tarLimit = flag(@"skip-tar-files-over", YES)
        ? MAX(1, [limit respondsToSelector:@selector(longLongValue)] ? [limit longLongValue] : 500) * 1024 * 1024 : 0;
    auto* arguments = [NSMutableArray<NSString*> arrayWithArray:@[
        file.pathExtension, flag(@"show-hidden-files", NO) ? @"1" : @"0", [NSString stringWithFormat:@"%llu", tarLimit],
        flag(@"open-packages-like-folders", NO) ? @"1" : @"0"]];
    if (entry) [arguments addObjectsFromArray:@[entry, [NSString stringWithFormat:@"%lu", static_cast<unsigned long>(maxOutput)]]];
    process.arguments = arguments;
    auto* output = [NSPipe pipe];
    process.standardOutput = output;
    process.standardError = NSFileHandle.fileHandleWithNullDevice;
    const BOOL scoped = [file startAccessingSecurityScopedResource];
    auto* input = [NSFileHandle fileHandleForReadingFromURL:file error:error];
    if (!input) {
        if (scoped) [file stopAccessingSecurityScopedResource];
        return nil;
    }
    process.standardInput = input;
    const BOOL launched = [process launchAndReturnError:error];
    if (!launched) {
        [input closeFile];
        if (scoped) [file stopAccessingSecurityScopedResource];
        return nil;
    }

    dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 8 * NSEC_PER_SEC), dispatch_get_global_queue(QOS_CLASS_UTILITY, 0), ^{
        if (process.running) [process terminate];
    });
    NSMutableData* bytes = [NSMutableData data];
    auto* handle = output.fileHandleForReading;
    while (bytes.length <= maxOutput) {
        auto* data = [handle readDataOfLength:65536];
        if (data.length == 0) break;
        [bytes appendData:data];
    }
    if (bytes.length > maxOutput && process.running) [process terminate];
    [handle closeFile];
    [process waitUntilExit];
    [input closeFile];
    if (scoped) [file stopAccessingSecurityScopedResource];
    if (process.terminationStatus == 3) {
        if (error) *error = previewError(@"This TAR archive is larger than the Quick Look size limit.");
        return nil;
    }
    if (process.terminationStatus != 0) {
        if (error) *error = previewError(@"BitSquash could not list this archive.");
        return nil;
    }
    return bytes;
}

NSDictionary* listArchive(NSURL* file, NSError** error) {
    auto* bytes = runHelper(file, nil, 16 * 1024 * 1024, error);
    if (!bytes) return nil;
    id payload = [NSJSONSerialization JSONObjectWithData:bytes options:0 error:error];
    if ([payload isKindOfClass:NSDictionary.class] && [payload[@"entries"] isKindOfClass:NSArray.class]) return payload;
    if (error && !*error) *error = previewError(@"BitSquash could not list this archive.");
    return nil;
}

struct Column {
    NSString* key;
    NSString* title;
    NSString* setting; // nil for a column that always shows
    BOOL shown;
    CGFloat width;
};

const Column columns[] = {
    {@"path", @"Name", nil, YES, 260},
    {@"modified", @"Modified", @"date-modified", YES, 140},
    {@"size", @"Size", @"size", YES, 80},
    {@"packedSize", @"Packed", @"packed-size", NO, 80},
    {@"ratio", @"Ratio", @"ratio", NO, 60},
    {@"kind", @"Kind", @"kind", NO, 120},
    {@"attributes", @"Attributes", @"attributes", NO, 90},
    {@"folder", @"Folder", nil, YES, 220},
};

double ratio(NSDictionary* item) {
    const double size = [item[@"size"] doubleValue];
    return size > 0 ? 100.0 * [item[@"packedSize"] doubleValue] / size : 0;
}

NSString* nameOf(NSDictionary* item) { return [item[@"path"] lastPathComponent]; }
NSString* folderOf(NSDictionary* item) { return [item[@"path"] stringByDeletingLastPathComponent]; }

enum class SlideKind { None, Image, Text };

// The types that a slide can show. A PDF shows its first page as an image.
SlideKind slideKind(NSDictionary* item) {
    NSString* extension = [item[@"path"] pathExtension];
    if ([item[@"directory"] boolValue] || extension.length == 0) return SlideKind::None;
    auto* type = [UTType typeWithFilenameExtension:extension];
    if ([type conformsToType:UTTypeImage] || [type conformsToType:UTTypePDF]) return SlideKind::Image;
    if ([type conformsToType:UTTypeRTF]) return SlideKind::None;
    return [type conformsToType:UTTypeText] ? SlideKind::Text : SlideKind::None;
}

BOOL isSlide(NSDictionary* item) { 
    return slideKind(item) != SlideKind::None && ![item[@"encrypted"] boolValue] && [item[@"size"] unsignedLongLongValue] > 0;
}

NSString* slideText(NSData* data) {
    constexpr NSUInteger maxText = 256 * 1024;
    const BOOL cut = data.length > maxText;
    auto* start = cut ? [data subdataWithRange:NSMakeRange(0, maxText)] : data;
    const auto* bytes = static_cast<const unsigned char*>(start.bytes);
    const bool wide = start.length >= 2 && ((bytes[0] == 0xFF && bytes[1] == 0xFE) || (bytes[0] == 0xFE && bytes[1] == 0xFF));
    if (!wide && start.length > 0 && std::memchr(bytes, 0, start.length)) return nil;
    NSString* text = nil;
    // The cut can fall inside a character.
    for (NSUInteger drop = 0; !wide && !text && drop < (cut ? 4 : 1); ++drop) {
        text = [[NSString alloc] initWithData:[start subdataWithRange:NSMakeRange(0, start.length - MIN(drop, start.length))]
                                     encoding:NSUTF8StringEncoding];
    }
    if (!text) text = [[NSString alloc] initWithData:start encoding:wide ? NSUTF16StringEncoding : NSWindowsCP1252StringEncoding];
    if (!text) text = [[NSString alloc] initWithData:start encoding:NSISOLatin1StringEncoding];
    return cut ? [text stringByAppendingString:@"\n…"] : text;
}

// Puts each folder before its contents, as the folders appear in Finder.
NSComparisonResult folderOrder(NSDictionary* left, NSDictionary* right, BOOL foldersFirst) {
    auto* leftParts = [left[@"path"] pathComponents];
    auto* rightParts = [right[@"path"] pathComponents];
    for (NSUInteger i = 0; i < MIN(leftParts.count, rightParts.count); ++i) {
        if ([leftParts[i] isEqualToString:rightParts[i]]) continue;
        const BOOL leftFolder = i + 1 < leftParts.count || [left[@"directory"] boolValue];
        const BOOL rightFolder = i + 1 < rightParts.count || [right[@"directory"] boolValue];
        if (foldersFirst && leftFolder != rightFolder) return leftFolder ? NSOrderedAscending : NSOrderedDescending;
        const auto order = [leftParts[i] localizedStandardCompare:rightParts[i]];
        return order == NSOrderedSame ? [leftParts[i] compare:rightParts[i]] : order;
    }
    return [@(leftParts.count) compare:@(rightParts.count)];
}

BOOL isNumber(NSString* key) { return [@[@"size", @"packedSize", @"ratio"] containsObject:key]; }

NSImage* iconOf(NSDictionary* item) {
    NSString* extension = [item[@"path"] pathExtension];
    UTType* type = [item[@"directory"] boolValue] ? UTTypeFolder
        : extension.length > 0 ? [UTType typeWithFilenameExtension:extension] : nil;
    return [NSWorkspace.sharedWorkspace iconForContentType:type ? type : UTTypeData];
}

NSString* kindOf(NSDictionary* item) {
    if ([item[@"directory"] boolValue]) return @"Folder";
    NSString* extension = [item[@"path"] pathExtension];
    auto* type = extension.length > 0 ? [UTType typeWithFilenameExtension:extension] : nil;
    return type.localizedDescription ? type.localizedDescription : @"File";
}

} // namespace

@interface BSQuickLook : NSViewController <QLPreviewingController, NSTableViewDataSource, NSTableViewDelegate, NSMenuDelegate>
@property(nonatomic, strong) NSURL* file;
@property(nonatomic, copy) NSArray<NSDictionary*>* entries;
@property(nonatomic, strong) NSTableView* table;
@property(nonatomic, strong) NSTextField* summary;
@property(nonatomic, strong) NSPopUpButton* extract;
@property(nonatomic, strong) NSByteCountFormatter* sizes;
@property(nonatomic, strong) NSDateFormatter* dates;
@property(nonatomic, copy) void (^openLink)(NSURL*);
@property(nonatomic) unsigned long long largestSlide;
@property(nonatomic, strong) NSImageView* picture;
@property(nonatomic, strong) NSScrollView* textArea;
@property(nonatomic, strong) NSTextView* text;
@property(nonatomic, strong) NSStackView* notice;
@property(nonatomic, strong) NSImageView* noticeIcon;
@property(nonatomic, strong) NSImageView* noticeBadge;
@property(nonatomic, strong) NSTextField* noticeText;
@property(nonatomic, strong) NSTextField* caption;
@property(nonatomic, strong) NSTextField* counter;
@property(nonatomic, strong) NSArray<NSButton*>* slideButtons;
@property(nonatomic, copy) NSString* shownPath;
@property(nonatomic) NSUInteger slideRequest;
@property(nonatomic) BOOL playing;
@property(nonatomic) BOOL restoringSelection;
@property(nonatomic, strong) NSTimer* slideTimer;
@property(nonatomic, strong) dispatch_queue_t slideQueue;
@end

@implementation BSQuickLook

- (void)loadView {
    self.openLink = ^(NSURL* link) { BSOpenLink(link); };
    self.entries = @[];
    self.largestSlide = 50 * 1024 * 1024;
    self.slideQueue = dispatch_queue_create("org.bitsquash.BitSquash.QuickLook.slides", DISPATCH_QUEUE_SERIAL);
    self.sizes = [[NSByteCountFormatter alloc] init];
    self.dates = [[NSDateFormatter alloc] init];
    self.dates.dateStyle = NSDateFormatterShortStyle;
    self.dates.timeStyle = NSDateFormatterShortStyle;
    self.dates.doesRelativeDateFormatting = YES;

    self.table = [[NSTableView alloc] init];
    self.table.dataSource = self;
    self.table.delegate = self;
    self.table.allowsMultipleSelection = YES;
    self.table.usesAlternatingRowBackgroundColors = YES;
    self.table.accessibilityLabel = @"Archive contents";
    for (const auto& column : columns) {
        if (column.setting && !flag(column.setting, column.shown)) continue;
        auto* view = [[NSTableColumn alloc] initWithIdentifier:column.key];
        view.title = column.title;
        view.width = column.width;
        view.minWidth = 40;
        if (isNumber(column.key)) view.headerCell.alignment = NSTextAlignmentRight;
        view.sortDescriptorPrototype = [NSSortDescriptor sortDescriptorWithKey:column.key
            ascending:[column.key isEqualToString:@"path"] || [column.key isEqualToString:@"kind"] ||
                      [column.key isEqualToString:@"folder"]];
        [self.table addTableColumn:view];
    }
    self.table.menu = [[NSMenu alloc] init];
    self.table.menu.delegate = self;
    auto* scroll = [[NSScrollView alloc] init];
    scroll.documentView = self.table;
    scroll.hasVerticalScroller = YES;
    scroll.hasHorizontalScroller = YES;

    self.summary = [NSTextField labelWithString:@""];
    self.summary.lineBreakMode = NSLineBreakByTruncatingTail;
    [self.summary setContentCompressionResistancePriority:NSLayoutPriorityDefaultLow
                                          forOrientation:NSLayoutConstraintOrientationHorizontal];
    [self.summary setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
    self.extract = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:YES];
    [self.extract addItemWithTitle:@"Extract All"];
    [self addExtractActionsToMenu:self.extract.menu];
    auto* view = [[NSPopUpButton alloc] initWithFrame:NSZeroRect pullsDown:YES];
    [view addItemWithTitle:@"View"];
    view.menu.delegate = self;
    [self addItem:@"Folders on Top" action:@selector(toggleFolders:) toMenu:view.menu];
    [self addItem:@"Larger Text" action:@selector(enlargeText:) toMenu:view.menu];
    [self addItem:@"Smaller Text" action:@selector(reduceText:) toMenu:view.menu];
    auto* open = [NSButton buttonWithTitle:@"Open in BitSquash" target:self action:@selector(openArchive:)];
    auto* bar = [NSStackView stackViewWithViews:@[self.summary, view, self.extract, open]];
    bar.distribution = NSStackViewDistributionFill;
    bar.edgeInsets = NSEdgeInsetsMake(8, 12, 8, 12);
    auto* slide = [self makeSlideView];
    auto* controls = [self makeSlideControls];
    auto* stack = [NSStackView stackViewWithViews:@[bar, slide, controls, scroll]];
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.spacing = 0;
    [NSLayoutConstraint activateConstraints:@[
        [bar.widthAnchor constraintEqualToAnchor:stack.widthAnchor],
        [scroll.widthAnchor constraintEqualToAnchor:stack.widthAnchor],
        [slide.widthAnchor constraintEqualToAnchor:stack.widthAnchor],
        [controls.widthAnchor constraintEqualToAnchor:stack.widthAnchor],
        [slide.heightAnchor constraintEqualToAnchor:scroll.heightAnchor multiplier:1.5],
    ]];
    stack.frame = NSMakeRect(0, 0, 760, 640);
    self.preferredContentSize = NSMakeSize(760, 640);
    self.view = stack;
    [self applyTextSize:0];
}

- (NSView*)makeSlideView {
    self.picture = [[NSImageView alloc] init];
    self.picture.imageScaling = NSImageScaleProportionallyDown;
    self.textArea = [NSTextView scrollableTextView];
    self.text = self.textArea.documentView;
    self.text.editable = NO;
    self.text.richText = NO;
    self.text.font = [NSFont monospacedSystemFontOfSize:12 weight:NSFontWeightRegular];
    self.text.textContainerInset = NSMakeSize(8, 8);
    // The BitSquash icon shows that BitSquash looked at the file. A warning sits on its corner.
    NSString* app = BSContainingApp().path;
    auto* squash = app ? [NSWorkspace.sharedWorkspace iconForFile:app] : [NSImage imageNamed:NSImageNameApplicationIcon];
    squash.size = NSMakeSize(72, 72);
    self.noticeIcon = [NSImageView imageViewWithImage:squash];
    self.noticeBadge = [NSImageView imageViewWithImage:[NSImage imageNamed:NSImageNameCaution]];
    self.noticeBadge.translatesAutoresizingMaskIntoConstraints = NO;
    [self.noticeIcon addSubview:self.noticeBadge];
    self.noticeText = [NSTextField wrappingLabelWithString:@"Loading…"];
    self.noticeText.alignment = NSTextAlignmentCenter;
    self.notice = [NSStackView stackViewWithViews:@[self.noticeIcon, self.noticeText]];
    self.notice.orientation = NSUserInterfaceLayoutOrientationVertical;
    self.notice.spacing = 12;
    self.noticeIcon.hidden = YES;
    self.picture.hidden = self.textArea.hidden = YES;

    auto* area = [[NSView alloc] init];
    for (NSView* view in @[self.picture, self.textArea, self.notice]) {
        view.translatesAutoresizingMaskIntoConstraints = NO;
        [area addSubview:view];
    }
    for (NSView* view in @[self.picture, self.textArea]) {
        // A large picture must not push the window open.
        for (const auto direction : {NSLayoutConstraintOrientationHorizontal, NSLayoutConstraintOrientationVertical}) {
            [view setContentCompressionResistancePriority:1 forOrientation:direction];
            [view setContentHuggingPriority:1 forOrientation:direction];
        }
        [NSLayoutConstraint activateConstraints:@[
            [view.leadingAnchor constraintEqualToAnchor:area.leadingAnchor constant:8],
            [view.trailingAnchor constraintEqualToAnchor:area.trailingAnchor constant:-8],
            [view.topAnchor constraintEqualToAnchor:area.topAnchor],
            [view.bottomAnchor constraintEqualToAnchor:area.bottomAnchor],
        ]];
    }
    [NSLayoutConstraint activateConstraints:@[
        [self.notice.centerXAnchor constraintEqualToAnchor:area.centerXAnchor],
        [self.notice.centerYAnchor constraintEqualToAnchor:area.centerYAnchor],
        [self.notice.widthAnchor constraintLessThanOrEqualToAnchor:area.widthAnchor constant:-32],
        [self.noticeIcon.widthAnchor constraintEqualToConstant:72],
        [self.noticeIcon.heightAnchor constraintEqualToConstant:72],
        [self.noticeBadge.widthAnchor constraintEqualToConstant:36],
        [self.noticeBadge.heightAnchor constraintEqualToConstant:36],
        [self.noticeBadge.trailingAnchor constraintEqualToAnchor:self.noticeIcon.trailingAnchor],
        [self.noticeBadge.bottomAnchor constraintEqualToAnchor:self.noticeIcon.bottomAnchor],
    ]];
    return area;
}

- (NSView*)makeSlideControls {
    const auto button = [self](NSString* symbol, NSString* title, SEL action) {
        auto* control = [NSButton buttonWithImage:[NSImage imageWithSystemSymbolName:symbol accessibilityDescription:title]
                                           target:self action:action];
        control.bordered = NO;
        control.toolTip = title;
        control.enabled = NO;
        return control;
    };
    self.slideButtons = @[button(@"backward.end.fill", @"Previous", @selector(previousSlide:)),
                          button(@"play.fill", @"Play", @selector(togglePlaying:)),
                          button(@"forward.end.fill", @"Next", @selector(nextSlide:))];
    self.caption = [NSTextField labelWithString:@""];
    self.caption.lineBreakMode = NSLineBreakByTruncatingMiddle;
    [self.caption setContentCompressionResistancePriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
    [self.caption setContentHuggingPriority:1 forOrientation:NSLayoutConstraintOrientationHorizontal];
    self.counter = [NSTextField labelWithString:@""];
    auto* bar = [NSStackView stackViewWithViews:[self.slideButtons arrayByAddingObjectsFromArray:@[self.caption, self.counter]]];
    bar.distribution = NSStackViewDistributionFill;
    bar.edgeInsets = NSEdgeInsetsMake(6, 12, 6, 12);
    return bar;
}

// The slides follow the rows of the table, so they follow its sorting too.
- (NSArray<NSDictionary*>*)slides {
    return [self.entries filteredArrayUsingPredicate:[NSPredicate predicateWithBlock:^BOOL(NSDictionary* item, NSDictionary*) {
        return isSlide(item);
    }]];
}

- (void)setPlaying:(BOOL)playing {
    _playing = playing;
    auto* button = self.slideButtons[1];
    auto* title = playing ? @"Pause" : @"Play";
    button.image = [NSImage imageWithSystemSymbolName:playing ? @"pause.fill" : @"play.fill" accessibilityDescription:title];
    button.toolTip = title;
    [self scheduleSlide];
}

- (void)scheduleSlide {
    [self.slideTimer invalidate];
    self.slideTimer = nil;
    if (!self.playing) return;
    __weak BSQuickLook* preview = self;
    self.slideTimer = [NSTimer scheduledTimerWithTimeInterval:4 repeats:NO block:^(NSTimer*) {
        // Quick Look can keep a closed preview for a while.
        if (preview.view.window) [preview stepSlides:1];
        else preview.playing = NO;
    }];
}

- (void)viewWillDisappear {
    [super viewWillDisappear];
    self.playing = NO;
}

- (void)previousSlide:(id)sender {
    self.playing = NO;
    [self stepSlides:-1];
}

- (void)nextSlide:(id)sender {
    self.playing = NO;
    [self stepSlides:1];
}

- (void)togglePlaying:(id)sender { self.playing = !self.playing; }

- (void)stepSlides:(NSInteger)offset {
    auto* slides = [self.entries indexesOfObjectsPassingTest:^BOOL(NSDictionary* item, NSUInteger, BOOL*) { return isSlide(item); }];
    if (slides.count == 0) return;
    // A file without a slide can be on show, so look for its neighbors in the table.
    const auto shown = [self rowOfPath:self.shownPath];
    NSUInteger row = NSNotFound;
    if (shown >= 0) {
        const auto from = static_cast<NSUInteger>(shown);
        row = offset > 0 ? [slides indexGreaterThanIndex:from] : [slides indexLessThanIndex:from];
    }
    if (row == NSNotFound) row = offset > 0 ? slides.firstIndex : slides.lastIndex;
    [self showSlide:self.entries[row]];
    [self.table scrollRowToVisible:static_cast<NSInteger>(row)];
}

- (NSInteger)rowOfPath:(NSString*)path {
    const auto row = [self.entries indexOfObjectPassingTest:^BOOL(NSDictionary* item, NSUInteger, BOOL*) {
        return [item[@"path"] isEqualToString:path];
    }];
    return row == NSNotFound ? -1 : static_cast<NSInteger>(row);
}

- (void)showNotice:(NSString*)message warning:(BOOL)warning {
    self.picture.hidden = self.textArea.hidden = YES;
    self.notice.hidden = NO;
    self.noticeIcon.hidden = NO;
    self.noticeBadge.hidden = !warning;
    self.noticeText.stringValue = message;
}

- (void)showSlide:(NSDictionary*)item {
    NSString* path = item[@"path"];
    const auto request = ++self.slideRequest;
    self.shownPath = path;
    self.caption.stringValue = path;
    auto* slides = self.slides;
    const auto place = [slides indexOfObject:item];
    self.counter.stringValue = place == NSNotFound ? @""
        : [NSString stringWithFormat:@"%lu of %lu", static_cast<unsigned long>(place + 1), static_cast<unsigned long>(slides.count)];
    const auto kind = slideKind(item);
    if ([item[@"encrypted"] boolValue]) {
        return [self showNotice:@"This file is encrypted. Open the archive in BitSquash to see it." warning:NO];
    }
    if (![item[@"directory"] boolValue] && [item[@"size"] unsignedLongLongValue] == 0) {
        return [self showNotice:@"This file is empty." warning:NO];
    }
    if (kind == SlideKind::None) return [self showNotice:@"Unsupported format" warning:NO];
    if ([item[@"size"] unsignedLongLongValue] > self.largestSlide) {
        [self showNotice:[NSString stringWithFormat:@"This file is too large to preview.\n%@",
                          [self.sizes stringFromByteCount:[item[@"size"] longLongValue]]] warning:YES];
        return [self scheduleSlide];
    }
    [self.slideTimer invalidate];
    auto* file = self.file;
    const auto limit = static_cast<NSUInteger>(self.largestSlide);
    __weak BSQuickLook* preview = self;
    dispatch_async(self.slideQueue, ^{
        // Skip slides that went by while an earlier one loaded.
        __block BOOL current = NO;
        dispatch_sync(dispatch_get_main_queue(), ^{ current = preview.slideRequest == request; });
        if (!current) return;
        auto* data = runHelper(file, path, limit, nil);
        auto* image = data && kind == SlideKind::Image ? [[NSImage alloc] initWithData:data] : nil;
        auto* text = data && kind == SlideKind::Text ? slideText(data) : nil;
        dispatch_async(dispatch_get_main_queue(), ^{
            if (preview.slideRequest != request) return;
            [preview showImage:image text:text];
            [preview scheduleSlide];
        });
    });
}

- (void)showImage:(NSImage*)image text:(NSString*)text {
    if (!image.valid && !text) return [self showNotice:@"This file could not be previewed." warning:NO];
    self.notice.hidden = YES;
    self.picture.hidden = text != nil;
    self.textArea.hidden = text == nil;
    self.picture.image = image;
    self.text.string = text ? text : @"";
    [self.text scrollRangeToVisible:NSMakeRange(0, 0)];
}

- (NSMenuItem*)addItem:(NSString*)title action:(SEL)action toMenu:(NSMenu*)menu {
    auto* item = [menu addItemWithTitle:title action:action keyEquivalent:@""];
    item.target = self;
    return item;
}

- (void)addExtractActionsToMenu:(NSMenu*)menu {
    [self addItem:@"To This Folder" action:@selector(extractItems:) toMenu:menu].representedObject = @{@"to": @"here"};
    [self addItem:@"To Desktop" action:@selector(extractItems:) toMenu:menu].representedObject = @{@"to": @"desktop"};
    auto* presets = BSPresets(@"extract");
    if (presets.count > 0) [menu addItem:NSMenuItem.separatorItem];
    for (BSPreset* preset in presets) {
        [self addItem:preset.name action:@selector(extractItems:) toMenu:menu].representedObject = @{@"preset": preset.identifier};
    }
}

- (void)menuNeedsUpdate:(NSMenu*)menu {
    if (menu != self.table.menu) {
        [menu itemWithTitle:@"Folders on Top"].state = self.foldersOnTop ? NSControlStateValueOn : NSControlStateValueOff;
        return;
    }
    [menu removeAllItems];
    // A right-click outside the selection acts on the clicked row.
    const auto row = self.table.clickedRow;
    if (row >= 0 && ![self.table isRowSelected:row]) {
        [self.table selectRowIndexes:[NSIndexSet indexSetWithIndex:static_cast<NSUInteger>(row)] byExtendingSelection:NO];
    }
    auto* title = [menu addItemWithTitle:self.extract.title action:nil keyEquivalent:@""];
    title.enabled = NO;
    [self addExtractActionsToMenu:menu];
    [menu addItem:NSMenuItem.separatorItem];
    [self addItem:@"Open in BitSquash" action:@selector(openArchive:) toMenu:menu];
}

- (BOOL)foldersOnTop {
    id value = [NSUserDefaults.standardUserDefaults objectForKey:@"foldersOnTop"];
    return value ? [value boolValue] : YES;
}

- (void)toggleFolders:(id)sender {
    [NSUserDefaults.standardUserDefaults setBool:!self.foldersOnTop forKey:@"foldersOnTop"];
    [self sortEntries];
}

- (void)applyTextSize:(NSInteger)change {
    auto* defaults = NSUserDefaults.standardUserDefaults;
    const auto stored = [defaults integerForKey:@"textSize"];
    const auto size = MIN(36, MAX(9, (stored > 0 ? stored : 13) + change));
    if (change != 0) [defaults setInteger:size forKey:@"textSize"];
    self.table.rowHeight = size + 9;
    self.table.font = [NSFont systemFontOfSize:size];
    [self.table reloadData];
}

- (void)enlargeText:(id)sender { [self applyTextSize:1]; }
- (void)reduceText:(id)sender { [self applyTextSize:-1]; }

- (NSArray<NSString*>*)selectedPaths {
    auto* paths = [NSMutableArray<NSString*> array];
    [self.table.selectedRowIndexes enumerateIndexesUsingBlock:^(NSUInteger row, BOOL*) {
        [paths addObject:self.entries[row][@"path"]];
    }];
    return paths;
}

- (void)extractItems:(NSMenuItem*)sender {
    self.openLink(BSAppLink(@"extract", @[self.file], sender.representedObject, self.selectedPaths));
}

- (void)openArchive:(id)sender {
    self.openLink(BSAppLink(@"open", @[self.file], nil, nil));
}

- (void)sortEntries {
    auto* selected = [NSSet setWithArray:self.selectedPaths];
    auto* order = self.table.sortDescriptors.firstObject;
    NSString* key = order.key;
    const BOOL ascending = order.ascending;
    const BOOL foldersFirst = self.foldersOnTop;
    self.entries = [self.entries sortedArrayUsingComparator:^NSComparisonResult(NSDictionary* left, NSDictionary* right) {
        // Until a column is chosen, the rows follow the folders of the archive.
        if (!key) return folderOrder(left, right, foldersFirst);
        const BOOL leftFolder = [left[@"directory"] boolValue];
        if (foldersFirst && leftFolder != [right[@"directory"] boolValue]) return leftFolder ? NSOrderedAscending : NSOrderedDescending;
        NSComparisonResult result = NSOrderedSame;
        if ([key isEqualToString:@"ratio"]) result = [@(ratio(left)) compare:@(ratio(right))];
        else if ([key isEqualToString:@"kind"]) result = [kindOf(left) localizedStandardCompare:kindOf(right)];
        else if ([key isEqualToString:@"folder"]) result = [folderOf(left) localizedStandardCompare:folderOf(right)];
        else if (![key isEqualToString:@"path"]) result = [left[key] compare:right[key]];
        if (result == NSOrderedSame) {
            auto names = [nameOf(left) localizedStandardCompare:nameOf(right)];
            if (names == NSOrderedSame) names = [left[@"path"] localizedStandardCompare:right[@"path"]];
            // Equal values keep the names in alphabetical order in both directions.
            if (![key isEqualToString:@"path"]) return names;
            result = names;
        }
        return ascending ? result : static_cast<NSComparisonResult>(-result);
    }];
    [self.table reloadData];
    self.restoringSelection = YES;
    [self.table selectRowIndexes:[self.entries indexesOfObjectsPassingTest:^BOOL(NSDictionary* item, NSUInteger, BOOL*) {
        return [selected containsObject:item[@"path"]];
    }] byExtendingSelection:NO];
    self.restoringSelection = NO;
}

- (void)showListing:(NSDictionary*)payload {
    self.entries = payload[@"entries"];
    const auto total = [payload[@"totalCount"] unsignedIntegerValue];
    auto* text = [NSString stringWithFormat:@"%lu %@, %@", static_cast<unsigned long>(total), total == 1 ? @"item" : @"items",
        [self.sizes stringFromByteCount:[payload[@"totalSize"] longLongValue]]];
    if (total > self.entries.count) {
        text = [text stringByAppendingFormat:@" (showing the first %lu)", static_cast<unsigned long>(self.entries.count)];
    }
    self.summary.stringValue = text;
    [self sortEntries];
    const auto slides = self.slides.count;
    for (NSButton* button in self.slideButtons) button.enabled = slides > 1;
    if (slides == 0) return [self showNotice:@"Nothing in this archive can be previewed." warning:NO];
    [self stepSlides:1];
    self.playing = slides > 1;
}

- (void)preparePreviewOfFileAtURL:(NSURL*)url completionHandler:(void (^)(NSError*))handler {
    self.file = url;
    [self view];
    dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
        NSError* error = nil;
        auto* payload = listArchive(url, &error);
        dispatch_async(dispatch_get_main_queue(), ^{
            if (payload) [self showListing:payload];
            handler(payload ? nil : error ? error : previewError(@"BitSquash could not list this archive."));
        });
    });
}

- (NSInteger)numberOfRowsInTableView:(NSTableView*)table { return static_cast<NSInteger>(self.entries.count); }

- (void)tableView:(NSTableView*)table sortDescriptorsDidChange:(NSArray<NSSortDescriptor*>*)previous { [self sortEntries]; }

- (void)tableViewSelectionDidChange:(NSNotification*)notice {
    const auto count = self.table.selectedRowIndexes.count;
    [self.extract itemAtIndex:0].title = count > 0 ? @"Extract Selected" : @"Extract All";
    if (count != 1 || self.restoringSelection) return;
    auto* item = self.entries[self.table.selectedRowIndexes.firstIndex];
    if ([item[@"path"] isEqualToString:self.shownPath]) return;
    self.playing = NO;
    if (![item[@"directory"] boolValue]) return [self showSlide:item];
    // A folder shows the first slide inside it.
    auto* folder = [item[@"path"] stringByAppendingString:@"/"];
    for (NSDictionary* slide in self.slides) {
        if ([slide[@"path"] hasPrefix:folder]) return [self showSlide:slide];
    }
}

- (NSString*)textFor:(NSString*)key item:(NSDictionary*)item {
    const BOOL folder = [item[@"directory"] boolValue];
    if ([key isEqualToString:@"modified"]) {
        const auto time = [item[key] doubleValue];
        return time > 0 ? [self.dates stringFromDate:[NSDate dateWithTimeIntervalSince1970:time]] : @"";
    }
    if ([key isEqualToString:@"size"] || [key isEqualToString:@"packedSize"]) {
        return folder ? @"—" : [self.sizes stringFromByteCount:[item[key] longLongValue]];
    }
    if ([key isEqualToString:@"ratio"]) return folder ? @"—" : [NSString stringWithFormat:@"%.0f%%", ratio(item)];
    if ([key isEqualToString:@"kind"]) return kindOf(item);
    if ([key isEqualToString:@"path"]) return nameOf(item);
    if ([key isEqualToString:@"folder"]) return folderOf(item);
    return item[key] ? item[key] : @"";
}

- (NSView*)tableView:(NSTableView*)table viewForTableColumn:(NSTableColumn*)column row:(NSInteger)row {
    auto* item = self.entries[static_cast<NSUInteger>(row)];
    const BOOL showsIcon = [column.identifier isEqualToString:@"path"];
    NSTableCellView* cell = [table makeViewWithIdentifier:column.identifier owner:self];
    if (!cell) {
        cell = [[NSTableCellView alloc] init];
        cell.identifier = column.identifier;
        auto* text = [NSTextField labelWithString:@""];
        text.lineBreakMode = NSLineBreakByTruncatingMiddle;
        text.translatesAutoresizingMaskIntoConstraints = NO;
        [cell addSubview:text];
        cell.textField = text;
        if (isNumber(column.identifier)) text.alignment = NSTextAlignmentRight;
        auto* leading = cell.leadingAnchor;
        if (showsIcon) {
            auto* icon = [[NSImageView alloc] init];
            icon.translatesAutoresizingMaskIntoConstraints = NO;
            [cell addSubview:icon];
            cell.imageView = icon;
            [NSLayoutConstraint activateConstraints:@[
                [icon.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor constant:2],
                [icon.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor],
                [icon.widthAnchor constraintEqualToConstant:16],
                [icon.heightAnchor constraintEqualToConstant:16],
            ]];
            leading = icon.trailingAnchor;
        }
        [NSLayoutConstraint activateConstraints:@[
            [text.leadingAnchor constraintEqualToAnchor:leading constant:showsIcon ? 5 : 2],
            [text.trailingAnchor constraintEqualToAnchor:cell.trailingAnchor constant:-2],
            [text.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor],
        ]];
    }
    cell.textField.font = table.font;
    cell.textField.stringValue = [self textFor:column.identifier item:item];
    cell.toolTip = showsIcon ? item[@"path"] : nil;
    if (showsIcon) cell.imageView.image = iconOf(item);
    return cell;
}

@end
