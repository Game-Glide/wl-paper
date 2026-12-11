#import <Cocoa/Cocoa.h>
#import <UniformTypeIdentifiers/UniformTypeIdentifiers.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include "main.h"
#include "vlc.h"

static NSURL* settings_url(void) {
    NSURL* dir = [[NSFileManager.defaultManager URLsForDirectory:NSApplicationSupportDirectory inDomains:NSUserDomainMask].firstObject
                  URLByAppendingPathComponent:@"wl-paper"];
    [NSFileManager.defaultManager createDirectoryAtURL:dir withIntermediateDirectories:YES attributes:nil error:nil];
    return [dir URLByAppendingPathComponent:@"settings.plist"];
}

static NSString* login_agent_path(void) {
    return [@"~/Library/LaunchAgents/wl-paper.plist" stringByExpandingTildeInPath];
}

static BOOL login_enabled(void) {
    return [NSFileManager.defaultManager fileExistsAtPath:login_agent_path()];
}

static void set_login_enabled(BOOL enabled) {
    if (!enabled) {
        [NSFileManager.defaultManager removeItemAtPath:login_agent_path() error:nil];
        return;
    }

    NSString* exe = [NSBundle.mainBundle.executablePath stringByResolvingSymlinksInPath];
    NSDictionary* agent = @{ @"Label": @"wl-paper", @"ProgramArguments": @[exe], @"RunAtLoad": @YES };
    [NSFileManager.defaultManager createDirectoryAtPath:[login_agent_path() stringByDeletingLastPathComponent]
                            withIntermediateDirectories:YES attributes:nil error:nil];
    NSError* err = nil;
    if (![agent writeToURL:[NSURL fileURLWithPath:login_agent_path()] error:&err]) {
        fprintf(stderr, "Failed to enable open at login: %s\n", err.localizedDescription.UTF8String);
    }
}

// display persistance
static NSString* screen_id(NSScreen* screen) {
    CGDirectDisplayID display = [screen.deviceDescription[@"NSScreenNumber"] unsignedIntValue];
    CFUUIDRef uuid = CGDisplayCreateUUIDFromDisplayID(display);
    if (!uuid) return [NSString stringWithFormat:@"%u", display];
    NSString* str = CFBridgingRelease(CFUUIDCreateString(NULL, uuid));
    CFRelease(uuid);
    return str;
}

@interface Controller : NSObject <NSMenuDelegate>
@property (assign) app_state* state;
@property NSMutableArray<NSWindow*>* windows;
@property NSMutableArray<NSValue*>* extraPlayers;
@property NSStatusItem* statusItem;
@property NSMenuItem *fileItem, *audioItem, *loginItem, *displaysItem;
@property NSMutableDictionary* settings;
@end

@implementation Controller

- (void)save {
    NSError* err = nil;
    if (![self.settings writeToURL:settings_url() error:&err]) {
        fprintf(stderr, "Failed to save settings: %s\n", err.localizedDescription.UTF8String);
    }
}

- (BOOL)playsOn:(NSScreen*)screen {
    NSArray* chosen = self.settings[@"displays"];
    return !chosen || [chosen containsObject:screen_id(screen)];
}

- (void)stopVLC {
    app_state* state = self.state;
    for (NSValue* p in self.extraPlayers) {
        libvlc_media_player_stop(p.pointerValue);
        libvlc_media_player_release(p.pointerValue);
    }
    [self.extraPlayers removeAllObjects];
    IF_EXISTS_THEN(state->vlc_media_player, libvlc_media_player_stop(state->vlc_media_player));
    IF_EXISTS_THEN(state->vlc_media_player, libvlc_media_player_release(state->vlc_media_player));
    IF_EXISTS_THEN(state->vlc_instance, libvlc_release(state->vlc_instance));
    state->vlc_media_player = NULL;
    state->vlc_instance = NULL;

    for (NSWindow* w in self.windows) [w orderOut:nil];
    [self.windows removeAllObjects];
}

