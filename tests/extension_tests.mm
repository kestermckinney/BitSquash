// Runs the code of the Finder and Quick Look extensions in an ordinary process.
#include "../extensions/macos/Finder.mm"
#include "../extensions/macos/QuickLook.mm"

#include <cstdio>

namespace {

int failures = 0;

void check(bool passed, const char* text, int line) {
    if (passed) return;
    ++failures;
    std::printf("FAIL line %d: %s\n", line, text);
}
#define CHECK(condition) check((condition), #condition, __LINE__)

void set(NSString* key, id value) {
    CFPreferencesSetAppValue((__bridge CFStringRef)[key stringByReplacingOccurrencesOfString:@"/" withString:@"."],
                             (__bridge CFPropertyListRef)value, bs::sharedSettingsDomain);
    CFPreferencesAppSynchronize(bs::sharedSettingsDomain);
}

NSString* titles(NSMenu* menu) { return [[menu.itemArray valueForKey:@"title"] componentsJoinedByString:@","]; }

// Context menus group the actions under one BitSquash submenu; toolbar menus keep them flat.
NSMenu* menuActions(NSMenu* menu) {
    if (menu.numberOfItems == 1 && [menu.itemArray.firstObject.title isEqualToString:@"BitSquash"])
        return menu.itemArray.firstObject.submenu ?: menu;
    return menu;
}

NSString* value(NSURL* link, NSString* name) {
    auto* parts = [NSURLComponents componentsWithURL:link resolvingAgainstBaseURL:NO];
    auto* found = [NSMutableArray array];
    for (NSURLQueryItem* item in parts.queryItems) if ([item.name isEqualToString:name]) [found addObject:item.value];
    return [found componentsJoinedByString:@","];
}

NSString* names(BSQuickLook* preview) { return [[preview.entries valueForKey:@"path"] componentsJoinedByString:@","]; }

bool waitFor(bool (^done)(void)) {
    auto* limit = [NSDate dateWithTimeIntervalSinceNow:15];
    while (!done() && limit.timeIntervalSinceNow > 0) {
        [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.01]];
    }
    return done();
}

void testFinderMenu() {
    auto* finder = [BSFinder alloc];
    auto* archive = @[[NSURL fileURLWithPath:@"/tmp/a.zip"]];
    auto* text = @[[NSURL fileURLWithPath:@"/tmp/a.txt"]];
    auto* secondText = [NSURL fileURLWithPath:@"/tmp/b.txt"];
    auto* secondArchive = [NSURL fileURLWithPath:@"/tmp/b.7z"];
    const auto menu = [finder](NSArray* files, FIMenuKind kind = FIMenuKindContextualMenuForItems) {
        return [finder menuForFiles:files kind:kind];
    };
    const auto actions = [&menu](NSArray* files) { return menuActions(menu(files)); };
    // Context menus are grouped under BitSquash; toolbar menus keep their actions flat.
    CHECK([titles(menu(text)) isEqualToString:@"BitSquash"]);
    CHECK([titles(menuActions(menu(text))) isEqualToString:@"Compress…,Add to New Archive…,Start Collecting,Checksums…"]);
    CHECK([titles(menu(text, FIMenuKindToolbarItemMenu)) hasPrefix:@"Compress…"]);

    set(@"extensions/save-presets", @[@"builtin-0|Zip for anyone", @"custom-1|A|B", @"custom-2|A|B"]);
    set(@"extensions/extract-presets", @"builtin-0|Unpack and tidy"); // QSettings form of a list with one item
    CHECK([titles(actions(text)) isEqualToString:@"Compress…,Compress With,Add to New Archive…,Start Collecting,Checksums…"]);
    CHECK([titles(actions(archive)) isEqualToString:@"Open in BitSquash,Extract…,Extract To,Extract With,Test Archives…,Checksums…"]);
    CHECK([titles([actions(archive) itemWithTitle:@"Extract With"].submenu) isEqualToString:@"Unpack and tidy"]);
    CHECK([titles([actions(archive) itemWithTitle:@"Extract To"].submenu) isEqualToString:@"This Folder,Desktop"]);

    // Groups of files compress into one archive; mixed selections only offer compress.
    CHECK([titles(actions(@[text[0], secondText])) isEqualToString:@"Compress…,Compress With,Add to New Archive…,Start Collecting,Checksums…"]);
    CHECK([titles(actions(@[archive[0], text[0]])) isEqualToString:@"Compress…,Compress With,Add to New Archive…,Start Collecting,Checksums…"]);
    CHECK([titles(actions(@[archive[0], secondArchive])) isEqualToString:@"Open in BitSquash,Extract…,Extract To,Extract With,Test Archives…,Checksums…"]);
    auto* groupLink = BSAppLink(@"compress", @[text[0], secondText], nil, nil);
    auto* components = [NSURLComponents componentsWithURL:groupLink resolvingAgainstBaseURL:NO];
    NSUInteger fileCount = 0;
    for (NSURLQueryItem* item in components.queryItems) if ([item.name isEqualToString:@"file"]) ++fileCount;
    CHECK(fileCount == 2);

    auto* compress = [actions(text) itemWithTitle:@"Compress With"].submenu;
    CHECK([titles(compress) isEqualToString:@"Zip for anyone,A|B,A|B"]);
    CHECK([[finder presetForItem:[compress itemAtIndex:2] kind:@"save"] isEqualToString:@"custom-2"]);
    // Finder may send a copy of the item without its tag.
    auto* copy = [[NSMenuItem alloc] initWithTitle:@"A|B" action:nil keyEquivalent:@""];
    CHECK([[finder presetForItem:copy kind:@"save"] isEqualToString:@"custom-1"]);
    copy.title = @"Removed";
    CHECK([finder presetForItem:copy kind:@"save"] == nil);

    set(@"preferences/prefs-finder/right-click-menu", @1);
    CHECK([titles(actions(archive)) isEqualToString:@"Open in BitSquash,Extract…,Extract To"]);
    CHECK([titles(actions(text)) isEqualToString:@"Compress…"]);
    set(@"preferences/prefs-finder/right-click-menu", @0);
    CHECK(menu(text).numberOfItems == 0);
    CHECK(menu(text, FIMenuKindToolbarItemMenu).numberOfItems > 0);
    set(@"preferences/prefs-finder/right-click-menu", nil);
}

