// SPDX-License-Identifier: GPL-2.0-or-later
// The menu bar app, and a command line: KeyspanSerial --list | --test | --run
#import <AppKit/AppKit.h>
#import <ServiceManagement/ServiceManagement.h>
#import <CommonCrypto/CommonDigest.h>
#include <os/log.h>
#include <sys/file.h>
#include <sys/stat.h>
#include "keyspan.h"

static NSString *const kFirmwareURL = @"https://git.kernel.org/pub/scm/linux/kernel/git/firmware/linux-firmware.git/plain/keyspan/";
static NSString *const kHelpURL = @"https://github.com/codepoet80/Keyspan-Serial";

static NSString *support(NSString *name) {
	NSString *base = NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory, NSUserDomainMask, YES).firstObject;
	NSString *path = [base stringByAppendingPathComponent:name];
	[NSFileManager.defaultManager createDirectoryAtPath:path withIntermediateDirectories:YES attributes:nil error:NULL];
	return path;
}

static NSString *linkFolder(void) { return support(@"Serial Ports"); }		// for any program that offers serial ports
// The same links again, where programs that run as another user can find them: printing is one, for the ImageWriter driver
static NSString *const kSharedLinkFolder = @"/Users/Shared/Serial Ports";
static NSString *ownFolder(void) { return support(@"Keyspan Serial"); }

static BOOL gVerbose;
static void logLine(const char *line) {
	if (gVerbose) { printf("%s\n", line); fflush(stdout); }
	else os_log(OS_LOG_DEFAULT, "%{public}s", line);
}

// Only one copy can run the adapters. The lock goes away with the process
static BOOL lockOut(void) {
	int fd = open([ownFolder() stringByAppendingPathComponent:@"lock"].fileSystemRepresentation, O_CREAT|O_RDWR|O_CLOEXEC, 0600);
	return fd < 0 || flock(fd, LOCK_EX|LOCK_NB) == 0;
}

// After a crash the links are still there, and the pseudo-terminal could by now belong to another program
static void removeOldLinks(void) {
	NSFileManager *files = NSFileManager.defaultManager;
	for (NSString *folder in @[linkFolder(), kSharedLinkFolder])
		for (NSString *name in [files contentsOfDirectoryAtPath:folder error:NULL]) {
			struct stat s;
			NSString *path = [folder stringByAppendingPathComponent:name];
			if ([name hasPrefix:@"Keyspan "] && lstat(path.fileSystemRepresentation, &s) == 0 && S_ISLNK(s.st_mode) && s.st_uid == getuid())
				unlink(path.fileSystemRepresentation);
		}
}

// Anyone may add links, but only remove their own, as in /tmp
static void makeSharedLinkFolder(void) {
	const char *path = kSharedLinkFolder.fileSystemRepresentation;
	if (mkdir(path, 0755) == 0) chmod(path, 01777);
}

static BOOL saveFirmware(NSData *data, const ks_firmware *wanted) {
	unsigned char hash[CC_SHA256_DIGEST_LENGTH];
	NSMutableString *hex = [NSMutableString string];
	CC_SHA256(data.bytes, (CC_LONG)data.length, hash);
	for (size_t i = 0; i < sizeof hash; ++i) [hex appendFormat:@"%02x", hash[i]];
	return [hex isEqualToString:@(wanted->sha256)]
		&& [data writeToFile:[ownFolder() stringByAppendingPathComponent:@(wanted->firmware)] atomically:YES];
}

#pragma mark - App

@interface App : NSObject <NSApplicationDelegate, NSMenuDelegate>
@end

@implementation App {
	NSStatusItem *item;
	dispatch_queue_t queue;
	dispatch_source_t timer, termination;
	const ks_firmware *declined;	// don't ask again until the next launch, or until chosen from the menu
	BOOL isAsking;
}

- (void)applicationDidFinishLaunching:(NSNotification *)notification {
	item = [NSStatusBar.systemStatusBar statusItemWithLength:NSVariableStatusItemLength];
	NSImage *image = nil;
	if (@available(macOS 12.0, *))
		image = [NSImage imageWithSystemSymbolName:@"cable.connector" accessibilityDescription:@"Keyspan Serial"];
	if (image) item.button.image = image; else item.button.title = @"⇄";
	item.menu = [NSMenu new];
	item.menu.delegate = self;
	item.menu.autoenablesItems = NO;

	signal(SIGTERM, SIG_IGN);
	termination = dispatch_source_create(DISPATCH_SOURCE_TYPE_SIGNAL, SIGTERM, 0, dispatch_get_main_queue());
	dispatch_source_set_event_handler(termination, ^{ [NSApp terminate:nil]; });
	dispatch_resume(termination);

	queue = dispatch_queue_create("adapters", DISPATCH_QUEUE_SERIAL);
	timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, queue);
	dispatch_source_set_timer(timer, DISPATCH_TIME_NOW, 1500 * NSEC_PER_MSEC, 200 * NSEC_PER_MSEC);
	dispatch_source_set_event_handler(timer, ^{
		int sockets = ks_scan();
		const ks_firmware *missing = ks_missing_firmware();
		dispatch_async(dispatch_get_main_queue(), ^{
			self->item.button.appearsDisabled = sockets == 0;
			if (missing && missing != self->declined) [self askForFirmware:missing];
		});
	});
	dispatch_resume(timer);
}

