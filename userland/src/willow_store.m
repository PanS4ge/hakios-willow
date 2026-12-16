/*
 * libwillow-store.dylib, in SideStore (etc/inject.conf): SideStore as this phone's App Store.
 *
 * SideStore installs an application by signing it with the user's Apple ID and pretending to be a computer to the phone
 * it runs on: an account, a pairing file and a VPN of its own, none of which makes sense here, where the kernel takes
 * any signature. TrollStore does the installing on this port. So:
 *
 *  - the button of an application (FREE, UPDATE) downloads the .ipa, with the per cents in its place, hands it to
 *    willowd, which has TrollStore's helper install it, and opens it: one tap. Another tap while it is being fetched
 *    stops it. Without willowd the .ipa's address is given to TrollStore itself, in its own form
 *    (apple-magnifier://install?url=...) but through FrontBoard, to TrollStore by name: TrollStore's URL scheme, which
 *    would let any web page ask for an installation, stays off.
 *    Of an application that is installed already, however it came, the button says OPEN and opens it;
 *  - SideStore's list of sources starts with a few more than its own: projects' own sources only. Put in once;
 *    what the user removes stays removed, and more are added as ever (Sources, +). One of them is this port's own
 *    (tools/store/willow-apps.py): it is asked for in its repository, and as long as it is not there, or there is no
 *    network, the copy that comes with the system answers;
 *  - the question for a pairing file at every start is not asked, nor the one for notifications: they are allowed.
 *
 * SideStore is Swift, but what is needed of it is Objective-C underneath: its screens' performAppAction:, the labels of
 * AppBannerView, and its database, which is Core Data (entities StoreApp, AppVersion, Source).
 */
#import <CoreData/CoreData.h>
#import <UIKit/UIKit.h>
#import <UserNotifications/UserNotifications.h>
#import <objc/message.h>
#import <objc/runtime.h>
#include <dlfcn.h>
#include <notify.h>
#include <stdio.h>

@interface FBSOpenApplicationOptions : NSObject
+ (instancetype)optionsWithDictionary:(NSDictionary *)dictionary;
@end

@interface FBSOpenApplicationService : NSObject
- (void)openApplication:(NSString *)identifier withOptions:(FBSOpenApplicationOptions *)options
    completion:(void (^)(id process, NSError *error))completion;
@end

@interface LSApplicationProxy : NSObject
+ (instancetype)applicationProxyForIdentifier:(NSString *)identifier;
@property (readonly) BOOL isInstalled;
@property (readonly) NSString *shortVersionString;
@end

@interface LSApplicationWorkspace : NSObject
+ (instancetype)defaultWorkspace;
- (BOOL)openApplicationWithBundleID:(NSString *)identifier;
@end

#define OURSELVES       @"com.SideStore.SideStore"
#define TROLLSTORE      @"com.opa334.TrollStore"
#define SOURCES_PUT_IN  @"WillowSources1"               /* in SideStore's own settings: up to which number of the list */
#define OUR_SOURCE      @"https://raw.githubusercontent.com/PanS4ge/hakios-willow/willow/store/willow-apps.json"
#define OUR_COPY        @"/redwood/share/willow/willow-apps.json"

static void
say(NSString *text)
{
	fprintf(stderr, "willow-store: %s\n", text.UTF8String);
}

/* ---- SideStore's database ---- */

static NSPersistentStoreCoordinator *coordinator;

static NSManagedObjectContext *
database(void)
{
	static NSManagedObjectContext *context;

	if (context == nil && coordinator != nil) {
		context = [[NSManagedObjectContext alloc] initWithConcurrencyType:NSMainQueueConcurrencyType];
		context.persistentStoreCoordinator = coordinator;
		context.stalenessInterval = 0;
	}
	return context;
}

/*
 * Name, address, and with which number of the list it came: a list that has grown brings only what is new in it.
 * Each gets the identifier SideStore makes of the address itself (URL+Normalized.swift): host and path, small letters.
 */
#define SOURCES_NUMBER  2