- (NSWindow*)wallpaperWindowFor:(NSScreen*)screen {
    NSWindow* window = [[NSWindow alloc] initWithContentRect:screen.frame
                                                   styleMask:NSWindowStyleMaskBorderless
                                                     backing:NSBackingStoreBuffered
                                                       defer:NO];
    // where we put the live wallpaper
    // here we have it on the canvas below icons but above the
    // standard wallpaper
    [window setLevel:kCGDesktopWindowLevel];
    [window setCollectionBehavior:NSWindowCollectionBehaviorCanJoinAllSpaces
                                | NSWindowCollectionBehaviorStationary
                                | NSWindowCollectionBehaviorIgnoresCycle];
    [window setIgnoresMouseEvents:YES];
    [window setBackgroundColor:[NSColor blackColor]];
    [window setReleasedWhenClosed:NO];
    [window setFrame:screen.frame display:NO];
    [window orderFront:nil];
    return window;
}

- (void)restartVLC {
    app_state* state = self.state;
    [self stopVLC];
    if (!state->filename) return;

    for (NSScreen* screen in NSScreen.screens) {
        if (![self playsOn:screen]) continue;
        NSWindow* window = [self wallpaperWindowFor:screen];
        [self.windows addObject:window];

        // The first display uses the player init_vlc makes
        libvlc_media_player_t* main_player = state->vlc_media_player;
        if (!state->vlc_instance) {
            state->ns_view = (__bridge void*)window.contentView;
            init_vlc(state);
            main_player = state->vlc_media_player;
        } else {
            state->vlc_media_player = libvlc_media_player_new(state->vlc_instance);
            if (!state->vlc_media_player) {
                fprintf(stderr, "Failed to create vlc media player\n");
                state->vlc_media_player = main_player;
                continue;
            }
            libvlc_media_player_set_nsobject(state->vlc_media_player, (__bridge void*)window.contentView);
            libvlc_audio_output_set(state->vlc_media_player, "adummy");
            [self.extraPlayers addObject:[NSValue valueWithPointer:state->vlc_media_player]];
        }

        // stretch to fill here
        char aspect[32];
        snprintf(aspect, sizeof(aspect), "%d:%d", (int)screen.frame.size.width, (int)screen.frame.size.height);
        libvlc_video_set_aspect_ratio(state->vlc_media_player, aspect);

        load_file_vlc(state, state->filename);
        state->vlc_media_player = main_player;
    }
}

- (void)toggleDisplay:(NSMenuItem*)sender {
    NSMutableArray* chosen = [NSMutableArray array];
    for (NSScreen* screen in NSScreen.screens) {
        if ([self playsOn:screen]) [chosen addObject:screen_id(screen)];
    }
    if ([chosen containsObject:sender.representedObject]) {
        [chosen removeObject:sender.representedObject];
    } else {
        [chosen addObject:sender.representedObject];
    }
    // unplugged displays are dropped
    self.settings[@"displays"] = chosen;
    [self save];
    [self restartVLC];
}

- (void)chooseFile:(id)sender {
    [NSApp activateIgnoringOtherApps:YES];
    NSOpenPanel* panel = [NSOpenPanel openPanel];
    panel.allowedContentTypes = @[UTTypeMovie];
    panel.message = @"Choose a video to use as your wallpaper";
    if ([panel runModal] != NSModalResponseOK) return;

    NSString* path = panel.URL.path;
    free(self.state->filename);
    self.state->filename = strdup(path.fileSystemRepresentation);
    self.settings[@"file"] = path;
    [self save];
    [self restartVLC];
}

- (void)toggleAudio:(id)sender {
    self.state->play_audio = !self.state->play_audio;
    self.settings[@"play_audio"] = @(self.state->play_audio);
    [self save];
    [self restartVLC];
}

- (void)toggleLogin:(id)sender {
    set_login_enabled(!login_enabled());
}

- (void)quit:(id)sender {
    [self stopVLC];
    cleanup(self.state, 0);
}

- (void)menuNeedsUpdate:(NSMenu*)menu {
    self.fileItem.title = self.state->filename
        ? [@"Playing: " stringByAppendingString:[NSString stringWithUTF8String:self.state->filename].lastPathComponent]
        : @"No video chosen";
    self.audioItem.state = self.state->play_audio ? NSControlStateValueOn : NSControlStateValueOff;
    self.loginItem.state = login_enabled() ? NSControlStateValueOn : NSControlStateValueOff;

    NSMenu* displays = [[NSMenu alloc] init];
    displays.autoenablesItems = NO;
    for (NSScreen* screen in NSScreen.screens) {
        NSMenuItem* item = [displays addItemWithTitle:screen.localizedName action:@selector(toggleDisplay:) keyEquivalent:@""];
        item.target = self;
        item.representedObject = screen_id(screen);
        item.state = [self playsOn:screen] ? NSControlStateValueOn : NSControlStateValueOff;
    }
    self.displaysItem.submenu = displays;
}