- (void)applicationWillTerminate:(NSNotification *)notification {
	dispatch_source_cancel(timer);
	dispatch_sync(queue, ^{ ks_stop(); });
}

- (NSMenuItem *)add:(NSString *)title action:(SEL)action {
	NSMenuItem *entry = [item.menu addItemWithTitle:title action:action keyEquivalent:@""];
	entry.target = self;
	entry.enabled = action != NULL;
	return entry;
}

- (void)menuNeedsUpdate:(NSMenu *)menu {
	[menu removeAllItems];
	ks_port_info ports[16];
	int count = ks_ports(ports, 16);
	const ks_firmware *missing = ks_missing_firmware();
	for (int i = 0; i < count; ++i) {
		NSString *state = ports[i].isOpen ? [NSString stringWithFormat:@"in use at %d baud", ports[i].baud] : @"ready";
		if (ports[i].errors) state = [state stringByAppendingFormat:@", %lu errors", ports[i].errors];
		NSMenuItem *entry = [self add:[NSString stringWithFormat:@"%s: %@", ports[i].name, state] action:@selector(copyPath:)];
		entry.representedObject = [linkFolder() stringByAppendingPathComponent:@(ports[i].name)];
		entry.toolTip = @"Copies the port’s path, for apps that don’t list it";
	}
	if (count) [self add:@"Choose a port to copy its path" action:NULL];
	if (missing) [self add:[NSString stringWithFormat:@"Set Up Keyspan %s…", missing->model] action:@selector(setUp:)];
	if (count == 0 && !missing) [self add:@"No Keyspan adapter found" action:NULL];
	if (count) [self add:@"Test Adapter" action:@selector(test:)];
	[menu addItem:NSMenuItem.separatorItem];
	if (@available(macOS 13.0, *)) {
		NSMenuItem *login = [self add:@"Open at Login" action:@selector(toggleLogin:)];
		login.state = SMAppService.mainAppService.status == SMAppServiceStatusEnabled ? NSControlStateValueOn : NSControlStateValueOff;
	}
	[self add:@"Help" action:@selector(help:)];
	[self add:@"About Keyspan Serial" action:@selector(about:)];
	[self add:@"Quit" action:@selector(quit:)];
}

- (NSModalResponse)alert:(NSString *)title text:(NSString *)text buttons:(NSArray<NSString *> *)buttons {
	NSAlert *alert = [NSAlert new];
	alert.messageText = title;
	alert.informativeText = text;
	for (NSString *button in buttons) [alert addButtonWithTitle:button];
	[NSApp activateIgnoringOtherApps:YES];
	return [alert runModal];
}

- (void)copyPath:(NSMenuItem *)sender {
	[NSPasteboard.generalPasteboard clearContents];
	[NSPasteboard.generalPasteboard setString:sender.representedObject forType:NSPasteboardTypeString];
}

- (void)test:(id)sender {
	dispatch_async(queue, ^{
		NSMutableString *text = [NSMutableString string];
		ks_port_info ports[16];
		int count = ks_ports(ports, 16);
		for (int i = 0; i < count; ++i) {
			int slow = ks_test(i, 9600), fast = slow ? slow : ks_test(i, 57600);
			[text appendFormat:@"%s: %@\n", ports[i].name, fast == 0 ? @"passed" : fast < 0 ? @"in use, not tested" : @"failed"];
		}
		[text appendString:@"\nThis tests the adapter itself, not its plugs or a cable."];
		dispatch_async(dispatch_get_main_queue(), ^{ [self alert:@"Adapter test" text:text buttons:@[@"OK"]]; });
	});
}

- (void)setUp:(id)sender {
	const ks_firmware *missing = ks_missing_firmware();
	declined = NULL;
	if (missing) [self askForFirmware:missing];
}