void testSlides(NSURL* folder) {
    auto* input = [folder URLByAppendingPathComponent:@"slides"];
    auto* files = NSFileManager.defaultManager;
    [files createDirectoryAtURL:[input URLByAppendingPathComponent:@"a/b"] withIntermediateDirectories:YES attributes:nil error:nil];
    const auto write = [input](NSString* name, NSData* data) {
        [data writeToURL:[input URLByAppendingPathComponent:name] atomically:NO];
    };
    auto* bitmap = [[NSBitmapImageRep alloc] initWithBitmapDataPlanes:nil pixelsWide:4 pixelsHigh:4 bitsPerSample:8 samplesPerPixel:4
        hasAlpha:YES isPlanar:NO colorSpaceName:NSDeviceRGBColorSpace bytesPerRow:0 bitsPerPixel:0];
    write(@"a/b/dot.png", [bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}]);
    write(@"a/note.txt", [@"hello slide" dataUsingEncoding:NSUTF8StringEncoding]);
    write(@"big.txt", [NSMutableData dataWithLength:5000]);
    write(@"data.bin", [NSMutableData dataWithLength:5]);
    write(@"empty.txt", [NSData data]);
    auto* archive = [folder URLByAppendingPathComponent:@"slides.zip"];
    auto* zip = [[NSTask alloc] init];
    zip.executableURL = [NSURL fileURLWithPath:@"/usr/bin/zip"];
    zip.currentDirectoryURL = input;
    zip.arguments = @[@"-qr", archive.path, @"."];
    CHECK([zip launchAndReturnError:nil]);
    [zip waitUntilExit];

    auto* preview = [[BSQuickLook alloc] init];
    [preview view];
    preview.largestSlide = 4000;
    __block bool finished = false;
    [preview preparePreviewOfFileAtURL:archive completionHandler:^(NSError*) { finished = true; }];
    CHECK(waitFor(^{ return finished; }));
    CHECK([names(preview) isEqualToString:@"a,a/b,a/b/dot.png,a/note.txt,big.txt,data.bin,empty.txt"]);
    // The slides start by themselves, in folder order.
    CHECK(preview.playing);
    CHECK([preview.caption.stringValue isEqualToString:@"a/b/dot.png"] && [preview.counter.stringValue isEqualToString:@"1 of 3"]);
    CHECK(waitFor(^{ return static_cast<bool>(!preview.picture.hidden && preview.picture.image != nil); }));
    [preview nextSlide:nil];
    CHECK(!preview.playing);
    CHECK(waitFor(^{ return static_cast<bool>(!preview.textArea.hidden); }));
    CHECK([preview.text.string isEqualToString:@"hello slide"]);
    [preview nextSlide:nil];
    CHECK(!preview.notice.hidden && !preview.noticeIcon.hidden && !preview.noticeBadge.hidden);
    CHECK([preview.noticeText.stringValue hasPrefix:@"This file is too large to preview."]);
    [preview nextSlide:nil];
    CHECK([preview.caption.stringValue isEqualToString:@"a/b/dot.png"]);
    // Choosing a row shows that file.
    [preview.table selectRowIndexes:[NSIndexSet indexSetWithIndex:5] byExtendingSelection:NO];
    CHECK([preview.caption.stringValue isEqualToString:@"data.bin"] && preview.noticeBadge.hidden && !preview.noticeIcon.hidden);
    CHECK([preview.noticeText.stringValue isEqualToString:@"Unsupported format"]);
    [preview.table selectRowIndexes:[NSIndexSet indexSetWithIndex:6] byExtendingSelection:NO];
    CHECK([preview.noticeText.stringValue isEqualToString:@"This file is empty."]);
    [preview previousSlide:nil];
    CHECK([preview.caption.stringValue isEqualToString:@"big.txt"]);
}

