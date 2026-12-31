#include "help_quick_look.h"

#import "../extensions/macos/QuickLook.mm"

#include "engine/ArchiveReader.h"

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
    // This tool has no helper beside it, so it reads the first slide itself.
    preview.playing = NO;
    ++preview.slideRequest;
    const auto opened = bs::ArchiveReader::open(archive);
    if (opened && preview.shownPath) {
        const auto bytes = opened.value().readEntry(preview.shownPath.UTF8String, preview.largestSlide);
        if (bytes) {
            auto* data = [NSData dataWithBytes:bytes.value().data() length:bytes.value().size()];
            auto* image = [[NSImage alloc] initWithData:data];
            [preview showImage:image text:image ? nil : slideText(data)];
        }
    }
    auto* window = [[NSWindow alloc] initWithContentRect:NSMakeRect(0, 0, 760, 560) styleMask:NSWindowStyleMaskTitled
                                                 backing:NSBackingStoreBuffered defer:NO];
    window.releasedWhenClosed = NO;
    window.contentView = view;
    [window setContentSize:NSMakeSize(760, 560)];
    [window layoutIfNeeded];
    [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.3]];
    auto* bitmap = [view bitmapImageRepForCachingDisplayInRect:view.bounds];
    [view cacheDisplayInRect:view.bounds toBitmapImageRep:bitmap];
    auto* data = [bitmap representationUsingType:NSBitmapImageFileTypePNG properties:@{}];
    [window close];
    return QImage::fromData(static_cast<const uchar*>(data.bytes), static_cast<int>(data.length), "PNG");
}
