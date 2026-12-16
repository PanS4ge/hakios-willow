/*
 * willowd: what iOS and the phone have to tell each other (the job com.willow.lowpower).
 *
 *  - Low Power Mode. With the yellow battery on -- Settings > Battery, the Control Centre, or iOS's own question at
 *    20 % -- powerd sets the state of the Darwin notification com.apple.system.lowpowermode to 1 and posts it. On an
 *    iPhone its own performance controller then holds the processor back; here the governors are the kernel's
 *    (bsd/dev/redwood_osm.c), and kern.redwood.willow_lowpower=1 is what tells them.
 *
 *  - "willowd note TEXT" (tools/willow.py note TEXT, from the computer): what is being done to the phone, for
 *    Settings > HackiOS Willow (kern.redwood.willow_note), and a banner from the top of the screen. Without a text:
 *    nothing is being done any more, and the banner goes from the Notification Centre. (It comes as Settings', so
 *    iOS does not show it while Settings is open: there the page itself says it.)
 *
 *  - The known Wi-Fi network joined by itself. wifid's own way to it (CoreWiFi's AUTO-JOIN) ends its scan after
 *    0 ms with error 1 on this port, and so joins nothing after a start or after the access point has dropped us; a
 *    network tapped in Settings is joined every time. So while Wi-Fi is on, the screen lit and en0 without an
 *    address, "willowd join" asks wifid what the tap asks: a scan, then the strongest known network that is heard.
 *    Networks with Auto-Join off, and Wi-Fi switched off in the Control Centre, are left alone.
 *
 *  - "willowd store" (prep.sh, once): SideStore's icon in the App Store's place.
 *
 *  - "willowd install": the packages libwillow-store.dylib has downloaded inside SideStore (Library/Caches/willow in
 *    its container) are installed by TrollStore's own helper, which has to be root; what it ended with goes into a
 *    file next to the package. Only what lies in SideStore's container is looked at, and it gets there by a tap there.
 *
 *  - "willowd banners": SideStore's notifications allowed without iOS's question, as the user of this port wants it.
 *    Once switched off in Settings they stay off.
 *
 * The daemon itself only sleeps until something happens; a note, a join and the icon are done by a program of their own (this
 * one, with an argument), so that nothing of theirs stays in the memory.
 */
#import <Foundation/Foundation.h>
#import <UserNotifications/UserNotifications.h>
#include <arpa/inet.h>
#include <dlfcn.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <notify.h>
#include <signal.h>
#include <spawn.h>
#include <stdio.h>
#include <string.h>
#include <sys/sysctl.h>
#include <sys/wait.h>

extern char **environ;
static const char *me;

/* ---- a note ---- */

@interface UNUserNotificationCenter (Willow)
- (instancetype)initWithBundleIdentifier:(NSString *)bundle;
@end

#define SHOWN_AS        @"com.apple.Preferences"

static int
note(int argc, char **argv)
{
	char text[400] = "";

	for (int i = 2; i < argc; i++) {
		strlcat(text, argv[i], sizeof(text));
		strlcat(text, i + 1 < argc ? " " : "", sizeof(text));
	}
	if (sysctlbyname("kern.redwood.willow_note", NULL, NULL, text, strlen(text) + 1) != 0) {
		printf("willowd: the note: %s\n", strerror(errno));
		return 1;
	}
	if (dlopen("/System/Library/Frameworks/UserNotifications.framework/UserNotifications", RTLD_NOW) == NULL) {
		return 1;
	}
	UNUserNotificationCenter *center = [[NSClassFromString(@"UNUserNotificationCenter") alloc] initWithBundleIdentifier:SHOWN_AS];
	if (text[0] == 0) {
		[center removeAllDeliveredNotifications];
		usleep(300000);
		return 0;
	}
	dispatch_semaphore_t done = dispatch_semaphore_create(0);
	__block int failed = 1;
	[center requestAuthorizationWithOptions:UNAuthorizationOptionAlert | UNAuthorizationOptionSound
	    completionHandler:^(BOOL ok, NSError *e) {
		if (!ok) {
			printf("willowd: iOS does not allow banners: %s\n", e.description.UTF8String ?: "switched off in Settings");
		}
		dispatch_semaphore_signal(done); }];
	dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC));
	UNMutableNotificationContent *content = [NSClassFromString(@"UNMutableNotificationContent") new];
	content.title = @"HackiOS Willow";
	content.body = @(text) ?: @"";
	content.threadIdentifier = @"willow";
	[center removeAllDeliveredNotifications];
	[center addNotificationRequest:[NSClassFromString(@"UNNotificationRequest")
	    requestWithIdentifier:[NSString stringWithFormat:@"willow-%ld", (long)time(NULL)] content:content trigger:nil]
	    withCompletionHandler:^(NSError *e) {
		failed = e != nil;
		if (e != nil) {
			printf("willowd: the banner: %s\n", e.description.UTF8String);
		}
		dispatch_semaphore_signal(done); }];
	dispatch_semaphore_wait(done, dispatch_time(DISPATCH_TIME_NOW, 5 * NSEC_PER_SEC));
	return failed;
}

