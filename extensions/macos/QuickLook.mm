#import "OpenInBitSquash.h"
#import "../../src/platform/SharedSettings.h"

#import <QuickLookUI/QuickLookUI.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <CoreFoundation/CoreFoundation.h>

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

// Runs the helper, which prints the contents of the archive as JSON.
NSDictionary* listArchive(NSURL* file, NSError** error) {
    NSURL* tool = [BSContainingApp() URLByAppendingPathComponent:@"Contents/Helpers/bitsquash-preview"];
    if (!tool) {
        if (error) *error = previewError(@"The BitSquash preview helper is unavailable.");
        return nil;
    }
    constexpr NSUInteger maxListing = 16 * 1024 * 1024;
    auto* process = [[NSTask alloc] init];
    process.executableURL = tool;
    id limit = setting(@"size-in-mb");
    const auto tarLimit = flag(@"skip-tar-files-over", YES)
        ? MAX(1, [limit respondsToSelector:@selector(longLongValue)] ? [limit longLongValue] : 500) * 1024 * 1024 : 0;
    process.arguments = @[file.pathExtension, flag(@"show-hidden-files", NO) ? @"1" : @"0",
                          [NSString stringWithFormat:@"%llu", tarLimit],
                          flag(@"open-packages-like-folders", NO) ? @"1" : @"0"];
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
    while (bytes.length <= maxListing) {
        auto* data = [handle readDataOfLength:65536];
        if (data.length == 0) break;
        [bytes appendData:data];
    }
    if (bytes.length > maxListing && process.running) [process terminate];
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
    {@"path", @"Name", nil, YES, 320},
    {@"modified", @"Modified", @"date-modified", YES, 140},
    {@"size", @"Size", @"size", YES, 80},
    {@"packedSize", @"Packed", @"packed-size", NO, 80},
    {@"ratio", @"Ratio", @"ratio", NO, 60},
    {@"kind", @"Kind", @"kind", NO, 120},
    {@"attributes", @"Attributes", @"attributes", NO, 90},
};

double ratio(NSDictionary* item) {
    const double size = [item[@"size"] doubleValue];
    return size > 0 ? 100.0 * [item[@"packedSize"] doubleValue] / size : 0;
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
@end

@implementation BSQuickLook

- (void)loadView {
    self.openLink = ^(NSURL* link) { BSOpenLink(link); };
    self.entries = @[];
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
        view.sortDescriptorPrototype = [NSSortDescriptor sortDescriptorWithKey:column.key
            ascending:[column.key isEqualToString:@"path"] || [column.key isEqualToString:@"kind"]];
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
    auto* stack = [NSStackView stackViewWithViews:@[bar, scroll]];
    stack.orientation = NSUserInterfaceLayoutOrientationVertical;
    stack.spacing = 0;
    [NSLayoutConstraint activateConstraints:@[
        [bar.widthAnchor constraintEqualToAnchor:stack.widthAnchor],
        [scroll.widthAnchor constraintEqualToAnchor:stack.widthAnchor],
    ]];
    stack.frame = NSMakeRect(0, 0, 760, 520);
    self.preferredContentSize = NSMakeSize(760, 520);
    self.view = stack;
    [self applyTextSize:0];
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
    NSString* key = order ? order.key : @"path";
    const BOOL ascending = order ? order.ascending : YES;
    const BOOL foldersFirst = self.foldersOnTop;
    self.entries = [self.entries sortedArrayUsingComparator:^NSComparisonResult(NSDictionary* left, NSDictionary* right) {
        const BOOL leftFolder = [left[@"directory"] boolValue];
        if (foldersFirst && leftFolder != [right[@"directory"] boolValue]) return leftFolder ? NSOrderedAscending : NSOrderedDescending;
        NSComparisonResult result = NSOrderedSame;
        if ([key isEqualToString:@"ratio"]) result = [@(ratio(left)) compare:@(ratio(right))];
        else if ([key isEqualToString:@"kind"]) result = [kindOf(left) localizedStandardCompare:kindOf(right)];
        else if (![key isEqualToString:@"path"]) result = [left[key] compare:right[key]];
        if (result == NSOrderedSame) {
            const auto names = [left[@"path"] localizedStandardCompare:right[@"path"]];
            // Equal values keep the names in alphabetical order in both directions.
            if (![key isEqualToString:@"path"]) return names;
            result = names;
        }
        return ascending ? result : static_cast<NSComparisonResult>(-result);
    }];
    [self.table reloadData];
    [self.table selectRowIndexes:[self.entries indexesOfObjectsPassingTest:^BOOL(NSDictionary* item, NSUInteger, BOOL*) {
        return [selected containsObject:item[@"path"]];
    }] byExtendingSelection:NO];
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
    return item[key] ? item[key] : @"";
}

- (NSView*)tableView:(NSTableView*)table viewForTableColumn:(NSTableColumn*)column row:(NSInteger)row {
    NSTableCellView* cell = [table makeViewWithIdentifier:column.identifier owner:self];
    if (!cell) {
        cell = [[NSTableCellView alloc] init];
        cell.identifier = column.identifier;
        auto* text = [NSTextField labelWithString:@""];
        text.lineBreakMode = NSLineBreakByTruncatingMiddle;
        text.translatesAutoresizingMaskIntoConstraints = NO;
        [cell addSubview:text];
        cell.textField = text;
        [NSLayoutConstraint activateConstraints:@[
            [text.leadingAnchor constraintEqualToAnchor:cell.leadingAnchor constant:2],
            [text.trailingAnchor constraintEqualToAnchor:cell.trailingAnchor constant:-2],
            [text.centerYAnchor constraintEqualToAnchor:cell.centerYAnchor],
        ]];
    }
    cell.textField.font = table.font;
    cell.textField.stringValue = [self textFor:column.identifier item:self.entries[static_cast<NSUInteger>(row)]];
    return cell;
}

@end
