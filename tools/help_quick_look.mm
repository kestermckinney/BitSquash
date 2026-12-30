#include "help_quick_look.h"

#import "../extensions/macos/QuickLook.mm"

#include <QImage>

QImage quickLookPicture(const std::string& archive, const std::vector<bs::ArchiveEntry>& entries) {
    auto* list = [NSMutableArray<NSDictionary*> array];
    unsigned long long total = 0;
    for (const auto& entry : entries) {
        total += entry.size;
        [list addObject:@{@"path": @(entry.path.c_str()), @"modified": @(entry.modified), @"size": @(entry.size),
                          @"packedSize": @(entry.compressedSize), @"directory": @(entry.isDirectory)}];
    }
    auto* preview = [[BSQuickLook alloc] init];
    preview.file = [NSURL fileURLWithPath:@(archive.c_str())];
    auto* view = preview.view;
    [preview showListing:@{@"entries": list, @"totalCount": @(list.count), @"totalSize": @(total)}];
    auto* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 760, 330) styleMask:NSWindowStyleMaskTitled
                                                 backing:NSBackingStoreBuffered defer:NO];
    window.releasedWhenClosed = NO;
    window.contentView = view;
    [window setContentSize:NSMakeSize(760, 330)];
    [window layoutIfNeeded];
    [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.3]];
    auto* bitmap = [view bitmapImageRepForCachingDisplayInRect:view.bounds];
    [view cacheDisplayInRect:view.bounds toBitmapImageRep:bitmap];
    auto* data = [bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    [window close];
    return QImage::fromData(static_cast<const uchar*>(data.bytes), static_cast<int>(data.length), "PNG");
}