/* ---- the store's place on the home screen ---- */

/*
 * "willowd store" (prep.sh of the package manager's prefix, once, after SideStore has been registered there): SideStore's
 * icon goes to where the App Store's is, and SpringBoard, which keeps the layout in memory, is started again.
 * An App Store that is not in the layout, or is there twice, is left at that. 2: there is no layout yet.
 */
#define APP_STORE       @"com.apple.AppStore"
#define SIDE_STORE      @"com.SideStore.SideStore"
#define LAYOUTS         @"/private/var/mobile/Library/SpringBoard/"

static id
layout_with_store(id part, int *found)
{
	if ([part isKindOfClass:[NSArray class]]) {
		NSMutableArray *with = [NSMutableArray new];

		for (id one in part) {
			if ([one isEqual:APP_STORE]) {
				[with addObject:SIDE_STORE];
				*found += 1;
			} else if (![one isEqual:SIDE_STORE]) {
				[with addObject:layout_with_store(one, found)];
			}
		}
		return with;
	}
	if ([part isKindOfClass:[NSDictionary class]]) {
		NSMutableDictionary *with = [NSMutableDictionary new];

		for (id key in part) {
			with[key] = layout_with_store(part[key], found);
		}
		return with;
	}
	return part;
}

static int
store(void)
{
	int changed = 0, layouts = 0, mib[] = { CTL_KERN, KERN_PROC, KERN_PROC_ALL };
	size_t size = 0;

	for (NSString *name in @[ @"IconState.plist", @"DesiredIconState.plist" ]) {
		NSString *path = [LAYOUTS stringByAppendingString:name];
		NSDictionary *owner = [NSFileManager.defaultManager attributesOfItemAtPath:path error:nil];
		NSData *data = [NSData dataWithContentsOfFile:path];
		id layout = data == nil ? nil : [NSPropertyListSerialization propertyListWithData:data options:0 format:NULL error:nil];
		int found = 0;

		layouts += layout != nil;
		layout = layout == nil ? nil : layout_with_store(layout, &found);
		if (found != 1) {
			continue;
		}
		data = [NSPropertyListSerialization dataWithPropertyList:layout format:NSPropertyListBinaryFormat_v1_0 options:0 error:nil];
		if ([data writeToFile:path atomically:YES]) {
			[NSFileManager.defaultManager setAttributes:@{ NSFileOwnerAccountID: owner[NSFileOwnerAccountID],
			    NSFileGroupOwnerAccountID: owner[NSFileGroupOwnerAccountID], NSFilePosixPermissions: owner[NSFilePosixPermissions] }
			    ofItemAtPath:path error:nil];
			changed++;
		}
	}
	if (changed == 0) {
		return layouts == 0 ? 2 : 0;
	}
	if (sysctl(mib, 3, NULL, &size, NULL, 0) == 0) {
		struct kinfo_proc *all = malloc(size += 64 * sizeof(*all));

		if (all != NULL && sysctl(mib, 3, all, &size, NULL, 0) == 0) {
			for (size_t i = 0; i < size / sizeof(*all); i++) {
				if (strcmp(all[i].kp_proc.p_comm, "SpringBoard") == 0) {
					kill(all[i].kp_proc.p_pid, SIGKILL);    /* (a SIGTERM would have it write its own layout) */
				}
			}
		}
		free(all);
	}
	printf("willowd: SideStore is where the App Store was\n");
	return 0;
}

/* ---- installing for the store ---- */

@interface LSApplicationProxy : NSObject
+ (instancetype)applicationProxyForIdentifier:(NSString *)identifier;
@property (readonly) NSURL *bundleURL;
@property (readonly) NSURL *dataContainerURL;
@end

#define NO_TROLLSTORE   1000                    /* (libwillow-store.dylib knows it too) */

static int
run(NSArray<NSString *> *command)
{
	char *arguments[8] = { NULL };
	int status = -1;
	pid_t pid;

	for (NSUInteger i = 0; i < command.count && i < 7; i++) {
		arguments[i] = (char *)command[i].fileSystemRepresentation;
	}
	if (posix_spawn(&pid, arguments[0], NULL, NULL, arguments, environ) != 0 || waitpid(pid, &status, 0) != pid) {
		return -1;
	}
	return WIFEXITED(status) ? WEXITSTATUS(status) : -1;
}

