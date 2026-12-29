#pragma once

#include <CoreFoundation/CoreFoundation.h>

namespace bs {

// Preferences domain that QSettings uses for the organization and application name "BitSquash".
// It differs from the bundle identifier.
inline const CFStringRef sharedSettingsDomain = CFSTR("com.bitsquash.BitSquash");

// Reads an app setting without Qt. QSettings stores "group/name" as the flat key "group.name".
// The caller releases the result.
inline CFPropertyListRef copySharedSetting(CFStringRef key, CFStringRef domain = sharedSettingsDomain) {
    auto* stored = CFStringCreateMutableCopy(kCFAllocatorDefault, 0, key);
    CFStringFindAndReplace(stored, CFSTR("/"), CFSTR("."), CFRangeMake(0, CFStringGetLength(stored)), 0);
    CFPreferencesAppSynchronize(domain);
    const auto value = CFPreferencesCopyAppValue(stored, domain);
    CFRelease(stored);
    return value;
}

} // namespace bs
