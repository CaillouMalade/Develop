/* SPDX-License-Identifier: GPL-3.0-or-later */
#ifndef _DARWIN_C_SOURCE
#define _DARWIN_C_SOURCE
#endif
#import <AppKit/AppKit.h>
#import "update_security.h"
#import "update_profile.h"
#include <notify.h>
#include <mach-o/dyld.h>
#include <signal.h>
#include <sys/stat.h>
#include <unistd.h>

typedef enum { Ready, Denied, EarlyExit, Unconfirmed, Busy, Invalid, RestoreFailed } Result;
typedef Result (^Launch)(NSString *);

static BOOL running(void)
{
  for(NSRunningApplication *app in [NSRunningApplication runningApplicationsWithBundleIdentifier:
                                    @"com.cailloumalade.develop"])
    if(app.processIdentifier != getpid() && !app.terminated) return YES;
  return NO;
}

static Result launchEditor(NSString *path)
{
  NSString *nonce = NSUUID.UUID.UUIDString;
  NSWorkspaceOpenConfiguration *config = NSWorkspaceOpenConfiguration.configuration;
  config.promptsUserIfNeeded = YES;
  config.createsNewApplicationInstance = NO;
  config.environment = @{ @"DEVELOP_UPDATE_LAUNCH": nonce };
  // Read the replacement, not the cached main bundle of the old helper.
  NSString *plist = [path stringByAppendingPathComponent:@"Contents/Info.plist"];
  NSDictionary *info = [NSDictionary dictionaryWithContentsOfURL:[NSURL fileURLWithPath:plist] error:NULL];
  if(!info || !dt_update_profile(path, config, 0, NULL, dt_update_rehearsal(info))) return Denied;
  NSString *topic = [@"com.cailloumalade.develop.ready." stringByAppendingString:nonce];
  __block NSRunningApplication *editor = nil;
  __block BOOL replied = NO, ready = NO;
  int token;
  if(notify_register_dispatch(topic.UTF8String, &token, dispatch_get_main_queue(),
                             ^(int t) { (void)t; ready = YES; }) != NOTIFY_STATUS_OK)
    return Denied;

  [NSWorkspace.sharedWorkspace openApplicationAtURL:[NSURL fileURLWithPath:path]
                                     configuration:config
                                 completionHandler:^(NSRunningApplication *app, NSError *error) {
    dispatch_async(dispatch_get_main_queue(), ^{
      if(error) NSLog(@"Develop update launch failed (%@ %ld)", error.domain, (long)error.code);
      editor = app;
      replied = YES;
    });
  }];

  // Neither a pending system prompt nor a slow startup authorizes a live rollback.
  Result result = Unconfirmed;
  NSTimeInterval deadline = NSProcessInfo.processInfo.systemUptime + 120;
  NSTimeInterval stable = 0;
  while(NSProcessInfo.processInfo.systemUptime < deadline)
  {
    @autoreleasepool {
      [NSRunLoop.currentRunLoop runUntilDate:[NSDate dateWithTimeIntervalSinceNow:0.1]];
      if(!replied) continue;
      if(!editor) { result = Denied; break; }
      if(![editor.bundleURL.path.stringByResolvingSymlinksInPath isEqualToString:path]) break;
      if(editor.terminated) { result = EarlyExit; break; }
      if(ready && editor.finishedLaunching)
      {
        NSTimeInterval now = NSProcessInfo.processInfo.systemUptime;
        if(!stable) stable = now;
        if(now - stable >= 5) { result = Ready; break; }
      }
    }
  }
  notify_cancel(token);
  return result;
}

static BOOL sameDirectory(NSString *path, const struct stat *original)
{
  struct stat st;
  return !lstat(path.fileSystemRepresentation, &st) && S_ISDIR(st.st_mode)
    && st.st_dev == original->st_dev && st.st_ino == original->st_ino;
}