static int
install(void)
{
	NSFileManager *files = NSFileManager.defaultManager;
	LSApplicationProxy *side, *troll;
	NSString *drop, *helper;

	dlopen("/System/Library/Frameworks/CoreServices.framework/CoreServices", RTLD_NOW);
	side = [NSClassFromString(@"LSApplicationProxy") applicationProxyForIdentifier:SIDE_STORE];
	troll = [NSClassFromString(@"LSApplicationProxy") applicationProxyForIdentifier:@"com.opa334.TrollStore"];
	drop = [[side.dataContainerURL URLByAppendingPathComponent:@"Library/Caches/willow"].path stringByResolvingSymlinksInPath];
	helper = [troll.bundleURL URLByAppendingPathComponent:@"trollstorehelper"].path;
	if (drop == nil) {
		return 1;
	}
	for (NSString *name in [files contentsOfDirectoryAtPath:drop error:nil]) {
		NSString *package = [drop stringByAppendingPathComponent:name];
		NSString *answer = [package.stringByDeletingPathExtension stringByAppendingPathExtension:@"result"];
		int result = NO_TROLLSTORE;

		if (![name.pathExtension isEqualToString:@"ipa"] ||
		    ![[files attributesOfItemAtPath:package error:nil].fileType isEqualToString:NSFileTypeRegular]) {
			continue;
		}
		if (helper != nil && [files isExecutableFileAtPath:helper]) {
			result = run(@[ helper, @"install", @"custom", package ]);
		}
		printf("willowd: %s: installed with %d\n", name.UTF8String, result);
		[files removeItemAtPath:package error:nil];
		[[NSString stringWithFormat:@"%d\n", result] writeToFile:answer atomically:YES encoding:NSUTF8StringEncoding error:nil];
		[files setAttributes:@{ NSFileOwnerAccountID: @501, NSFileGroupOwnerAccountID: @501 } ofItemAtPath:answer error:nil];
		notify_post("com.willow.store.done");
	}
	return 0;
}

@interface BBSectionInfo : NSObject
- (long long)authorizationStatus;
- (void)setAuthorizationStatus:(long long)status;
- (void)setAllowsNotifications:(BOOL)allowed;
- (void)setAlertType:(unsigned long long)type;
- (void)setPushSettings:(unsigned long long)settings;
- (void)setShowsInLockScreen:(BOOL)shown;
- (void)setShowsInNotificationCenter:(BOOL)shown;
- (void)setLastUserGrantedAuthorizationDate:(NSDate *)date;
@end

@interface BBSettingsGateway : NSObject
- (BBSectionInfo *)sectionInfoForSectionID:(NSString *)section;
- (void)setSectionInfo:(BBSectionInfo *)info forSectionID:(NSString *)section;
@end

static int
banners(void)
{
	BBSettingsGateway *gateway;
	BBSectionInfo *info;

	if (dlopen("/System/Library/PrivateFrameworks/BulletinBoard.framework/BulletinBoard", RTLD_NOW) == NULL) {
		return 1;
	}
	gateway = [NSClassFromString(@"BBSettingsGateway") new];
	info = [gateway sectionInfoForSectionID:SIDE_STORE];
	if (info == nil) {
		printf("willowd: SideStore has no notification settings yet\n");
		return 2;
	}
	/* 0 not asked, 1 denied, 2 allowed, 3 provisional (into the Notification Centre only: what the library asks for) */
	if (info.authorizationStatus != 0 && info.authorizationStatus != 3) {
		return 0;
	}
	info.authorizationStatus = UNAuthorizationStatusAuthorized;
	info.allowsNotifications = YES;
	info.alertType = 1;                             /* a banner that goes by itself */
	info.pushSettings = 7 | 7 << 3;                 /* badge, sound, alert */
	info.showsInLockScreen = YES;
	info.showsInNotificationCenter = YES;
	info.lastUserGrantedAuthorizationDate = NSDate.date;
	[gateway setSectionInfo:info forSectionID:SIDE_STORE];
	usleep(500000);
	printf("willowd: SideStore's notifications: now %lld\n", [gateway sectionInfoForSectionID:SIDE_STORE].authorizationStatus);
	return 0;
}

/* ---- joining the known network ---- */