- (void)askForFirmware:(const ks_firmware *)wanted {
	if (isAsking) return;
	isAsking = YES;
	NSString *text = [NSString stringWithFormat:@"This adapter needs Keyspan’s firmware each time it is plugged in. Keyspan allows it to be distributed "
		"only with Linux and other open source systems, so it isn’t part of this app.\n\nDownload it once (8 KB) from the Linux firmware collection at git.kernel.org?"];
	NSModalResponse answer = [self alert:[NSString stringWithFormat:@"Set up the Keyspan %s?", wanted->model] text:text buttons:@[@"Download", @"Not Now"]];
	if (answer != NSAlertFirstButtonReturn) {
		declined = wanted;
		isAsking = NO;
		return;
	}
	NSURL *url = [NSURL URLWithString:[kFirmwareURL stringByAppendingString:@(wanted->firmware)]];
	[[NSURLSession.sharedSession dataTaskWithURL:url completionHandler:^(NSData *data, NSURLResponse *response, NSError *error) {
		BOOL ok = data && saveFirmware(data, wanted);
		dispatch_async(dispatch_get_main_queue(), ^{
			self->declined = ok ? NULL : wanted;
			if (!ok) [self alert:@"The firmware could not be downloaded" text:error.localizedDescription ?: @"The file is not the expected one, so it was not used." buttons:@[@"OK"]];
			self->isAsking = NO;
		});
	}] resume];
}

- (void)toggleLogin:(id)sender {
	if (@available(macOS 13.0, *)) {
		NSError *error = nil;
		SMAppService *service = SMAppService.mainAppService;
		BOOL ok = service.status == SMAppServiceStatusEnabled ? [service unregisterAndReturnError:&error] : [service registerAndReturnError:&error];
		if (!ok) [self alert:@"That didn’t work" text:error.localizedDescription ?: @"" buttons:@[@"OK"]];
	}
}

- (void)help:(id)sender { [NSWorkspace.sharedWorkspace openURL:[NSURL URLWithString:kHelpURL]]; }
- (void)about:(id)sender { [NSApp activateIgnoringOtherApps:YES]; [NSApp orderFrontStandardAboutPanel:nil]; }
- (void)quit:(id)sender { [NSApp terminate:nil]; }
@end

#pragma mark - Command line

static volatile sig_atomic_t gStop;
static void onSignal(int s) { gStop = 1; }

static int commandLine(NSString *command) {
	gVerbose = YES;
	ks_port_info ports[16];
	int count = 0, failed = 0;
	for (int i = 0; i < 12 && (count = ks_scan()) == 0 && !ks_missing_firmware(); ++i) usleep(300000);
	if (ks_missing_firmware()) printf("Keyspan %s needs %s in %s\n", ks_missing_firmware()->model, ks_missing_firmware()->firmware, ownFolder().fileSystemRepresentation);
	count = ks_ports(ports, 16);
	if (count == 0) { printf("no adapter ready\n"); ks_stop(); return 1; }
	if ([command isEqualToString:@"--test"]) {
		static const int rates[] = { 1200, 9600, 38400, 57600, 115200 };
		for (int i = 0; i < count; ++i)
			for (int r = 0; r < 5; ++r) {
				int result = ks_test(i, rates[r]);
				printf("%s at %d baud: %s\n", ports[i].name, rates[r], result == 0 ? "passed" : result < 0 ? "in use" : "FAILED");
				failed |= result != 0;
			}
	} else if ([command isEqualToString:@"--run"]) {
		signal(SIGINT, onSignal); signal(SIGTERM, onSignal);
		while (!gStop) { ks_scan(); usleep(1000000); }
	} else {
		for (int i = 0; i < count; ++i) printf("%s\t%s\n", ports[i].name, ports[i].device);
	}
	ks_stop();
	return failed;
}

int main(int argc, const char *argv[]) {
	@autoreleasepool {
		NSString *command = argc > 1 ? @(argv[1]) : nil;
		BOOL isCommand = [@[@"--list", @"--test", @"--run"] containsObject:command ?: @""];
		if (!lockOut()) {
			if (isCommand) { fprintf(stderr, "Keyspan Serial is already running\n"); return 2; }
			return 0;
		}
		makeSharedLinkFolder();
		removeOldLinks();
		if (ks_start(linkFolder().fileSystemRepresentation, kSharedLinkFolder.fileSystemRepresentation, ownFolder().fileSystemRepresentation, logLine)) return 1;
		if (isCommand) return commandLine(command);
		NSApplication *app = NSApplication.sharedApplication;
		App *delegate = [App new];
		app.delegate = delegate;
		app.activationPolicy = NSApplicationActivationPolicyAccessory;
		[app run];
	}
	return 0;
}