- (void)buildMenu {
    self.statusItem = [NSStatusBar.systemStatusBar statusItemWithLength:NSVariableStatusItemLength];
    self.statusItem.button.image = [NSImage imageWithSystemSymbolName:@"play.rectangle" accessibilityDescription:@"wl-paper"];

    NSMenu* menu = [[NSMenu alloc] init];
    menu.delegate = self;
    self.fileItem = [menu addItemWithTitle:@"" action:nil keyEquivalent:@""];
    self.fileItem.enabled = NO;
    [menu addItemWithTitle:@"Choose Video…" action:@selector(chooseFile:) keyEquivalent:@""].target = self;
    [menu addItem:NSMenuItem.separatorItem];
    self.audioItem = [menu addItemWithTitle:@"Play Audio" action:@selector(toggleAudio:) keyEquivalent:@""];
    self.audioItem.target = self;
    self.displaysItem = [menu addItemWithTitle:@"Displays" action:nil keyEquivalent:@""];
    self.loginItem = [menu addItemWithTitle:@"Open at Login" action:@selector(toggleLogin:) keyEquivalent:@""];
    self.loginItem.target = self;
    [menu addItem:NSMenuItem.separatorItem];
    [menu addItemWithTitle:@"Quit wl-paper" action:@selector(quit:) keyEquivalent:@"q"].target = self;
    menu.autoenablesItems = NO;
    self.statusItem.menu = menu;
}

- (void)askLoginOnce {
    if ([self.settings[@"asked_login"] boolValue]) return;
    [NSApp activateIgnoringOtherApps:YES];
    NSAlert* alert = [[NSAlert alloc] init];
    alert.messageText = @"Open wl-paper at login?";
    alert.informativeText = @"You can change this later from the wl-paper menu bar icon.";
    [alert addButtonWithTitle:@"Open at Login"];
    [alert addButtonWithTitle:@"Not Now"];
    set_login_enabled([alert runModal] == NSAlertFirstButtonReturn);
    self.settings[@"asked_login"] = @YES;
    [self save];
}

@end

int run_macos(app_state* state) {
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyAccessory]; // no dock icon
        setenv("VLC_PLUGIN_PATH", VLC_PLUGIN_DIR, 0);

        static Controller* ctl;
        ctl = [[Controller alloc] init];
        ctl.state = state;
        ctl.settings = [NSMutableDictionary dictionaryWithContentsOfURL:settings_url()] ?: [NSMutableDictionary dictionary];

        NSString* saved = ctl.settings[@"file"];
        if (!state->filename && saved && [NSFileManager.defaultManager fileExistsAtPath:saved]) {
            state->filename = strdup(saved.fileSystemRepresentation);
        }
        if (state->play_audio && ctl.settings[@"play_audio"]) { // -n not given
            state->play_audio = [ctl.settings[@"play_audio"] boolValue];
        }

        ctl.windows = [NSMutableArray array];
        ctl.extraPlayers = [NSMutableArray array];

        [ctl buildMenu];
        [ctl restartVLC];

        [NSNotificationCenter.defaultCenter addObserverForName:NSApplicationDidChangeScreenParametersNotification
                                                        object:nil queue:NSOperationQueue.mainQueue
                                                    usingBlock:^(NSNotification* n) { [ctl restartVLC]; }];

        dispatch_async(dispatch_get_main_queue(), ^{
            [ctl askLoginOnce];
            if (!state->filename) [ctl chooseFile:nil];
        });

        //cleanup
        signal(SIGINT, SIG_IGN);
        static dispatch_source_t sigint;
        sigint = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGINT, 0, dispatch_get_main_queue());
        dispatch_source_set_event_handler(sigint, ^{ [ctl quit:nil]; });
        dispatch_resume(sigint);

        [NSApp run];
    }
    return 0;
}