static NSArray<NSArray *> *
our_sources(void)
{
	return @[
		@[ @"SideStore Team Picks", @"https://community-apps.sidestore.io/sidecommunity.json", @1 ],
		@[ @"AltStore", @"https://apps.altstore.io", @1 ],
		@[ @"UTM Repository", @"https://alt.getutm.app", @1 ],
		@[ @"DolphiniOS", @"https://altstore.oatmealdome.me", @1 ],
		@[ @"Provenance Emulator", @"https://provenance-emu.com/apps.json", @1 ],
		@[ @"iSH", @"https://ish.app/altstore.json", @1 ],
		@[ @"iTorrent", @"https://xitrix.github.io/iTorrent/AltStore.json", @1 ],
		@[ @"Aidoku", @"https://raw.githubusercontent.com/Aidoku/Aidoku/altstore/apps.json", @1 ],
		@[ @"PokeMMO", @"https://pokemmo.com/altstore", @1 ],
		@[ @"LiveContainer", @"https://github.com/LiveContainer/LiveContainer/releases/download/1.0/apps.json", @1 ],
		@[ @"Manic EMU", @"https://apps.manicemu.site/altstore", @1 ],
		@[ @"Flycast", @"https://github.com/chachillie/Flycast-iOS/raw/refs/heads/main/flycast-ios.json", @1 ],
		@[ @"HackiOS Willow", OUR_SOURCE, @2 ],
		@[ @"iPhanpy", @"https://raw.githubusercontent.com/matfantinel/iphanpy/refs/heads/main/altstore/source.json", @2 ],
		@[ @"Amethyst", @"https://alt.crystall1ne.dev", @2 ],
		@[ @"qBitControl", @"https://raw.githubusercontent.com/Michael-128/qBitControl-releases/main/source.json", @2 ],
	];
}

static NSString *
identifier_of(NSURL *address)
{
	NSString *it = [address.host stringByAppendingString:address.path ?: @""].lowercaseString;

	it = [it hasSuffix:@"/"] ? [it substringToIndex:it.length - 1] : it;
	return [it hasPrefix:@"www."] ? [it substringFromIndex:4] : it;
}

static void
put_sources_in(void)
{
	NSInteger so_far = [NSUserDefaults.standardUserDefaults integerForKey:SOURCES_PUT_IN];
	NSManagedObjectContext *context;

	if (so_far >= SOURCES_NUMBER) {
		return;
	}
	context = [[NSManagedObjectContext alloc] initWithConcurrencyType:NSPrivateQueueConcurrencyType];
	context.persistentStoreCoordinator = coordinator;
	context.mergePolicy = NSMergeByPropertyStoreTrumpMergePolicy;           /* (a source that is there already stays as it is) */
	[context performBlockAndWait:^{
		NSError *error = nil;
		int added = 0;

		for (NSArray *one in our_sources()) {
			NSURL *address = [NSURL URLWithString:one[1]];

			if ([one[2] integerValue] <= so_far) {
				continue;
			}
			NSFetchRequest *there = [NSFetchRequest fetchRequestWithEntityName:@"Source"];

			there.predicate = [NSPredicate predicateWithFormat:@"identifier == %@", identifier_of(address)];
			if ([context countForFetchRequest:there error:nil] != 0) {
				continue;
			}
			NSManagedObject *source = [NSEntityDescription insertNewObjectForEntityForName:@"Source" inManagedObjectContext:context];
			[source setValue:identifier_of(address) forKey:@"identifier"];
			[source setValue:one[0] forKey:@"name"];
			[source setValue:address forKey:@"sourceURL"];
			[source setValue:NSUUID.UUID.UUIDString forKey:@"featuredSortID"];
			added++;
		}
		if (added == 0 || [context save:&error]) {
			[NSUserDefaults.standardUserDefaults setInteger:SOURCES_NUMBER forKey:SOURCES_PUT_IN];
			say([NSString stringWithFormat:@"%d sources put in", added]);
		} else {
			say([NSString stringWithFormat:@"the sources: %@", error]);
		}
	}];
}

/* ---- an application of a source, and what the phone has of it ---- */

enum { NOT_THERE, OLDER, THERE };

static NSCache<NSString *, NSArray *> *states;         /* (forgotten when SideStore comes to the front) */

static int
on_the_phone(NSString *bundle, NSString *version)
{
	LSApplicationProxy *proxy = [objc_getClass("LSApplicationProxy") applicationProxyForIdentifier:bundle];

	if (proxy == nil || !proxy.isInstalled) {
		return NOT_THERE;
	}
	return version.length != 0 && proxy.shortVersionString.length != 0 &&
	       [proxy.shortVersionString compare:version options:NSNumericSearch] == NSOrderedAscending ? OLDER : THERE;
}

