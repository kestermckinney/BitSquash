#import "OpenInBitSquash.h"

#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>

@interface BSShare : NSObject <NSExtensionRequestHandling>
@end

@implementation BSShare
- (void)beginRequestWithExtensionContext:(NSExtensionContext*)context {
    auto* requests = [NSMutableArray<NSItemProvider*> array];
    for (NSExtensionItem* item in context.inputItems) {
        for (NSItemProvider* provider in item.attachments) {
            if ([provider hasItemConformingToTypeIdentifier:UTTypeFileURL.identifier]) [requests addObject:provider];
        }
    }
    if (requests.count == 0) {
        [context cancelRequestWithError:[NSError errorWithDomain:@"org.bitsquash.BitSquash.Share" code:1
            userInfo:@{NSLocalizedDescriptionKey:@"Choose local files to compress."}]];
        return;
    }
    auto* files = [NSMutableArray<NSURL*> array];
    dispatch_group_t group = dispatch_group_create();
    for (NSItemProvider* provider in requests) {
        dispatch_group_enter(group);
        [provider loadObjectOfClass:NSURL.class completionHandler:^(id<NSItemProviderReading> item, NSError*) {
            if ([item isKindOfClass:NSURL.class] && [(NSURL*)item isFileURL]) {
                @synchronized (files) { [files addObject:(NSURL*)item]; }
            }
            dispatch_group_leave(group);
        }];
    }
    dispatch_group_notify(group, dispatch_get_main_queue(), ^{
        if (files.count > 0) BSOpenInApp(@"compress", files);
        [context completeRequestReturningItems:nil completionHandler:nil];
    });
}
@end