void testQuickLook(NSURL* folder) {
    auto* input = [folder URLByAppendingPathComponent:@"in"];
    auto* files = NSFileManager.defaultManager;
    [files createDirectoryAtURL:[input URLByAppendingPathComponent:@"docs"] withIntermediateDirectories:YES attributes:nil error:nil];
    const auto write = [input](NSString* name, NSUInteger size) {
        [[NSMutableData dataWithLength:size] writeToURL:[input URLByAppendingPathComponent:name] atomically:NO];
    };
    write(@"a & b+c.txt", 30);
    write(@"item10.txt", 10);
    write(@"item9.txt", 20);
    write(@"docs/z.txt", 5);
    auto* zip = [[NSTask alloc] init];
    zip.executableURL = [NSURL fileURLWithPath:@"/usr/bin/zip"];
    zip.currentDirectoryURL = input;
    auto* archive = [folder URLByAppendingPathComponent:@"my photos.zip"];
    zip.arguments = @[@"-qr", archive.path, @"."];
    CHECK([zip launchAndReturnError:nil]);
    [zip waitUntilExit];

    set(@"links/key", @"secret");
    set(@"preferences/prefs-quick-look/ratio", @YES);
    set(@"preferences/prefs-quick-look/date-modified", @NO);
    auto* preview = [[BSQuickLook alloc] init];
    __block bool finished = false;
    __block NSError* problem = nil;
    [preview preparePreviewOfFileAtURL:archive completionHandler:^(NSError* error) { problem = error; finished = true; }];
    CHECK(waitFor(^{ return finished; }));
    if (problem) std::printf("%s\n", problem.localizedDescription.UTF8String);
    CHECK(problem == nil);
    __block NSURL* opened = nil;
    preview.openLink = ^(NSURL* link) { opened = link; };

    CHECK([preview.summary.stringValue hasPrefix:@"5 items, "]);
    CHECK([[[preview.table.tableColumns valueForKey:@"title"] componentsJoinedByString:@","] isEqualToString:@"Name,Size,Ratio,Folder"]);
    // Rows follow the folders and show the folder of each file in its own column.
    CHECK([names(preview) isEqualToString:@"docs,docs/z.txt,a & b+c.txt,item9.txt,item10.txt"]);
    const auto cell = [preview](NSInteger column, NSInteger row) {
        return static_cast<NSTableCellView*>([preview tableView:preview.table
            viewForTableColumn:preview.table.tableColumns[static_cast<NSUInteger>(column)] row:row]);
    };
    CHECK([cell(0, 1).textField.stringValue isEqualToString:@"z.txt"] && cell(0, 1).imageView.image != nil);
    CHECK([cell(3, 1).textField.stringValue isEqualToString:@"docs"] && cell(3, 2).textField.stringValue.length == 0);

    // Sorting moves the rows and keeps the same item selected.
    [preview.table selectRowIndexes:[NSIndexSet indexSetWithIndex:2] byExtendingSelection:NO];
    preview.table.sortDescriptors = @[[NSSortDescriptor sortDescriptorWithKey:@"size" ascending:YES]];
    CHECK([names(preview) isEqualToString:@"docs,docs/z.txt,item10.txt,item9.txt,a & b+c.txt"]);
    CHECK([preview.selectedPaths isEqualToArray:@[@"a & b+c.txt"]]);
    CHECK([preview.extract.title isEqualToString:@"Extract Selected"]);
    preview.table.sortDescriptors = @[[NSSortDescriptor sortDescriptorWithKey:@"path" ascending:NO]];
    CHECK([names(preview) isEqualToString:@"docs,docs/z.txt,item10.txt,item9.txt,a & b+c.txt"]);
    [preview toggleFolders:nil];
    CHECK([names(preview) isEqualToString:@"docs/z.txt,item10.txt,item9.txt,docs,a & b+c.txt"]);
    preview.table.sortDescriptors = @[[NSSortDescriptor sortDescriptorWithKey:@"folder" ascending:YES]];
    CHECK([names(preview) isEqualToString:@"a & b+c.txt,docs,item9.txt,item10.txt,docs/z.txt"]);
    [preview toggleFolders:nil];

    [preview extractItems:[preview.extract.menu itemWithTitle:@"Unpack and tidy"]];
    CHECK([opened.host isEqualToString:@"extract"]);
    CHECK([value(opened, @"preset") isEqualToString:@"builtin-0"]);
    CHECK([value(opened, @"item") isEqualToString:@"a & b+c.txt"]);
    CHECK([value(opened, @"key") isEqualToString:@"secret"]);
    CHECK([[NSURL URLWithString:value(opened, @"file")].path isEqualToString:archive.path]);
    [preview.table deselectAll:nil];
    CHECK([preview.extract.title isEqualToString:@"Extract All"]);
    [preview extractItems:[preview.extract.menu itemWithTitle:@"To Desktop"]];
    CHECK([value(opened, @"to") isEqualToString:@"desktop"] && value(opened, @"item").length == 0);
    [preview openArchive:nil];
    CHECK([opened.host isEqualToString:@"open"]);

    auto* window = [[NSWindow alloc] initWithContentRect:preview.view.bounds styleMask:NSWindowStyleMaskTitled
                                                 backing:NSBackingStoreBuffered defer:NO];
    window.releasedWhenClosed = NO;
    window.appearance = [NSAppearance appearanceNamed:NSAppearanceNameAqua];
    window.contentView = preview.view;
    [preview.view layoutSubtreeIfNeeded];
    CHECK(preview.summary.frame.size.width > 100 && preview.extract.frame.size.width > 50);
    auto* image = [preview.view bitmapImageRepForCachingDisplayInRect:preview.view.bounds];
    [preview.view cacheDisplayInRect:preview.view.bounds toBitmapImageRep:image];
    if (const char* target = getenv("BITSQUASH_PREVIEW_IMAGE")) {
        [[image representationUsingType:NSBitmapImageFileTypePNG properties:@{}] writeToFile:@(target) atomically:YES];
    }

    // A damaged archive reports an error instead of an empty list.
    auto* damaged = [folder URLByAppendingPathComponent:@"bad.zip"];
    [[NSMutableData dataWithLength:100] writeToURL:damaged atomically:NO];
    finished = false;
    [[[BSQuickLook alloc] init] preparePreviewOfFileAtURL:damaged completionHandler:^(NSError* error) { problem = error; finished = true; }];
    CHECK(waitFor(^{ return finished; }));
    CHECK(problem != nil);
}

} // namespace

int main() {
    @autoreleasepool {
        [NSApplication sharedApplication];
        const auto clear = [] {
            auto* keys = CFBridgingRelease(CFPreferencesCopyKeyList(bs::sharedSettingsDomain, kCFPreferencesCurrentUser, kCFPreferencesAnyHost));
            for (NSString* key in keys) set(key, nil);
            for (NSString* key in @[@"foldersOnTop", @"textSize"]) [NSUserDefaults.standardUserDefaults removeObjectForKey:key];
        };
        clear();
        auto* folder = [NSURL fileURLWithPath:[NSTemporaryDirectory() stringByAppendingPathComponent:NSUUID.UUID.UUIDString] isDirectory:YES];
        testFinderMenu();
        testQuickLook(folder);
        testSlides(folder);
        [NSFileManager.defaultManager removeItemAtURL:folder error:nil];
        clear();
        std::printf(failures ? "%d checks failed\n" : "All extension checks passed\n", failures);
        return failures ? 1 : 0;
    }
}
