/* SPDX-License-Identifier: GPL-3.0-or-later */
// Run only in a fresh disposable directory containing the old Develop.app and
// a verified, quarantined stage/Develop.app. No application is opened.
#define DEVELOP_UPDATE_TEST
#import "../osx/update.m"
#include <assert.h>

int main(int argc, char **argv)
{
  @autoreleasepool {
    assert(argc == 2);
    NSString *root = @"Develop.app", *stage = @"stage";
    NSString *payload = @"stage/Develop.app";
    struct stat old, candidate;
    assert(!lstat(root.fileSystemRepresentation, &old));
    assert(!lstat(payload.fileSystemRepresentation, &candidate));
    unsigned char hash[20];
    assert(dt_mac_update_identity(payload.fileSystemRepresentation, argv[1], hash));
    NSData *pin = [NSData dataWithBytes:hash length:sizeof(hash)];
    BOOL (^idle)(void) = ^BOOL { return NO; };
    Launch unexpected = ^Result(NSString *path) { abort(); };
    hash[0] ^= 1;
    NSData *wrong = [NSData dataWithBytes:hash length:sizeof(hash)];
    assert(installUpdate(root, stage, argv[1], wrong, unexpected, idle) == Invalid);
    assert(installUpdate(root, stage, "invalid", pin, unexpected, idle) == Invalid);
    assert(installUpdate(root, stage, argv[1], pin, unexpected, ^BOOL { return YES; }) == Busy);
    for(NSNumber *response in @[@(Denied), @(EarlyExit), @(Unconfirmed), @(Ready)])
    {
      __block int calls = 0;
      Result outcome = installUpdate(root, stage, argv[1], pin, ^Result(NSString *path) {
        calls++;
        assert(sameDirectory(path, &candidate) && sameDirectory(payload, &old));
        assert(getxattr(path.fileSystemRepresentation, "com.apple.quarantine", NULL, 0, 0, 0) > 0);
        return (Result)response.intValue;
      }, idle);
      assert(calls == 1 && outcome == response.intValue);
      if(outcome == Ready || outcome == Unconfirmed)
      {
        assert(sameDirectory(root, &candidate) && sameDirectory(payload, &old));
        assert(!renamex_np(root.fileSystemRepresentation, payload.fileSystemRepresentation, RENAME_SWAP));
      }
      assert(sameDirectory(root, &old) && sameDirectory(payload, &candidate));
      assert(getxattr(payload.fileSystemRepresentation, "com.apple.quarantine", NULL, 0, 0, 0) > 0);
    }
    puts("PASS pin/version mismatch, busy, denial, early exit, unconfirmed, ready, restoration and quarantine");
  }
  return 0;
}
