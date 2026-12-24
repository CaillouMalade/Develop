// SPDX-License-Identifier: GPL-3.0-or-later
// Synthetic launch configuration only. No application opens.
#import "../osx/update_profile.h"
#include <assert.h>

int main(void)
{
  @autoreleasepool {
    char pattern[] = "/private/tmp/develop-restart.XXXXXXXX";
    assert(mkdtemp(pattern));
    NSString *root = @(pattern);
    NSString *app = [root stringByAppendingPathComponent:@"Develop.app"];
    NSWorkspaceOpenConfiguration *config = NSWorkspaceOpenConfiguration.configuration;
    config.environment = @{@"DEVELOP_UPDATE_LAUNCH":@"nonce", @"EXTRA":@"ignored"};
    unsetenv("DEVELOP_UPDATE_PROFILE");
    assert(dt_update_profile(@"/ordinary/Develop.app", config, 0, NULL, NO));
    assert(!dt_update_rehearsal(@{}));
    assert(dt_update_rehearsal(@{@"DevelopUpdateRehearsal":@YES}));
    const char *plain[] = {"darktable"};
    assert(dt_update_profile(@"/ordinary/Develop.app", nil, 1, plain, NO));
    assert(!dt_update_profile(@"/relocated/Develop.app", nil, 1, plain, YES));
    assert(!dt_update_profile(@"/relocated/Develop.app", config, 0, NULL, YES));
    assert(!dt_update_profile(app, config, 0, NULL, NO));
    assert(!config.arguments.count && config.environment.count == 2);
    assert(!dt_update_profile(app, config, 0, NULL, YES));
    setenv("DEVELOP_UPDATE_PROFILE", pattern, 1);
    assert(!dt_update_profile(app, config, 0, NULL, YES));
    for(NSString *dir in @[@"home", @"config", @"cache", @"data", @"tmp"])
      assert(!mkdir([root stringByAppendingPathComponent:dir].fileSystemRepresentation, 0700));
    assert(!dt_update_profile(@"/ordinary/Develop.app", config, 0, NULL, YES));
    assert(!dt_update_profile(app, config, 0, NULL, NO));
    assert(dt_update_profile(app, config, 0, NULL, YES));
    assert(dt_update_profile(app.stringByResolvingSymlinksInPath, config, 0, NULL, YES));
    assert(config.promptsUserIfNeeded && !config.createsNewApplicationInstance
           && !config.allowsRunningApplicationSubstitution);
    assert([config.environment[@"DEVELOP_UPDATE_LAUNCH"] isEqualToString:@"nonce"]);
    assert(config.arguments.count == 9 && config.environment.count == 8);
    assert(![config.arguments containsObject:@"--datadir"] && ![config.arguments containsObject:@"--moduledir"]);
    const char *args[11] = {"darktable"};
    for(int i = 0; i < 9; i++) args[i+1] = [config.arguments[i] UTF8String];
    for(NSString *key in config.environment) setenv(key.UTF8String, [config.environment[key] UTF8String], 1);
    assert(dt_update_profile(app, nil, 10, args, YES));
    assert(!dt_update_profile(app, nil, 1, args, YES));
    assert(!strcmp(args[9], "--disable-opencl"));
    assert(!dt_update_profile(app, nil, 9, args, YES));
    args[9] = "--conf";
    assert(!dt_update_profile(app, nil, 10, args, YES));
    args[9] = "--disable-opencl";
    args[10] = "--conf";
    assert(!dt_update_profile(app, nil, 11, args, YES));
    args[8] = "/outside/library.db";
    assert(!dt_update_profile(app, nil, 10, args, YES));
    args[8] = [config.arguments[7] UTF8String];
    unsetenv("XDG_DATA_HOME");
    assert(!dt_update_profile(app, nil, 10, args, YES));
    setenv("XDG_DATA_HOME", [config.environment[@"XDG_DATA_HOME"] UTF8String], 1);
    NSString *cache = [root stringByAppendingPathComponent:@"cache"];
    assert(!chmod(cache.fileSystemRepresentation, 0755));
    assert(!dt_update_profile(app, config, 0, NULL, YES));
    assert(!chmod(cache.fileSystemRepresentation, 0700));
    assert(!symlink("missing", args[8]));
    assert(!dt_update_profile(app, config, 0, NULL, YES));
    assert(!dt_update_profile(app, nil, 10, args, YES));
    puts("PASS relocation, OpenCL exclusion, normal launch, fixed profile, missing paths, argument injection, permissions, symlink rejection");
  }
}