static NSManagedObject *
application(NSString *name, NSString *developer)
{
	NSFetchRequest *request = [NSFetchRequest fetchRequestWithEntityName:@"StoreApp"];
	NSArray *found;

	if (name.length == 0 || database() == nil) {
		return nil;
	}
	request.predicate = [NSPredicate predicateWithFormat:@"name == %@ AND developerName == %@", name, developer ?: @""];
	found = [database() executeFetchRequest:request error:nil];
	if (found.count == 0) {
		request.predicate = [NSPredicate predicateWithFormat:@"name == %@", name];
		found = [database() executeFetchRequest:request error:nil];
	}
	/* (the same application from two sources: the newer one) */
	return [found sortedArrayUsingComparator:^NSComparisonResult(id a, id b) {
		return [([b valueForKeyPath:@"latestVersion.version"] ?: @"") compare:([a valueForKeyPath:@"latestVersion.version"] ?: @"")
		    options:NSNumericSearch]; }].firstObject;
}

static UIView *
banner_of(UIView *button)
{
	Class banner = objc_getClass("_TtC9SideStore13AppBannerView");

	while (button != nil && ![button isKindOfClass:banner]) {
		button = button.superview;
	}
	return button;
}

static NSString *
label_text(UIView *banner, NSString *which)
{
	id label = [banner respondsToSelector:NSSelectorFromString(which)] ? [banner valueForKey:which] : nil;

	return [label isKindOfClass:UILabel.class] ? ((UILabel *)label).text : nil;
}

/* ---- the buttons ---- */

