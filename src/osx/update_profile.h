// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#import <AppKit/AppKit.h>
#include <sys/stat.h>
#include <unistd.h>

static BOOL dt_update_rehearsal(NSDictionary *info)
{
  return [info[@"DevelopUpdateRehearsal"] isEqual:@YES];
}

// Reserved for disposable update rehearsals. The profile lives beside both
// versions, outside the atomic exchange. Never replay argv or copy the environment.
static BOOL dt_update_profile(NSString *bundle, NSWorkspaceOpenConfiguration *launch,
                              int argc, const char **argv, BOOL rehearsal)
{
  NSString *root = bundle.stringByDeletingLastPathComponent;
  const char *requested = getenv("DEVELOP_UPDATE_PROFILE");
  // Foundation may abbreviate /private/tmp to /tmp when resolving the helper.
  if([root hasPrefix:@"/tmp/develop-restart."]) root = [@"/private" stringByAppendingString:root];
  // The signed rehearsal marker travels with the app even when Launch Services
  // moves it and drops both the launch arguments and environment.
  if(!rehearsal) return !requested && ![root hasPrefix:@"/private/tmp/develop-restart."];
  if(!requested || strcmp(requested, root.fileSystemRepresentation)
     || ![bundle.lastPathComponent isEqualToString:@"Develop.app"]
     || [root rangeOfString:@"^/private/tmp/develop-restart[.][A-Za-z0-9]{8}\\z"
                    options:NSRegularExpressionSearch].location == NSNotFound) return NO;

  NSFileManager *fm = NSFileManager.defaultManager;
  for(NSString *dir in @[@"", @"home", @"config", @"cache", @"data", @"tmp"])
  {
    NSString *path = dir.length ? [root stringByAppendingPathComponent:dir] : root;
    struct stat st;
    if(lstat(path.fileSystemRepresentation, &st) || !S_ISDIR(st.st_mode)
       || st.st_uid != geteuid() || (st.st_mode & 077)) return NO;
    if(!dir.length) continue;
    __block BOOL failed = NO;
    NSDirectoryEnumerator *entries = [fm enumeratorAtURL:[NSURL fileURLWithPath:path]
      includingPropertiesForKeys:nil options:0 errorHandler:^BOOL(NSURL *url, NSError *error) {
        failed = YES;
        return NO;
      }];
    if(!entries) return NO;
    for(NSURL *entry in entries)
      if(lstat(entry.fileSystemRepresentation, &st) || st.st_uid != geteuid()
         || (!S_ISDIR(st.st_mode) && !(S_ISREG(st.st_mode) && st.st_nlink == 1))) return NO;
    if(failed) return NO;
  }

  NSString *config = [root stringByAppendingPathComponent:@"config"];
  NSString *cache = [root stringByAppendingPathComponent:@"cache"];
  NSString *tmp = [root stringByAppendingPathComponent:@"tmp"];
  NSArray *args = @[@"--configdir", config, @"--cachedir", cache, @"--tmpdir", tmp,
                    @"--library", [config stringByAppendingPathComponent:@"library.db"], @"--disable-opencl"];
  NSDictionary *env = @{@"DEVELOP_UPDATE_PROFILE":root, @"HOME":[root stringByAppendingPathComponent:@"home"],
                         @"XDG_CONFIG_HOME":config, @"XDG_CACHE_HOME":cache, @"TMPDIR":tmp,
                         @"XDG_DATA_HOME":[root stringByAppendingPathComponent:@"data"],
                         @"GSETTINGS_BACKEND":@"memory"};
  if(launch)
  {
    NSMutableDictionary *values = [NSMutableDictionary dictionaryWithDictionary:env];
    NSString *nonce = launch.environment[@"DEVELOP_UPDATE_LAUNCH"];
    if(nonce) values[@"DEVELOP_UPDATE_LAUNCH"] = nonce;
    launch.environment = values;
    launch.arguments = args;
    launch.allowsRunningApplicationSubstitution = NO;
    return YES;
  }

  // Launch Services may ignore arguments or environment. Stop before AppKit
  // startup instead of opening the default profile. This also covers rollback.
  if(argc != (int)args.count + 1) return NO;
  for(int i = 1; i < argc; i++)
    if(strcmp(argv[i], [args[i-1] UTF8String])) return NO;
  for(NSString *key in env)
  {
    const char *value = getenv(key.UTF8String);
    if(!value || strcmp(value, [env[key] UTF8String])) return NO;
  }
  return YES;
}
