#pragma once

#include <CoreFoundation/CoreFoundation.h>

// Tests use their own domain so they never read or change the user's settings.
#ifndef BITSQUASH_SETTINGS_DOMAIN
#define BITSQUASH_SETTINGS_DOMAIN "com.bitsquash.BitSquash"
#endif

namespace bs {

// Preferences domain that QSettings uses for the organization and application name "BitSquash".
// It differs from the bundle identifier.
inline const CFStringRef sharedSettingsDomain = CFSTR(BITSQUASH_SETTINGS_DOMAIN);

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