static void
tell(UIViewController *screen, NSString *title, NSString *text)
{
	UIAlertController *alert = [UIAlertController alertControllerWithTitle:title message:text
	    preferredStyle:UIAlertControllerStyleAlert];

	[alert addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
	[screen presentViewController:alert animated:YES completion:nil];
}

/* An application to the front, with an address for it or without one */
static void
bring_up(NSString *bundle, NSURL *address, void (^failed)(NSError *error))
{
	static FBSOpenApplicationService *service;
	void *springboard = dlopen("/System/Library/PrivateFrameworks/SpringBoardServices.framework/SpringBoardServices", RTLD_NOW);
	id (*make)(void) = springboard == NULL ? NULL : dlsym(springboard, "SBSCreateOpenApplicationService");

	if (service == nil && make != NULL) {
		service = make();
	}
	/* (FBSOpenApplicationOptionKeyPayloadURL) */
	[service openApplication:bundle withOptions:[objc_getClass("FBSOpenApplicationOptions")
	    optionsWithDictionary:address == nil ? @{} : @{ @"__PayloadURL": address }] completion:^(__unused id process, NSError *error) {
		if (error != nil) {
			say([NSString stringWithFormat:@"%@: %@", bundle, error]);
			dispatch_async(dispatch_get_main_queue(), ^{ failed(error); });
		}
	}];
}

static void
open_it(NSString *bundle)
{
	bring_up(bundle, nil, ^(__unused NSError *error) {
		[[objc_getClass("LSApplicationWorkspace") defaultWorkspace] openApplicationWithBundleID:bundle]; });
}

static void
give_to_trollstore(UIViewController *screen, NSURL *address)
{
	bring_up(TROLLSTORE, address, ^(__unused NSError *error) {
		tell(screen, @"TrollStore", on_the_phone(TROLLSTORE, nil) == NOT_THERE ?
		    @"TrollStore is not installed: it does the installing here." : @"TrollStore did not open."); });
}

/* What is being fetched or installed: identifier to what its button says meanwhile */
static NSMutableDictionary<NSString *, NSString *> *busy;
static NSMutableDictionary<NSString *, NSURLSessionTask *> *fetches;

#define INSTALLING      @"\u2026"
#define NO_TROLLSTORE   1000                    /* willowd: there is no TrollStore */

static void relabel(void);

static void
settle(NSString *bundle, NSString *text)
{
	busy[bundle] = text;
	relabel();
}

static NSString *
drop(void)
{
	NSString *caches = NSSearchPathForDirectoriesInDomains(NSCachesDirectory, NSUserDomainMask, YES).firstObject;
	NSString *drop = [caches stringByAppendingPathComponent:@"willow"];

	[NSFileManager.defaultManager createDirectoryAtPath:drop withIntermediateDirectories:YES attributes:nil error:nil];
	return drop;
}

@interface WillowFetch : NSObject <NSURLSessionDownloadDelegate>
@property NSString *bundle, *name;
@property NSURL *address;                       /* in TrollStore's form, should willowd not answer */
@property (weak) UIViewController *screen;
@property BOOL handed_over;
@end

@implementation WillowFetch

- (void)URLSession:(__unused NSURLSession *)session downloadTask:(__unused NSURLSessionDownloadTask *)task
    didWriteData:(__unused int64_t)now totalBytesWritten:(int64_t)so_far totalBytesExpectedToWrite:(int64_t)all
{
	NSString *text = all > 0 ? [NSString stringWithFormat:@"%lld%%", so_far * 100 / all] :
	    [NSString stringWithFormat:@"%lld MB", so_far / 1000000];

	if (![busy[self.bundle] isEqualToString:text]) {
		settle(self.bundle, text);
	}
}

- (void)URLSession:(__unused NSURLSession *)session downloadTask:(NSURLSessionDownloadTask *)task
    didFinishDownloadingToURL:(NSURL *)file
{
	NSHTTPURLResponse *answer = (NSHTTPURLResponse *)task.response;
	NSString *package = [[drop() stringByAppendingPathComponent:self.bundle] stringByAppendingPathExtension:@"ipa"];
	NSError *error = nil;

	if ([answer isKindOfClass:NSHTTPURLResponse.class] && answer.statusCode != 200) {
		[self ended:[NSString stringWithFormat:@"The server answered %ld.", (long)answer.statusCode]];
		return;
	}
	[NSFileManager.defaultManager removeItemAtPath:package error:nil];
	[NSFileManager.defaultManager removeItemAtPath:[self result_file] error:nil];
	if (![NSFileManager.defaultManager moveItemAtPath:file.path toPath:package error:&error]) {
		[self ended:error.localizedDescription];
		return;
	}
	self.handed_over = YES;
	settle(self.bundle, INSTALLING);
	notify_post("com.willow.store.install");
	[self wait_until:[NSDate dateWithTimeIntervalSinceNow:8] package:package];
}

- (void)URLSession:(NSURLSession *)session task:(__unused NSURLSessionTask *)task didCompleteWithError:(NSError *)error
{
	[session finishTasksAndInvalidate];
	if (error != nil && !self.handed_over) {
		[self ended:error.code == NSURLErrorCancelled ? @"" : error.localizedDescription];
	}
}

- (NSString *)result_file
{
	return [[drop() stringByAppendingPathComponent:self.bundle] stringByAppendingPathExtension:@"result"];
}

/* willowd takes the package at once; a big one is then a minute in the making */
- (void)wait_until:(NSDate *)limit package:(NSString *)package
{
	NSString *result = [NSString stringWithContentsOfFile:[self result_file] encoding:NSUTF8StringEncoding error:nil];

	if (result != nil) {
		[NSFileManager.defaultManager removeItemAtPath:[self result_file] error:nil];
		if (result.intValue == NO_TROLLSTORE) {
			[self ended:@"TrollStore is not installed: it does the installing here."];
		} else if (result.intValue != 0 && on_the_phone(self.bundle, nil) == NOT_THERE) {
			[self ended:[NSString stringWithFormat:@"TrollStore could not install it (%d).", result.intValue]];
		} else {
			[self ended:nil];
		}
		return;
	}
	if (limit.timeIntervalSinceNow < -300) {
		[NSFileManager.defaultManager removeItemAtPath:package error:nil];
		[self ended:@""];
		give_to_trollstore(self.screen, self.address);
		return;
	}
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC / 2), dispatch_get_main_queue(), ^{
		[self wait_until:limit package:package]; });
}

/* nil: it is installed, and opens if SideStore is still what is looked at; "" nothing to say */
- (void)ended:(NSString *)trouble
{
	[busy removeObjectForKey:self.bundle];
	[fetches removeObjectForKey:self.bundle];
	[states removeAllObjects];
	relabel();
	if (trouble == nil) {
		if (UIApplication.sharedApplication.applicationState == UIApplicationStateActive) {
			open_it(self.bundle);
		}
	} else if (trouble.length != 0 && self.screen != nil) {
		tell(self.screen, self.name, trouble);
	}
}
@end