typedef const void *Wifi;                               /* MobileWiFi's objects */
extern Wifi WiFiManagerClientCreate(CFAllocatorRef allocator, int type);
extern void WiFiManagerClientScheduleWithRunLoop(Wifi manager, CFRunLoopRef loop, CFStringRef mode);
extern CFArrayRef WiFiManagerClientCopyDevices(Wifi manager);
extern CFArrayRef WiFiManagerClientCopyNetworks(Wifi manager);
extern int WiFiManagerClientGetUserAutoJoinState(Wifi manager);
extern int WiFiDeviceClientGetPower(Wifi device);
extern Wifi WiFiDeviceClientCopyCurrentNetwork(Wifi device);
extern int WiFiDeviceClientScanAsync(Wifi device, CFDictionaryRef how, void (*)(Wifi, CFArrayRef, int, const void *), const void *);
extern int WiFiDeviceClientAssociateAsync(Wifi device, Wifi network, void (*)(Wifi, Wifi, CFDictionaryRef, int, const void *), CFDictionaryRef);
extern CFStringRef WiFiNetworkGetSSID(Wifi network);
extern CFTypeRef WiFiNetworkGetProperty(Wifi network, CFStringRef name);
extern int WiFiNetworkIsEnabled(Wifi network);

enum { JOINED = 0, JOIN_FAILED = 1, JOIN_NOTHING = 2 };         /* "willowd join" ends with */
static CFArrayRef known;

static void
join_over(__unused Wifi device, __unused Wifi network, __unused CFDictionaryRef more, int error, __unused const void *token)
{
	printf("willowd: the known network: %s (%d)\n", error == 0 ? "JOINED" : "not joined", error);
	fflush(stdout);
	exit(error == 0 ? JOINED : JOIN_FAILED);
}

static void
scan_over(Wifi device, CFArrayRef heard, __unused int error, __unused const void *token)
{
	Wifi best = NULL;
	long best_rssi = -1000;

	for (CFIndex i = 0; heard != NULL && i < CFArrayGetCount(heard); i++) {
		Wifi one = CFArrayGetValueAtIndex(heard, i);
		CFStringRef name = WiFiNetworkGetSSID(one);
		CFNumberRef number = (CFNumberRef)WiFiNetworkGetProperty(one, CFSTR("RSSI"));
		long rssi = -999;

		if (number != NULL) {
			CFNumberGetValue(number, kCFNumberLongType, &rssi);
		}
		for (CFIndex j = 0; name != NULL && rssi > best_rssi && j < CFArrayGetCount(known); j++) {
			Wifi mine = CFArrayGetValueAtIndex(known, j);
			CFStringRef my_name = WiFiNetworkGetSSID(mine);

			if (my_name != NULL && CFEqual(my_name, name) && WiFiNetworkIsEnabled(mine)) {
				best = mine;
				best_rssi = rssi;
			}
		}
	}
	if (best == NULL) {
		exit(JOIN_NOTHING);
	}
	if (WiFiDeviceClientAssociateAsync(device, best, join_over, NULL) != 0) {
		exit(JOIN_FAILED);
	}
}

static int
join(void)
{
	Wifi manager = WiFiManagerClientCreate(NULL, 0), device;
	CFArrayRef devices;

	if (manager == NULL) {
		return JOIN_NOTHING;
	}
	WiFiManagerClientScheduleWithRunLoop(manager, CFRunLoopGetCurrent(), kCFRunLoopDefaultMode);
	devices = WiFiManagerClientCopyDevices(manager);
	known = WiFiManagerClientCopyNetworks(manager);
	if (devices == NULL || CFArrayGetCount(devices) == 0 || known == NULL || CFArrayGetCount(known) == 0) {
		return JOIN_NOTHING;
	}
	device = CFArrayGetValueAtIndex(devices, 0);
	if (!WiFiDeviceClientGetPower(device) || !WiFiManagerClientGetUserAutoJoinState(manager) ||
	    WiFiDeviceClientCopyCurrentNetwork(device) != NULL) {
		return JOIN_NOTHING;
	}
	if (WiFiDeviceClientScanAsync(device, (__bridge CFDictionaryRef)@{}, scan_over, NULL) != 0) {
		return JOIN_FAILED;
	}
	CFRunLoopRunInMode(kCFRunLoopDefaultMode, 40, false);
	return JOIN_FAILED;
}

/* ---- the daemon ---- */

static bool
screen_lit(void)
{
	static int token = NOTIFY_TOKEN_INVALID;
	uint64_t state = 1;

	if (token == NOTIFY_TOKEN_INVALID && notify_register_check("com.apple.iokit.hid.displayStatus", &token) != NOTIFY_STATUS_OK) {
		return true;
	}
	notify_get_state(token, &state);
	return state != 0;
}