static Result installUpdate(NSString *root, NSString *stage, const char *version,
                            NSData *pin, Launch launch, BOOL (^busy)(void))
{
  NSString *next = [stage stringByAppendingPathComponent:@"Develop.app"];
  const char *a = root.fileSystemRepresentation, *b = next.fileSystemRepresentation;
  struct stat old, candidate, directory;
  unsigned char digest[20];
  if(pin.length != sizeof(digest) || lstat(a, &old) || !S_ISDIR(old.st_mode)
     || lstat(stage.fileSystemRepresentation, &directory) || !S_ISDIR(directory.st_mode)
     || directory.st_uid != geteuid() || (directory.st_mode & 077)
     || lstat(b, &candidate) || !S_ISDIR(candidate.st_mode)
     || !dt_mac_update_identity(b, version, digest) || memcmp(digest, pin.bytes, sizeof(digest)))
    return Invalid;
  if(busy()) return Busy;
  if(!sameDirectory(root, &old) || !sameDirectory(next, &candidate)
     || renamex_np(a, b, RENAME_SWAP)) return Invalid;

  Result result = Denied;
  if(sameDirectory(root, &candidate) && sameDirectory(next, &old)
     && dt_mac_update_identity(a, version, digest) && !memcmp(digest, pin.bytes, sizeof(digest)))
    result = launch(root);
  if(result != Denied && result != EarlyExit) return result;
  if(busy()) return Unconfirmed;
  if(!sameDirectory(root, &candidate) || !sameDirectory(next, &old)
     || renamex_np(a, b, RENAME_SWAP) || !sameDirectory(root, &old)) return RestoreFailed;
  return result;
}

#ifndef DEVELOP_UPDATE_TEST
int main(int argc, const char **argv)
{
  @autoreleasepool {
    if(argc != 5) return 1;
    char executable[PATH_MAX];
    uint32_t size = sizeof(executable);
    if(_NSGetExecutablePath(executable, &size)) return 1;
    NSString *root = [NSFileManager.defaultManager stringWithFileSystemRepresentation:executable
                                     length:strlen(executable)].stringByResolvingSymlinksInPath;
    if(![root hasSuffix:@"/Develop.app/Contents/MacOS/develop-update"]) return 1;
    for(int i = 0; i < 3; i++) root = root.stringByDeletingLastPathComponent;
    NSString *name = @(argv[2]);
    if(![name hasPrefix:@".Develop-update-"] || name.length != 22 || [name containsString:@"/"])
      return 1;
    NSString *stage = [root.stringByDeletingLastPathComponent stringByAppendingPathComponent:name];
    NSData *pin = [[NSData alloc] initWithBase64EncodedString:@(argv[4]) options:0];
    pid_t pid = atoi(argv[1]);
    if(pid <= 1) return 1;
    for(int i = 0; i < 300 && !kill(pid, 0); i++) usleep(100000);
    if(kill(pid, 0) == 0 || errno != ESRCH) return 1;
    [NSApplication sharedApplication];
    Result result = installUpdate(root, stage, argv[3], pin,
      ^Result(NSString *path) { return launchEditor(path); }, ^BOOL { return running(); });
    if(result == Ready) return 0;
    NSAlert *alert = [[NSAlert alloc] init];
    alert.messageText = @"Develop update";
    switch(result)
    {
      case Denied:
      case EarlyExit:
        alert.informativeText = @"The update could not start. The previous version was restored. Reopen Develop normally.";
        break;
      case RestoreFailed:
        alert.informativeText = @"Automatic restoration failed. Quit Develop before recovering the previous app from the backup folder.";
        break;
      case Unconfirmed:
        alert.informativeText = @"Startup could not be confirmed. Finish any macOS prompts. The previous app is in the backup folder. Quit Develop before restoring it.";
        break;
      default:
        alert.informativeText = @"The update was not installed. Check that Develop is closed and its folder is writable.";
    }
    [alert addButtonWithTitle:@"OK"];
    if(result == RestoreFailed || result == Unconfirmed) [alert addButtonWithTitle:@"Show Backup"];
    if([alert runModal] == NSAlertSecondButtonReturn)
      [NSWorkspace.sharedWorkspace selectFile:[stage stringByAppendingPathComponent:@"Develop.app"]
                       inFileViewerRootedAtPath:stage];
    return 1;
  }
}
#endif
