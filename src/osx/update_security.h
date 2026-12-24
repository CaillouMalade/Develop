/* SPDX-License-Identifier: GPL-3.0-or-later */
#pragma once

#include <Security/Security.h>
#include <sys/xattr.h>
#include <string.h>

// The authenticated DMG establishes trust. Pin its sealed code directory across
// the confirmation dialog, process exit and atomic exchange, including ad hoc builds.
static inline bool dt_mac_update_identity(const char *path, const char *version,
                                          unsigned char digest[20])
{
  CFURLRef url = CFURLCreateFromFileSystemRepresentation(NULL, (const UInt8 *)path,
                                                        strlen(path), true);
  SecStaticCodeRef code = NULL;
  CFDictionaryRef info = NULL;
  bool ok = false;
  if(url && getxattr(path, "com.apple.quarantine", NULL, 0, 0, XATTR_NOFOLLOW) > 0
     && SecStaticCodeCreateWithPath(url, kSecCSDefaultFlags, &code) == errSecSuccess
     && SecStaticCodeCheckValidity(code, kSecCSStrictValidate | kSecCSCheckNestedCode, NULL)
          == errSecSuccess
     && SecCodeCopySigningInformation(code, kSecCSSigningInformation, &info) == errSecSuccess)
  {
    CFDataRef hash = CFDictionaryGetValue(info, kSecCodeInfoUnique);
    CFDictionaryRef plist = CFDictionaryGetValue(info, kSecCodeInfoPList);
    CFStringRef expected = CFStringCreateWithCString(NULL, version, kCFStringEncodingUTF8);
    CFStringRef actual = plist && CFGetTypeID(plist) == CFDictionaryGetTypeID()
      ? CFDictionaryGetValue(plist, CFSTR("CFBundleShortVersionString")) : NULL;
    CFStringRef ident = CFDictionaryGetValue(info, kSecCodeInfoIdentifier);
    ok = hash && CFGetTypeID(hash) == CFDataGetTypeID() && CFDataGetLength(hash) == 20
      && ident && CFEqual(ident, CFSTR("com.cailloumalade.develop"))
      && actual && expected && CFEqual(expected, actual);
    if(ok) memcpy(digest, CFDataGetBytePtr(hash), 20);
    if(expected) CFRelease(expected);
  }
  if(info) CFRelease(info);
  if(code) CFRelease(code);
  if(url) CFRelease(url);
  return ok;
}