static void
fetch(UIViewController *screen, NSString *bundle, NSString *name, NSURL *file, NSURL *address)
{
	WillowFetch *one = [WillowFetch new];
	NSURLSession *session = [NSURLSession sessionWithConfiguration:NSURLSessionConfiguration.defaultSessionConfiguration
	    delegate:one delegateQueue:NSOperationQueue.mainQueue];

	one.bundle = bundle;
	one.name = name;
	one.address = address;
	one.screen = screen;
	fetches[bundle] = [session downloadTaskWithURL:file];
	settle(bundle, @"0%");
	[fetches[bundle] resume];
}

/* YES: the tap has been seen to */
static BOOL
tapped(UIViewController *screen, UIView *button)
{
	UIView *banner = banner_of(button);
	NSManagedObject *app = application(label_text(banner, @"titleLabel"), label_text(banner, @"subtitleLabel"));
	NSString *bundle, *version;
	NSURL *file;

	if (app == nil) {
		/* the page of one application: the button in the navigation bar stands alone */
		Ivar ivar = class_getInstanceVariable(object_getClass(screen), "app");
		id its = ivar != NULL ? object_getIvar(screen, ivar) : nil;

		app = [its isKindOfClass:NSManagedObject.class] ? its : nil;
	}
	bundle = [app valueForKey:@"bundleIdentifier"];
	if (bundle == nil || [bundle isEqualToString:OURSELVES]) {
		return NO;
	}
	if (busy[bundle] != nil) {
		[fetches[bundle] cancel];               /* (what is being installed already takes no notice) */
		return YES;
	}
	version = [app valueForKeyPath:@"latestVersion.version"];
	if (on_the_phone(bundle, version) == THERE) {
		open_it(bundle);
		return YES;
	}
	file = [app valueForKeyPath:@"latestVersion.downloadURL"] ?: [app valueForKey:@"downloadURL"];
	if (file == nil) {
		tell(screen, [app valueForKey:@"name"], @"This source has no version of it for this iOS.");
		return YES;
	}
	if ([[app valueForKey:@"isPledgeRequired"] boolValue]) {
		return NO;                      /* (sold through Patreon: SideStore's own words for it) */
	}

	NSMutableCharacterSet *plain = [NSCharacterSet.URLQueryAllowedCharacterSet mutableCopy];
	[plain removeCharactersInString:@"&=+?#"];
	NSString *there = [@"apple-magnifier://install?url=" stringByAppendingString:
	    [file.absoluteString stringByAddingPercentEncodingWithAllowedCharacters:plain]];
	say([NSString stringWithFormat:@"%@ %@", bundle, version]);
	fetch(screen, bundle, [app valueForKey:@"name"], file, [NSURL URLWithString:there]);
	return YES;
}

static void
take_button(const char *name)
{
	Class screen = objc_getClass(name);
	SEL command = NSSelectorFromString(@"performAppAction:");
	Method method = screen == Nil ? NULL : class_getInstanceMethod(screen, command);
	void (*theirs)(id, SEL, id);

	if (method == NULL) {
		say([NSString stringWithFormat:@"%s has no performAppAction:", name]);
		return;
	}
	theirs = (void (*)(id, SEL, id))method_getImplementation(method);
	method_setImplementation(method, imp_implementationWithBlock(^(UIViewController *self, UIView *button) {
		BOOL done = NO;

		@try {
			done = tapped(self, button);
		} @catch (NSException *e) {
			say([NSString stringWithFormat:@"the button: %@", e.reason]);
		}
		if (!done) {
			theirs(self, command, button);
		}
	}));
}

/* What is installed says OPEN, whoever installed it; what is older than the source's says UPDATE; else what it is at. */
static void
label_button(UIView *banner)
{
	NSString *name = label_text(banner, @"titleLabel"), *developer = label_text(banner, @"subtitleLabel"), *key, *title, *ours;
	UIButton *button = [banner valueForKey:@"button"];
	NSArray *known;

	title = [button titleForState:UIControlStateNormal] ?: @"";
	if (name.length == 0 || !([@[ @"FREE", @"INSTALL", @"OPEN", @"UPDATE", INSTALLING ] containsObject:title] ||
	    [title hasSuffix:@"%"] || [title hasSuffix:@" MB"])) {
		return;                         /* (a source's banner) */
	}
	key = [NSString stringWithFormat:@"%@\n%@", name, developer];
	known = [states objectForKey:key];      /* its identifier, and how it is on the phone */
	if (known == nil) {
		NSManagedObject *app = application(name, developer);
		NSString *bundle = [app valueForKey:@"bundleIdentifier"] ?: OURSELVES;

		known = @[ bundle, @(on_the_phone(bundle, [app valueForKeyPath:@"latestVersion.version"])) ];
		[states setObject:known forKey:key];
	}
	if ([known[0] isEqualToString:OURSELVES]) {
		return;
	}
	ours = busy[known[0]] ?: [known[1] intValue] == THERE ? @"OPEN" : [known[1] intValue] == OLDER ? @"UPDATE" : @"FREE";
	if (![title isEqualToString:ours] && !([ours isEqualToString:@"FREE"] && [title isEqualToString:@"INSTALL"])) {
		[UIView performWithoutAnimation:^{ [button setTitle:ours forState:UIControlStateNormal]; }];
	}
}

