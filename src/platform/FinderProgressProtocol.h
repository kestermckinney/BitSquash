#pragma once

#import <Foundation/Foundation.h>
#import <CommonCrypto/CommonDigest.h>

namespace bs {

inline NSString* const finderSettingsNotification = @"org.bitsquash.BitSquash.FinderSettings";
inline NSString* const finderProgressNotification = @"org.bitsquash.BitSquash.FinderProgress";

inline NSString* finderFileIdentifier(NSString* path) {
    const auto bytes = [path.stringByStandardizingPath dataUsingEncoding:NSUTF8StringEncoding];
    unsigned char digest[CC_SHA256_DIGEST_LENGTH];
    CC_SHA256(bytes.bytes, static_cast<CC_LONG>(bytes.length), digest);
    auto* identifier = [NSMutableString stringWithCapacity:2 * sizeof(digest)];
    for (const auto byte : digest) [identifier appendFormat:@"%02x", static_cast<unsigned>(byte)];
    return identifier;
}

} // namespace bs
