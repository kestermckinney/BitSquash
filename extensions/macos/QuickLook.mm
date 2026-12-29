#import "OpenInBitSquash.h"

#import <QuickLookUI/QuickLookUI.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#import <CoreFoundation/CoreFoundation.h>

namespace {

NSString* escape(NSString* source) {
    auto* escaped = [source stringByReplacingOccurrencesOfString:@"&" withString:@"&amp;"];
    escaped = [escaped stringByReplacingOccurrencesOfString:@"<" withString:@"&lt;"];
    return [escaped stringByReplacingOccurrencesOfString:@">" withString:@"&gt;"];
}

NSError* previewError(NSString* message) {
    return [NSError errorWithDomain:@"org.bitsquash.BitSquash.QuickLook" code:1
                           userInfo:@{NSLocalizedDescriptionKey:message}];
}

NSData* preview(NSURL* file, NSError** error) {
    NSURL* tool = [BSContainingApp() URLByAppendingPathComponent:@"Contents/Helpers/bitsquash-preview"];
    if (!tool) {
        if (error) *error = previewError(@"The BitSquash preview helper is unavailable.");
        return nil;
    }
    auto* process = [[NSTask alloc] init];
    process.executableURL = tool;
    auto* settings = CFPreferencesCopyAppValue(CFSTR("preferences/prefs-quick-look"), CFSTR("org.bitsquash.BitSquash"));
    NSDictionary* preferences = settings && CFGetTypeID(settings) == CFDictionaryGetTypeID()
        ? (__bridge NSDictionary*)settings : @{};
    auto flag = ^BOOL(NSString* key, BOOL fallback) {
        id value = preferences[key];
        return [value respondsToSelector:@selector(boolValue)] ? [value boolValue] : fallback;
    };
    const auto tarLimit = flag(@"skip-tar-files-over", YES)
        ? MAX(1, [preferences[@"size-in-mb"] respondsToSelector:@selector(unsignedLongLongValue)]
            ? [preferences[@"size-in-mb"] unsignedLongLongValue] : 500) * 1024 * 1024 : 0;
    process.arguments = @[file.pathExtension, flag(@"show-hidden-files", NO) ? @"1" : @"0",
                          [NSString stringWithFormat:@"%llu", tarLimit]];
    if (settings) CFRelease(settings);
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
    while (bytes.length <= 4 * 1024 * 1024) {
        auto* data = [handle readDataOfLength:65536];
        if (data.length == 0) break;
        [bytes appendData:data];
    }
    if (bytes.length > 4 * 1024 * 1024 && process.running) [process terminate];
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

    id object = [NSJSONSerialization JSONObjectWithData:bytes options:0 error:error];
    if (![object isKindOfClass:NSDictionary.class]) return nil;
    NSDictionary* payload = object;
    NSArray* entries = payload[@"entries"];
    if (![entries isKindOfClass:NSArray.class]) return nil;
    auto enabled = ^BOOL(NSString* key, BOOL fallback) {
        id value = preferences[key];
        return [value respondsToSelector:@selector(boolValue)] ? [value boolValue] : fallback;
    };
    const BOOL showDate = enabled(@"date-modified", YES);
    const BOOL showSize = enabled(@"size", YES);
    const BOOL showPacked = enabled(@"packed-size", NO);
    const BOOL showRatio = enabled(@"ratio", NO);
    const BOOL showKind = enabled(@"kind", NO);
    const BOOL showAttributes = enabled(@"attributes", NO);
    NSMutableString* styles = [NSMutableString stringWithString:
        @"body{font:14px -apple-system;margin:24px}table{width:100%;border-collapse:collapse}"
         "th{text-align:left}td,th{padding:7px 10px;border-bottom:1px solid #8885}"];
    if (!showDate) [styles appendString:@".date{display:none}"];
    if (!showSize) [styles appendString:@".size{display:none}"];
    if (!showPacked) [styles appendString:@".packed{display:none}"];
    if (!showRatio) [styles appendString:@".ratio{display:none}"];
    if (!showKind) [styles appendString:@".kind{display:none}"];
    if (!showAttributes) [styles appendString:@".attributes{display:none}"];
    auto* html = [NSMutableString stringWithFormat:
        @"<!doctype html><html><head><meta charset=utf-8><meta name=color-scheme content='light dark'><style>%@</style></head><body>", styles];
    if (settings) CFRelease(settings);
    auto* sizes = [[NSByteCountFormatter alloc] init];
    auto* dates = [[NSDateFormatter alloc] init];
    dates.dateStyle = NSDateFormatterShortStyle;
    dates.timeStyle = NSDateFormatterShortStyle;
    const auto totalCount = [payload[@"totalCount"] unsignedIntegerValue];
    const auto* totalSize = [sizes stringFromByteCount:[payload[@"totalSize"] longLongValue]];
    [html appendFormat:@"<h2>%@</h2><p>%lu items · %@</p><table><thead><tr><th>Name</th><th class='size'>Size</th><th class='date'>Modified</th><th class='packed'>Packed size</th><th class='ratio'>Ratio</th><th class='kind'>Kind</th><th class='attributes'>Attributes</th></tr></thead><tbody>",
                       escape(file.lastPathComponent), totalCount, totalSize];
    auto* ordered = [entries sortedArrayUsingComparator:^NSComparisonResult(NSDictionary* left, NSDictionary* right) {
        const bool leftIsDirectory = [left[@"directory"] boolValue];
        const bool rightIsDirectory = [right[@"directory"] boolValue];
        if (leftIsDirectory != rightIsDirectory) return leftIsDirectory ? NSOrderedAscending : NSOrderedDescending;
        return [left[@"path"] localizedStandardCompare:right[@"path"]];
    }];
    for (NSDictionary* item in ordered) {
        NSString* name = item[@"path"];
        const auto timestamp = [item[@"modified"] doubleValue];
        NSString* modified = timestamp > 0 ? [dates stringFromDate:[NSDate dateWithTimeIntervalSince1970:timestamp]] : @"";
        NSString* size = [item[@"directory"] boolValue] ? @"—" : [sizes stringFromByteCount:[item[@"size"] longLongValue]];
        NSString* kind = [item[@"directory"] boolValue] ? @"Folder" : @"File";
        long long packedBytes = [item[@"packedSize"] longLongValue];
        NSString* packed = [item[@"directory"] boolValue] ? @"—" : [sizes stringFromByteCount:packedBytes];
        double ratioValue = [item[@"size"] doubleValue] > 0
            ? 100.0 * packedBytes / [item[@"size"] doubleValue] : 0;
        NSString* ratio = [NSString stringWithFormat:@"%.0f%%", ratioValue];
        NSString* attributes = item[@"attributes"] ?: @"";
        [html appendFormat:@"<tr><td>%@</td><td class='size'>%@</td><td class='date'>%@</td><td class='packed'>%@</td><td class='ratio'>%@</td><td class='kind'>%@</td><td class='attributes'>%@</td></tr>",
            escape(name ? name : @""), escape(size), escape(modified ? modified : @""), escape(packed), escape(ratio), kind, escape(attributes)];
    }
    [html appendString:@"</tbody></table>"];
    if (totalCount > entries.count) [html appendString:@"<p>Showing the first 500 items.</p>"];
    [html appendString:@"</body></html>"];
    return [html dataUsingEncoding:NSUTF8StringEncoding];
}

} // namespace

@interface BSQuickLook : QLPreviewProvider <QLPreviewingController>
@end

@implementation BSQuickLook
- (void)providePreviewForFileRequest:(QLFilePreviewRequest*)request
                  completionHandler:(void (^)(QLPreviewReply*, NSError*))handler {
    NSURL* file = request.fileURL;
    auto* reply = [[QLPreviewReply alloc] initWithDataOfContentType:UTTypeHTML
        contentSize:CGSizeMake(760, 520) dataCreationBlock:^NSData*(QLPreviewReply*, NSError** error) {
            return preview(file, error);
        }];
    handler(reply, nil);
}
@end