static void
relabel_in(UIView *view)
{
	if ([view isKindOfClass:objc_getClass("_TtC9SideStore13AppBannerView")]) {
		@try {
			label_button(view);
		} @catch (NSException *e) {
			say([NSString stringWithFormat:@"a banner: %@", e.reason]);
		}
		return;
	}
	for (UIView *one in view.subviews) {
		relabel_in(one);
	}
}

static void
relabel(void)
{
	for (UIScene *scene in UIApplication.sharedApplication.connectedScenes) {
		if ([scene isKindOfClass:UIWindowScene.class]) {
			for (UIWindow *window in ((UIWindowScene *)scene).windows) {
				relabel_in(window);
			}
		}
	}
}

static void
take_banner(void)
{
	Class banner = objc_getClass("_TtC9SideStore13AppBannerView");
	SEL command = @selector(layoutSubviews);
	Method method = banner == Nil ? NULL : class_getInstanceMethod(banner, command);
	void (*theirs)(id, SEL);
	IMP ours;

	if (method == NULL) {
		return;
	}
	theirs = (void (*)(id, SEL))method_getImplementation(method);
	ours = imp_implementationWithBlock(^(UIView *self) {
		theirs(self, command);
		@try {
			label_button(self);
		} @catch (NSException *e) {
			say([NSString stringWithFormat:@"a banner: %@", e.reason]);
		}
	});
	if (!class_addMethod(banner, command, ours, method_getTypeEncoding(method))) {
		method_setImplementation(method, ours);
	}
}

/* ---- the pairing file ---- */

static void
take_pairing_question(void)
{
	SEL command = @selector(presentViewController:animated:completion:);
	Method method = class_getInstanceMethod(UIViewController.class, command);
	void (*theirs)(id, SEL, id, BOOL, id) = (void (*)(id, SEL, id, BOOL, id))method_getImplementation(method);

	method_setImplementation(method, imp_implementationWithBlock(^(UIViewController *self, UIViewController *what, BOOL animated, void (^after)(void)) {
		if ([what isKindOfClass:UIAlertController.class] &&
		    ([what.title isEqualToString:@"Pairing File"] || [what.title hasSuffix:@"Pairing Required"])) {
			/* as if "Cancel" had been touched: whoever asked may be waiting for the answer */
			for (UIAlertAction *action in ((UIAlertController *)what).actions) {
				void (^handler)(UIAlertAction *) = action.style == UIAlertActionStyleCancel ? [action valueForKey:@"handler"] : nil;

				if (handler != nil) {
					dispatch_async(dispatch_get_main_queue(), ^{ handler(action); });
				}
			}
			if (after != nil) {
				after();
			}
			return;
		}
		theirs(self, command, what, animated, after);
	}));
}

/* ---- this port's own source ---- */

/*
 * Asked for where it is published; until it is there, or without a network, the copy in the system image answers, so
 * that it is never a source with an error.
 */
@interface WillowSource : NSURLProtocol
@property NSURLSessionDataTask *task;
@end

static NSURLSession *plain;                     /* (without WillowSource in it) */

@implementation WillowSource

+ (BOOL)canInitWithRequest:(NSURLRequest *)request
{
	return [request.URL.absoluteString isEqualToString:OUR_SOURCE] && [self propertyForKey:@"willow" inRequest:request] == nil;
}

+ (NSURLRequest *)canonicalRequestForRequest:(NSURLRequest *)request
{
	return request;
}