static bool
radio_has_address(void)
{
	struct ifaddrs *all = NULL;
	bool has = false;

	if (getifaddrs(&all) != 0) {
		return true;
	}
	for (struct ifaddrs *a = all; a != NULL; a = a->ifa_next) {
		if (a->ifa_addr != NULL && a->ifa_addr->sa_family == AF_INET && strcmp(a->ifa_name, "en0") == 0 &&
		    (ntohl(((struct sockaddr_in *)a->ifa_addr)->sin_addr.s_addr) >> 16) != 0xa9fe) {
			has = true;
		}
	}
	freeifaddrs(all);
	return has;
}

static int join_failures;                       /* in a row; a wrong passphrase is not to be tried twice a minute for ever */
static uint64_t join_not_before;
static int quick_tries = 12;                    /* ten seconds apart, not thirty: after the start, the screen lit, a network gone */
static dispatch_queue_t wifi;

static void
look_after_wifi(void)
{
	char *const arguments[] = { (char *)me, "join", NULL };
	uint64_t now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / NSEC_PER_SEC;
	int status = 0;
	pid_t pid;

	if (now < join_not_before || !screen_lit()) {
		return;
	}
	if (radio_has_address()) {
		quick_tries = 3;
		return;
	}
	if (posix_spawn(&pid, me, NULL, NULL, arguments, environ) != 0 || waitpid(pid, &status, 0) != pid) {
		return;
	}
	status = WIFEXITED(status) ? WEXITSTATUS(status) : JOIN_FAILED;
	join_failures = status == JOIN_FAILED ? join_failures + 1 : status == JOINED ? 0 : join_failures;
	now = clock_gettime_nsec_np(CLOCK_UPTIME_RAW) / NSEC_PER_SEC;
	join_not_before = now + (status == JOINED ? 15 : join_failures >= 5 ? 600 : 9);
	if (status != JOINED && quick_tries > 0) {
		quick_tries--;
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 10 * NSEC_PER_SEC), wifi, ^{ look_after_wifi(); });
	}
}

static void
pass_on(int token)
{
	uint64_t state = 0;
	int on;

	if (notify_get_state(token, &state) != NOTIFY_STATUS_OK) {
		return;
	}
	on = state != 0;
	if (sysctlbyname("kern.redwood.willow_lowpower", NULL, NULL, &on, sizeof(on)) != 0) {
		printf("willowd: willow_lowpower=%d: %s\n", on, strerror(errno));
	} else {
		printf("willowd: Low Power Mode is %s\n", on ? "on" : "off");
	}
	fflush(stdout);
}

int
main(int argc, char **argv)
{
	int token, there;
	size_t size = sizeof(there);

	me = argv[0];
	if (argc > 1) {
		@autoreleasepool {
			return strcmp(argv[1], "note") == 0 ? note(argc, argv) : strcmp(argv[1], "join") == 0 ? join() :
			    strcmp(argv[1], "store") == 0 ? store() : strcmp(argv[1], "install") == 0 ? install() :
			    strcmp(argv[1], "banners") == 0 ? banners() : 64;
		}
	}
	if (sysctlbyname("kern.redwood.willow_lowpower", &there, &size, NULL, 0) == 0 &&
	    notify_register_dispatch("com.apple.system.lowpowermode", &token, dispatch_get_main_queue(), ^(int t) { pass_on(t); }) ==
	    NOTIFY_STATUS_OK) {
		pass_on(token);
	}

	wifi = dispatch_queue_create("com.willow.wifi", dispatch_queue_attr_make_with_qos_class(NULL, QOS_CLASS_UTILITY, 0));
	dispatch_source_t timer = dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, wifi);

	dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, 8 * NSEC_PER_SEC), 30 * NSEC_PER_SEC, 5 * NSEC_PER_SEC);
	dispatch_source_set_event_handler(timer, ^{ look_after_wifi(); });
	dispatch_resume(timer);
	notify_register_dispatch("com.apple.system.config.network_change", &token, wifi, ^(__unused int t) {
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, 3 * NSEC_PER_SEC), wifi, ^{ look_after_wifi(); }); });
	notify_register_dispatch("com.apple.iokit.hid.displayStatus", &token, wifi, ^(__unused int t) { look_after_wifi(); });

	dispatch_queue_t store = dispatch_queue_create("com.willow.store", DISPATCH_QUEUE_SERIAL);

	notify_register_dispatch("com.willow.store.install", &token, store, ^(__unused int t) { run(@[ @(me), @"install" ]); });
	notify_register_dispatch("com.willow.store.banners", &token, store, ^(__unused int t) { run(@[ @(me), @"banners" ]); });
	dispatch_main();
}