- (void)startLoading
{
	NSMutableURLRequest *request = [NSMutableURLRequest requestWithURL:self.request.URL
	    cachePolicy:NSURLRequestReloadIgnoringLocalCacheData timeoutInterval:10];

	[WillowSource setProperty:@YES forKey:@"willow" inRequest:request];
	self.task = [plain dataTaskWithRequest:request completionHandler:^(NSData *data, NSURLResponse *response, __unused NSError *error) {
		NSDictionary *list = data == nil || ((NSHTTPURLResponse *)response).statusCode != 200 ? nil :
		    [NSJSONSerialization JSONObjectWithData:data options:0 error:nil];

		if (![list isKindOfClass:NSDictionary.class] || [list[@"apps"] count] == 0) {
			data = [NSData dataWithContentsOfFile:OUR_COPY] ?: NSData.data;
		}
		[self.client URLProtocol:self didReceiveResponse:[[NSHTTPURLResponse alloc] initWithURL:self.request.URL statusCode:200
		    HTTPVersion:@"HTTP/1.1" headerFields:@{ @"Content-Type": @"application/json" }]
		    cacheStoragePolicy:NSURLCacheStorageNotAllowed];
		[self.client URLProtocol:self didLoadData:data];
		[self.client URLProtocolDidFinishLoading:self];
	}];
	[self.task resume];
}

- (void)stopLoading
{
	[self.task cancel];
}
@end

static void
answer_for_our_source(void)
{
	NSURLSessionConfiguration *configuration = NSURLSessionConfiguration.ephemeralSessionConfiguration;
	Method method = class_getInstanceMethod(object_getClass(configuration), @selector(protocolClasses));
	NSArray *(*theirs)(id, SEL) = (NSArray *(*)(id, SEL))method_getImplementation(method);

	plain = [NSURLSession sessionWithConfiguration:configuration];
	method_setImplementation(method, imp_implementationWithBlock(^(id self) {
		return [@[ WillowSource.class ] arrayByAddingObjectsFromArray:theirs(self, @selector(protocolClasses)) ?: @[]]; }));
	[NSURLProtocol registerClass:WillowSource.class];
}

/* ---- notifications ---- */

/*
 * Asked for as "provisional", iOS allows them without a question, into the Notification Centre only; willowd then
 * makes whole ones of them ("willowd banners"), unless they have been switched off in Settings.
 */
static void
allow_notifications(void)
{
	SEL command = @selector(requestAuthorizationWithOptions:completionHandler:);
	Method method = class_getInstanceMethod(UNUserNotificationCenter.class, command);
	void (*theirs)(id, SEL, UNAuthorizationOptions, id) = (void (*)(id, SEL, UNAuthorizationOptions, id))method_getImplementation(method);

	method_setImplementation(method, imp_implementationWithBlock(^(id self, UNAuthorizationOptions options, void (^after)(BOOL, NSError *)) {
		theirs(self, command, options | UNAuthorizationOptionProvisional, ^(BOOL granted, NSError *error) {
			notify_post("com.willow.store.banners");
			if (after != nil) {
				after(granted, error);
			}
		});
	}));
}

__attribute__((constructor))
static void
start(void)
{
	@autoreleasepool {
		if (![NSBundle.mainBundle.bundleIdentifier isEqualToString:OURSELVES]) {
			return;
		}
		states = [NSCache new];
		busy = [NSMutableDictionary new];
		fetches = [NSMutableDictionary new];
		answer_for_our_source();
		allow_notifications();
		[NSNotificationCenter.defaultCenter addObserverForName:NSPersistentStoreCoordinatorStoresDidChangeNotification object:nil
		    queue:nil usingBlock:^(NSNotification *n) {
			NSPersistentStoreCoordinator *changed = n.object;

			if (n.userInfo[NSAddedPersistentStoresKey] != nil && changed.managedObjectModel.entitiesByName[@"StoreApp"] != nil &&
			    coordinator == nil) {
				coordinator = changed;
				@try {
					put_sources_in();
				} @catch (NSException *e) {
					say([NSString stringWithFormat:@"the sources: %@", e.reason]);
				}
			}
		}];
		[NSNotificationCenter.defaultCenter addObserverForName:UIApplicationDidBecomeActiveNotification object:nil queue:nil
		    usingBlock:^(__unused NSNotification *n) { [states removeAllObjects]; }];
		take_button("_TtC9SideStore20BrowseViewController");
		take_button("_TtC9SideStore22FeaturedViewController");
		take_button("_TtC9SideStore17AppViewController");
		take_button("_TtC9SideStore18NewsViewController");
		take_banner();
		take_pairing_question();
	}
}
