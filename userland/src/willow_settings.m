/*
 * libwillow-settings.dylib: "HackiOS Willow", the last entry of iOS's Settings.
 *
 * What this port can say and do about the phone underneath iOS, in the one place where somebody would look for
 * it: the battery as the PMIC's own gauge measures it, the governors of the cores, the GPU and the memory, the
 * logs of this run and of the runs before it, what the camera probe found, where the next restart goes. All of
 * it is kern.redwood.* (bsd/dev/redwood_battery.c, redwood_osm.c, willow_camera.c); nothing here needs root.
 *
 * Injected into Preferences (etc/inject.conf). It adds one link to the end of the root list, whose controller
 * is PreferencesUI's PSUIPrefsListController, and opens the tweak loader, which had this place before.
 *
 * What is chosen is set at once and written to /var/mobile/Library/Willow/settings ("name=number" a line);
 * willow_boot sets it again at the next start. What is marked as a trial is not written: if it hangs the phone,
 * the next start is without it.
 *
 * The words are Polish on a phone set to Polish, else English.
 */
#import <UIKit/UIKit.h>
#import <dlfcn.h>
#import <objc/message.h>
#import <objc/runtime.h>
#import <sys/mount.h>
#import <sys/stat.h>
#import <sys/sysctl.h>
#import <sys/time.h>

/* ---- of Preferences.framework, what is used (iOS 16.5) ---- */

typedef NS_ENUM(NSInteger, PSCellType) {
	PSGroupCell, PSLinkCell, PSLinkListCell, PSListItemCell, PSTitleValueCell, PSSliderCell, PSSwitchCell, PSStaticTextCell,
	PSEditTextCell, PSSegmentCell, PSGiantIconCell, PSGiantCell, PSSecureEditTextCell, PSButtonCell,
};

@interface PSSpecifier : NSObject
+ (instancetype)preferenceSpecifierNamed:(NSString *)name target:(id)target set:(SEL)set get:(SEL)get detail:(Class)detail
    cell:(PSCellType)cell edit:(Class)edit;
+ (instancetype)groupSpecifierWithName:(NSString *)name;
@property (nonatomic, retain) NSString *identifier;
@property (nonatomic, retain) NSString *name;
@property (nonatomic) SEL buttonAction;
- (id)propertyForKey:(NSString *)key;
- (void)setProperty:(id)property forKey:(NSString *)key;
- (void)setValues:(NSArray *)values titles:(NSArray *)titles;
@end

@interface PSViewController : UIViewController
@property (nonatomic, retain) PSSpecifier *specifier;
@end

@interface PSListController : PSViewController <UITableViewDelegate, UITableViewDataSource> {
	NSArray *_specifiers;
}
- (NSArray *)specifiers;
- (void)reloadSpecifiers;
- (void)reloadSpecifier:(PSSpecifier *)specifier;
- (void)addSpecifiersFromArray:(NSArray *)specifiers;
- (void)removeContiguousSpecifiers:(NSArray *)specifiers;
- (PSSpecifier *)specifierAtIndexPath:(NSIndexPath *)indexPath;
- (UITableView *)table;
@end

@interface PSListItemsController : PSListController
@end

@interface PSTableCell : UITableViewCell
- (instancetype)initWithStyle:(UITableViewCellStyle)style reuseIdentifier:(NSString *)reuse specifier:(PSSpecifier *)specifier;
- (void)refreshCellContentsWithSpecifier:(PSSpecifier *)specifier;
@end

/* of FrontBoardServices' FBSSystemService */
@interface NSObject (WillowSystemService)
+ (id)sharedService;
- (void)reboot;
@end

#define WILLOW_DIR      @"/var/mobile/Library/Willow"
#define SETTINGS_FILE   WILLOW_DIR @"/settings"
#define LOGS_DIR        WILLOW_DIR @"/Logs"

typedef NSString *(^Says)(void);

static void
say(NSString *line)
{
	int fd = open("/dev/console", O_WRONLY | O_NONBLOCK);

	if (fd >= 0) {
		dprintf(fd, "willow-settings: %s\n", line.UTF8String);
		close(fd);
	}
}

static NSString *
T(NSString *polish, NSString *english)
{
	static BOOL in_polish;
	static dispatch_once_t once;

	dispatch_once(&once, ^{ in_polish = [NSLocale.preferredLanguages.firstObject hasPrefix:@"pl"]; });
	return in_polish ? polish : english;
}

/* ---- the kernel's numbers ---- */

static const char *
kernel_name(NSString *name)
{
	return [@"kern.redwood." stringByAppendingString:name].UTF8String;
}

static BOOL
kernel_has(NSString *name)
{
	size_t size = 0;

	return sysctlbyname(kernel_name(name), NULL, &size, NULL, 0) == 0;
}

static long
kernel_number(NSString *name, long otherwise)
{
	union { int as_int; int64_t as_long; } value = { .as_long = 0 };
	size_t size = sizeof(value);

	if (sysctlbyname(kernel_name(name), &value, &size, NULL, 0) != 0) {
		return otherwise;
	}
	return size == sizeof(int) ? value.as_int : (long)value.as_long;
}

static NSData *
kernel_data(NSString *name)
{
	size_t size = 0;
	NSMutableData *data;

	if (sysctlbyname(kernel_name(name), NULL, &size, NULL, 0) != 0) {
		return nil;
	}
	size += 4096;
	data = [NSMutableData dataWithLength:size];
	if (sysctlbyname(kernel_name(name), data.mutableBytes, &size, NULL, 0) != 0) {
		return nil;
	}
	data.length = size;
	return data;
}

static NSString *
text_of(NSData *data)
{
	const char *bytes = data.bytes;
	NSUInteger length = data.length;
	NSString *text;

	while (length > 0 && bytes[length - 1] == 0) {
		length--;
	}
	if (length == 0) {
		return @"";
	}
	text = [[NSString alloc] initWithBytes:bytes length:length encoding:NSUTF8StringEncoding];
	return text ?: ([[NSString alloc] initWithBytes:bytes length:length encoding:NSISOLatin1StringEncoding] ?: @"");
}

static BOOL
kernel_set(NSString *name, long value)
{
	int as_int = (int)value;

	if (sysctlbyname(kernel_name(name), NULL, NULL, &as_int, sizeof(as_int)) != 0) {
		say([NSString stringWithFormat:@"%@=%ld: %s", name, value, strerror(errno)]);
		return NO;
	}
	return YES;
}

/* ---- what is kept for the next start ---- */

static NSMutableDictionary<NSString *, NSNumber *> *
settings_read(void)
{
	NSMutableDictionary *all = [NSMutableDictionary dictionary];
	NSString *text = [NSString stringWithContentsOfFile:SETTINGS_FILE encoding:NSUTF8StringEncoding error:NULL];

	for (NSString *line in [text componentsSeparatedByString:@"\n"]) {
		NSRange equals = [line rangeOfString:@"="];

		if (equals.location != NSNotFound && equals.location > 0) {
			all[[line substringToIndex:equals.location]] = @([[line substringFromIndex:equals.location + 1] integerValue]);
		}
	}
	return all;
}

static void
settings_write(NSDictionary<NSString *, NSNumber *> *all)
{
	NSMutableString *text = [NSMutableString string];
	NSError *error = nil;

	for (NSString *name in [all.allKeys sortedArrayUsingSelector:@selector(compare:)]) {
		[text appendFormat:@"%@=%ld\n", name, (long)all[name].integerValue];
	}
	[NSFileManager.defaultManager createDirectoryAtPath:WILLOW_DIR withIntermediateDirectories:YES attributes:nil error:NULL];
	if (![text writeToFile:SETTINGS_FILE atomically:YES encoding:NSUTF8StringEncoding error:&error]) {
		say([NSString stringWithFormat:@"settings not written: %@", error.localizedDescription]);
	}
}

static void
setting_keep(NSString *name, long value)
{
	NSMutableDictionary *all = settings_read();

	all[name] = @(value);
	settings_write(all);
}

/* ---- words for numbers ---- */

static NSString *
duration(long seconds)
{
	if (seconds < 60) {
		return [NSString stringWithFormat:@"%ld s", seconds];
	}
	if (seconds < 3600) {
		return [NSString stringWithFormat:@"%ld min", seconds / 60];
	}
	return [NSString stringWithFormat:T(@"%ld godz. %ld min", @"%ld h %ld min"), seconds / 3600, seconds / 60 % 60];
}

static NSString *
megahertz(long mhz)
{
	return mhz > 0 ? [NSString stringWithFormat:@"%ld MHz", mhz] : @"–";
}

static NSString *
battery_state(void)
{
	long state = kernel_number(@"battery_charger_regs", 0) >> 16 & 7;

	if (!kernel_number(@"battery_charger_present", 0)) {
		return T(@"na baterii", @"on battery");
	}
	if (state == 5) {
		return T(@"naładowana", @"charged");
	}
	return state >= 1 && state <= 4 ? T(@"ładuje się", @"charging") : T(@"podłączona, nie ładuje", @"plugged in, not charging");
}

static NSString *
battery_flow(void)
{
	long ma = kernel_number(@"willow_battery_ma", 0);

	return [NSString stringWithFormat:@"%@%ld mA · %.2f W", ma < 0 ? @"+" : @"", labs(ma),
	    labs(kernel_number(@"willow_battery_mw", 0)) / 1000.0];
}

static NSString *
megabytes(unsigned long long bytes)
{
	return bytes < 1000000 ? [NSString stringWithFormat:@"%llu kB", (bytes + 999) / 1000] :
	    [NSString stringWithFormat:@"%.1f MB", bytes / 1e6];
}

static NSString *
day_and_time(NSDate *date)
{
	static NSDateFormatter *formatter;

	if (formatter == nil) {
		formatter = [NSDateFormatter new];
		[formatter setLocalizedDateFormatFromTemplate:@"dMMMHHmm"];
	}
	return date ? [formatter stringFromDate:date] : @"?";
}

/* ---- the pages' common part ---- */

@interface WillowPage : PSListController
@property (nonatomic, retain) NSTimer *timer;
- (NSArray *)rows;                      /* each page's own */
@end

@implementation WillowPage

- (NSArray *)rows
{
	return @[];
}

- (NSArray *)specifiers
{
	if (_specifiers == nil) {
		_specifiers = [[self rows] mutableCopy];
	}
	return _specifiers;
}

- (void)again
{
	_specifiers = nil;
	[self reloadSpecifiers];
}

- (PSSpecifier *)group:(NSString *)title footer:(NSString *)footer
{
	PSSpecifier *s = [PSSpecifier groupSpecifierWithName:title ?: @""];

	if (footer != nil) {
		[s setProperty:footer forKey:@"footerText"];
	}
	return s;
}

/* a line whose value is asked for again every two seconds */
- (PSSpecifier *)live:(NSString *)title says:(Says)says
{
	PSSpecifier *s = [PSSpecifier preferenceSpecifierNamed:title target:self set:NULL get:@selector(whatItSays:) detail:Nil
	    cell:PSTitleValueCell edit:Nil];

	[s setProperty:[says copy] forKey:@"willowSays"];
	[s setProperty:@YES forKey:@"willowLive"];
	return s;
}

- (PSSpecifier *)fixed:(NSString *)title says:(NSString *)value
{
	PSSpecifier *s = [self live:title says:^{ return value; }];

	[s setProperty:@NO forKey:@"willowLive"];
	return s;
}

- (id)whatItSays:(PSSpecifier *)specifier
{
	Says says = [specifier propertyForKey:@"willowSays"];

	return says ? says() : @"";
}

- (PSSpecifier *)link:(NSString *)title to:(Class)page
{
	return [PSSpecifier preferenceSpecifierNamed:title target:self set:NULL get:NULL detail:page cell:PSLinkCell edit:Nil];
}

- (PSSpecifier *)button:(NSString *)title does:(SEL)action
{
	PSSpecifier *s = [PSSpecifier preferenceSpecifierNamed:title target:self set:NULL get:NULL detail:Nil cell:PSButtonCell edit:Nil];

	s.buttonAction = action;
	return s;
}

/*
 * One of several numbers for kern.redwood.NAME; `about' says below the list what they mean. trial: not kept for
 * the next start. A value the kernel has that is not among them (a boot-arg's) is added, as its number.
 */
- (PSSpecifier *)choice:(NSString *)title name:(NSString *)name values:(NSArray<NSNumber *> *)values titles:(NSArray *)titles
    about:(NSString *)about trial:(BOOL)trial
{
	PSSpecifier *s = [PSSpecifier preferenceSpecifierNamed:title target:self set:@selector(setNumber:specifier:)
	    get:@selector(number:) detail:PSListItemsController.class cell:PSLinkListCell edit:Nil];
	NSNumber *now = @(kernel_number(name, 0));

	if (![values containsObject:now]) {
		values = [values arrayByAddingObject:now];
		titles = [titles arrayByAddingObject:now.stringValue];
	}
	[s setProperty:name forKey:@"willowName"];
	[s setProperty:@(trial) forKey:@"willowTrial"];
	[s setValues:values titles:titles];
	if (about != nil) {
		[s setProperty:about forKey:@"staticTextMessage"];
	}
	if (!kernel_has(name)) {
		[s setProperty:@NO forKey:@"enabled"];
	}
	return s;
}

- (PSSpecifier *)toggle:(NSString *)title name:(NSString *)name trial:(BOOL)trial
{
	PSSpecifier *s = [PSSpecifier preferenceSpecifierNamed:title target:self set:@selector(setNumber:specifier:)
	    get:@selector(number:) detail:Nil cell:PSSwitchCell edit:Nil];

	[s setProperty:name forKey:@"willowName"];
	[s setProperty:@(trial) forKey:@"willowTrial"];
	if (!kernel_has(name)) {
		[s setProperty:@NO forKey:@"enabled"];
	}
	return s;
}

- (id)number:(PSSpecifier *)specifier
{
	return @(kernel_number([specifier propertyForKey:@"willowName"], 0));
}

- (void)setNumber:(NSNumber *)value specifier:(PSSpecifier *)specifier
{
	NSString *name = [specifier propertyForKey:@"willowName"];

	if (kernel_set(name, value.integerValue) && ![[specifier propertyForKey:@"willowTrial"] boolValue]) {
		setting_keep(name, value.integerValue);
	}
}

- (void)refresh
{
	if (self.table.isDragging || self.table.isDecelerating) {
		return;
	}
	for (PSSpecifier *s in [[self specifiers] copy]) {
		if ([[s propertyForKey:@"willowLive"] boolValue]) {
			[self reloadSpecifier:s];
		}
	}
}

- (void)viewDidAppear:(BOOL)animated
{
	__weak WillowPage *page = self;

	[super viewDidAppear:animated];
	[self.timer invalidate];
	self.timer = [NSTimer scheduledTimerWithTimeInterval:2 repeats:YES block:^(NSTimer *timer) {
		if (page == nil) {
			[timer invalidate];
		}
		[page refresh];
	}];
	self.timer.tolerance = 0.5;
}

- (void)viewWillDisappear:(BOOL)animated
{
	[super viewWillDisappear:animated];
	[self.timer invalidate];
	self.timer = nil;
}

- (CGFloat)tableView:(UITableView *)table heightForRowAtIndexPath:(NSIndexPath *)path
{
	NSNumber *height = [[self specifierAtIndexPath:path] propertyForKey:@"willowHeight"];

	return height != nil ? height.doubleValue : [super tableView:table heightForRowAtIndexPath:path];
}

- (void)tell:(NSString *)title text:(NSString *)text
{
	UIAlertController *alert = [UIAlertController alertControllerWithTitle:title message:text
	    preferredStyle:UIAlertControllerStyleAlert];

	[alert addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault handler:nil]];
	[self presentViewController:alert animated:YES completion:nil];
}

- (void)ask:(NSString *)title text:(NSString *)text yes:(NSString *)yes then:(void (^)(void))then
{
	UIAlertController *alert = [UIAlertController alertControllerWithTitle:title message:text
	    preferredStyle:UIAlertControllerStyleAlert];

	[alert addAction:[UIAlertAction actionWithTitle:T(@"Anuluj", @"Cancel") style:UIAlertActionStyleCancel handler:nil]];
	[alert addAction:[UIAlertAction actionWithTitle:yes style:UIAlertActionStyleDestructive
	    handler:^(__unused UIAlertAction *a) { then(); }]];
	[self presentViewController:alert animated:YES completion:nil];
}

@end

/* ---- a long text: a log, the battery's history as a table ---- */

@interface WillowText : PSViewController <UITableViewDataSource, UITableViewDelegate, UISearchBarDelegate>
@property (nonatomic, retain) UITableView *linesView;
@property (nonatomic, retain) NSArray<NSString *> *lines, *shown;
@property (nonatomic, retain) NSString *path;           /* of a file; nil: the text is made (make) */
@end

@implementation WillowText

/* runs outside the main thread */
- (NSString *)make
{
	NSData *data = self.path ? [NSData dataWithContentsOfFile:self.path] : kernel_data(@"willow_log");

	return data ? text_of(data) : T(@"(nic tu nie ma)", @"(nothing here)");
}

- (BOOL)startsAtEnd
{
	return YES;
}

- (void)viewDidLoad
{
	UISearchBar *search = [UISearchBar new];
	NSMutableArray *buttons = [NSMutableArray array];

	[super viewDidLoad];
	self.path = [self.specifier propertyForKey:@"willowPath"];
	self.title = self.specifier.name;
	self.linesView = [[UITableView alloc] initWithFrame:self.view.bounds style:UITableViewStylePlain];
	self.linesView.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
	self.linesView.dataSource = self;
	self.linesView.delegate = self;
	self.linesView.separatorStyle = UITableViewCellSeparatorStyleNone;
	self.linesView.estimatedRowHeight = 14;
	self.linesView.rowHeight = UITableViewAutomaticDimension;
	self.linesView.keyboardDismissMode = UIScrollViewKeyboardDismissModeOnDrag;
	search.placeholder = T(@"Szukaj w tekście", @"Search the text");
	search.autocapitalizationType = UITextAutocapitalizationTypeNone;
	search.autocorrectionType = UITextAutocorrectionTypeNo;
	search.delegate = self;
	[search sizeToFit];
	self.linesView.tableHeaderView = search;
	[self.view addSubview:self.linesView];

	[buttons addObject:[[UIBarButtonItem alloc] initWithImage:[UIImage systemImageNamed:@"doc.on.doc"]
	    style:UIBarButtonItemStylePlain target:self action:@selector(copyAll)]];
	if (self.path != nil) {
		[buttons addObject:[[UIBarButtonItem alloc] initWithImage:[UIImage systemImageNamed:@"trash"]
		    style:UIBarButtonItemStylePlain target:self action:@selector(throwAway)]];
	} else {
		[buttons addObject:[[UIBarButtonItem alloc] initWithBarButtonSystemItem:UIBarButtonSystemItemRefresh target:self
		    action:@selector(load)]];
	}
	self.navigationItem.rightBarButtonItems = buttons;
	[self load];
}

- (void)load
{
	dispatch_async(dispatch_get_global_queue(QOS_CLASS_USER_INITIATED, 0), ^{
		NSArray *lines = [[self make] componentsSeparatedByString:@"\n"];

		dispatch_async(dispatch_get_main_queue(), ^{
			self.lines = lines;
			[self show:((UISearchBar *)self.linesView.tableHeaderView).text];
		});
	});
}

- (void)show:(NSString *)wanted
{
	if (wanted.length > 0) {
		self.shown = [self.lines filteredArrayUsingPredicate:
		    [NSPredicate predicateWithBlock:^BOOL(NSString *line, __unused NSDictionary *b) {
			return [line rangeOfString:wanted options:NSCaseInsensitiveSearch].location != NSNotFound;
		}]];
	} else {
		self.shown = self.lines;
	}
	[self.linesView reloadData];
	if (self.shown.count > 0 && wanted.length == 0 && [self startsAtEnd]) {
		[self.linesView scrollToRowAtIndexPath:[NSIndexPath indexPathForRow:(NSInteger)self.shown.count - 1 inSection:0]
		    atScrollPosition:UITableViewScrollPositionBottom animated:NO];
	}
}

- (void)searchBar:(__unused UISearchBar *)bar textDidChange:(NSString *)text
{
	[self show:text];
}

- (void)searchBarSearchButtonClicked:(UISearchBar *)bar
{
	[bar resignFirstResponder];
}

- (void)copyAll
{
	UIPasteboard.generalPasteboard.string = [self.shown componentsJoinedByString:@"\n"];
	self.title = T(@"Skopiowano", @"Copied");
	dispatch_after(dispatch_time(DISPATCH_TIME_NOW, NSEC_PER_SEC), dispatch_get_main_queue(), ^{
		self.title = self.specifier.name;
	});
}

- (void)throwAway
{
	UIAlertController *alert = [UIAlertController alertControllerWithTitle:T(@"Usunąć ten log?", @"Delete this log?")
	    message:nil preferredStyle:UIAlertControllerStyleAlert];

	[alert addAction:[UIAlertAction actionWithTitle:T(@"Anuluj", @"Cancel") style:UIAlertActionStyleCancel handler:nil]];
	[alert addAction:[UIAlertAction actionWithTitle:T(@"Usuń", @"Delete") style:UIAlertActionStyleDestructive
	    handler:^(__unused UIAlertAction *a) {
		[NSFileManager.defaultManager removeItemAtPath:self.path error:NULL];
		[self.navigationController popViewControllerAnimated:YES];
	}]];
	[self presentViewController:alert animated:YES completion:nil];
}

- (NSInteger)tableView:(__unused UITableView *)table numberOfRowsInSection:(__unused NSInteger)section
{
	return (NSInteger)self.shown.count;
}

- (UITableViewCell *)tableView:(UITableView *)table cellForRowAtIndexPath:(NSIndexPath *)path
{
	UITableViewCell *cell = [table dequeueReusableCellWithIdentifier:@"line"];
	NSString *line = self.shown[(NSUInteger)path.row];
	UILabel *label;

	if (cell == nil) {
		cell = [[UITableViewCell alloc] initWithStyle:UITableViewCellStyleDefault reuseIdentifier:@"line"];
		cell.selectionStyle = UITableViewCellSelectionStyleNone;
		label = [UILabel new];
		label.tag = 1;
		label.numberOfLines = 0;
		label.font = [UIFont monospacedSystemFontOfSize:10 weight:UIFontWeightRegular];
		label.translatesAutoresizingMaskIntoConstraints = NO;
		[cell.contentView addSubview:label];
		[NSLayoutConstraint activateConstraints:@[
			[label.leadingAnchor constraintEqualToAnchor:cell.contentView.leadingAnchor constant:8],
			[label.trailingAnchor constraintEqualToAnchor:cell.contentView.trailingAnchor constant:-8],
			[label.topAnchor constraintEqualToAnchor:cell.contentView.topAnchor constant:1],
			[label.bottomAnchor constraintEqualToAnchor:cell.contentView.bottomAnchor constant:-1],
		]];
	}
	label = [cell.contentView viewWithTag:1];
	label.text = line.length > 0 ? line : @" ";
	return cell;
}

@end

/* ---- the battery ---- */

/* bsd/dev/redwood_battery.c */
struct battery_point {
	uint32_t when;
	int16_t ma;
	uint16_t mv;
	uint8_t percent, celsius, lit, charger;
};

/*
 * One measure over time: the level as a line (0 to 100 %), or the current as bars, out of the battery upwards
 * from the zero line and into it downwards. One series each and one scale, so neither needs a legend: the title
 * over it says what it is. A finger held on it reads a moment off.
 */
@interface WillowChart : UIView
@property (nonatomic) BOOL ofCurrent;
@property (nonatomic, retain) NSData *points;           /* struct battery_point, the oldest first */
@property (nonatomic) CGFloat finger;                   /* where, or below 0 */
@end

@implementation WillowChart

- (instancetype)initWithFrame:(CGRect)frame
{
	if ((self = [super initWithFrame:frame])) {
		UILongPressGestureRecognizer *hold = [[UILongPressGestureRecognizer alloc] initWithTarget:self action:@selector(held:)];

		hold.minimumPressDuration = 0.12;
		[self addGestureRecognizer:hold];
		self.backgroundColor = UIColor.clearColor;
		self.contentMode = UIViewContentModeRedraw;
		self.finger = -1;
		self.isAccessibilityElement = YES;
	}
	return self;
}

- (void)held:(UIGestureRecognizer *)hold
{
	self.finger = hold.state == UIGestureRecognizerStateBegan || hold.state == UIGestureRecognizerStateChanged ?
	    [hold locationInView:self].x : -1;
	[self setNeedsDisplay];
}

static void
draw_text(NSString *text, CGFloat x, CGFloat y, int align, UIColor *color, CGFloat size)
{
	NSDictionary *how = @{ NSFontAttributeName: [UIFont monospacedDigitSystemFontOfSize:size weight:UIFontWeightRegular],
	    NSForegroundColorAttributeName: color };
	CGSize box = [text sizeWithAttributes:how];

	[text drawAtPoint:CGPointMake(align < 0 ? x : align > 0 ? x - box.width : x - box.width / 2, y - box.height / 2) withAttributes:how];
}

- (void)drawRect:(__unused CGRect)rect
{
	NSUInteger count = self.points.length / sizeof(struct battery_point);
	CGRect plot = CGRectMake(12, 30, self.bounds.size.width - 12 - 46, self.bounds.size.height - 30 - 22);
	CGFloat bottom = CGRectGetMaxY(plot), right = CGRectGetMaxX(plot);
	UIColor *quiet = UIColor.secondaryLabelColor;
	NSMutableData *own = [NSMutableData dataWithData:self.points ?: [NSData data]];
	struct battery_point *p = own.mutableBytes;
	double low = 0, high = 100, step = 50, first, last, span;
	NSDateFormatter *clock = [NSDateFormatter new];

	[clock setLocalizedDateFormatFromTemplate:@"HHmm"];
	if (self.finger < 0) {
		draw_text(self.ofCurrent ? T(@"Pobór z baterii, mA (w dół: ładowanie)", @"Out of the battery, mA (down: charging)") :
		    T(@"Poziom baterii, %", @"Battery level, %"), 12, 13, -1, quiet, 12);
	}
	if (count < 2) {
		draw_text(T(@"Pierwsze punkty po 10 minutach", @"The first points come after 10 minutes"), CGRectGetMidX(plot),
		    CGRectGetMidY(plot), 0, quiet, 13);
		return;
	}
	if (self.ofCurrent) {
		/* bars wide enough to see: so many points in each that at most 60 are drawn, and their average */
		NSUInteger bars = 0, each = (count + 59) / 60;

		for (NSUInteger i = 0; i < count; i += each, bars++) {
			long sum = 0;
			NSUInteger n = MIN(each, count - i);

			for (NSUInteger k = 0; k < n; k++) {
				sum += p[i + k].ma;
			}
			p[bars] = p[i + n - 1];
			p[bars].ma = (int16_t)(sum / (long)n);
		}
		count = bars;
		for (NSUInteger i = 0; i < count; i++) {
			high = MAX(high, p[i].ma);
			low = MIN(low, p[i].ma);
		}
		for (int k = 0; (high - low) / step > 4; k++) {
			step *= k % 3 == 1 ? 2.5 : 2;           /* 50, 100, 250, 500, 1000, 2500 ... */
		}
		high = ceil(high / step) * step;
		low = floor(low / step) * step;
	}
	for (double v = low; v <= high + 0.1; v += step) {
		CGFloat y = bottom - (v - low) / (high - low) * plot.size.height;
		UIBezierPath *line = [UIBezierPath bezierPath];

		[line moveToPoint:CGPointMake(plot.origin.x, y)];
		[line addLineToPoint:CGPointMake(right, y)];
		line.lineWidth = v == 0 ? 1 : 0.5;
		[(v == 0 ? UIColor.tertiaryLabelColor : UIColor.separatorColor) setStroke];
		[line stroke];
		draw_text([NSString stringWithFormat:@"%.0f", v], right + 6, y, -1, quiet, 11);
	}
	first = p[0].when;
	last = p[count - 1].when;
	span = MAX(last - first, 1);
	draw_text([clock stringFromDate:[NSDate dateWithTimeIntervalSince1970:first]], plot.origin.x, bottom + 11, -1, quiet, 11);
	draw_text([clock stringFromDate:[NSDate dateWithTimeIntervalSince1970:last]], right, bottom + 11, 1, quiet, 11);

	[UIColor.systemBlueColor set];
	if (self.ofCurrent) {
		CGFloat slot = plot.size.width / count, wide = MAX(1, slot - 2);
		CGFloat zero = bottom - -low / (high - low) * plot.size.height;

		for (NSUInteger i = 0; i < count; i++) {
			CGFloat tall = fabs((double)p[i].ma) / (high - low) * plot.size.height;
			CGSize corner = CGSizeMake(MIN(wide / 2, 3), MIN(wide / 2, 3));
			BOOL up = p[i].ma >= 0;

			if (tall >= 0.5) {
				[[UIBezierPath bezierPathWithRoundedRect:CGRectMake(plot.origin.x + slot * i + 1, up ? zero - tall : zero, wide,
				    tall) byRoundingCorners:up ? UIRectCornerTopLeft | UIRectCornerTopRight :
				    UIRectCornerBottomLeft | UIRectCornerBottomRight cornerRadii:corner] fill];
			}
		}
	} else {
		UIBezierPath *line = [UIBezierPath bezierPath];

		for (NSUInteger i = 0; i < count; i++) {
			CGPoint at = CGPointMake(plot.origin.x + (p[i].when - first) / span * plot.size.width,
			    bottom - p[i].percent / 100.0 * plot.size.height);

			/* (the clock set back, or a hole of more than a quarter of an hour: the line is broken there) */
			if (i == 0 || p[i].when < p[i - 1].when || p[i].when - p[i - 1].when > 900) {
				[line moveToPoint:at];
			} else {
				[line addLineToPoint:at];
			}
		}
		line.lineWidth = 2;
		line.lineJoinStyle = kCGLineJoinRound;
		[line stroke];
	}

	if (self.finger >= 0) {
		CGFloat x = MIN(MAX(self.finger, plot.origin.x), right - 1);
		double part = (x - plot.origin.x) / plot.size.width;
		NSUInteger nearest = 0;

		if (self.ofCurrent) {
			nearest = MIN((NSUInteger)(part * count), count - 1);
		} else {
			for (NSUInteger i = 1; i < count; i++) {
				if (fabs(p[i].when - first - part * span) < fabs(p[nearest].when - first - part * span)) {
					nearest = i;
				}
			}
		}
		[[UIColor.labelColor colorWithAlphaComponent:0.4] setFill];
		UIRectFillUsingBlendMode(CGRectMake(x, plot.origin.y, 1, plot.size.height), kCGBlendModeNormal);
		draw_text([NSString stringWithFormat:T(@"%@ · %u%% · %d mA · %u°C · ekran %u%% czasu", @"%@ · %u%% · %d mA · %u°C · screen on %u%%"),
		    [clock stringFromDate:[NSDate dateWithTimeIntervalSince1970:p[nearest].when]], p[nearest].percent, p[nearest].ma,
		    p[nearest].celsius, p[nearest].lit], 12, 13, -1, UIColor.labelColor, 12);
	}
}

@end

@interface WillowChartCell : PSTableCell
@property (nonatomic, retain) WillowChart *chart;
@end

@implementation WillowChartCell

- (instancetype)initWithStyle:(UITableViewCellStyle)style reuseIdentifier:(NSString *)reuse specifier:(PSSpecifier *)specifier
{
	if ((self = [super initWithStyle:style reuseIdentifier:reuse specifier:specifier])) {
		self.selectionStyle = UITableViewCellSelectionStyleNone;
		self.chart = [[WillowChart alloc] initWithFrame:self.contentView.bounds];
		self.chart.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
		[self.contentView addSubview:self.chart];
		[self fill:specifier];
	}
	return self;
}

- (void)fill:(PSSpecifier *)specifier
{
	NSUInteger count;

	self.chart.ofCurrent = [[specifier propertyForKey:@"willowCurrent"] boolValue];
	self.chart.points = kernel_data(@"willow_battery_history");
	count = self.chart.points.length / sizeof(struct battery_point);
	if (count > 0) {
		const struct battery_point *last = (const struct battery_point *)self.chart.points.bytes + count - 1;

		self.chart.accessibilityLabel = self.chart.ofCurrent ?
		    [NSString stringWithFormat:T(@"Wykres poboru prądu, ostatnio %d mA", @"Chart of the current, last %d mA"), last->ma] :
		    [NSString stringWithFormat:T(@"Wykres poziomu baterii, ostatnio %d procent", @"Chart of the battery's level, last %d percent"),
		    last->percent];
	}
	[self.chart setNeedsDisplay];
}

- (void)refreshCellContentsWithSpecifier:(PSSpecifier *)specifier
{
	[super refreshCellContentsWithSpecifier:specifier];
	self.textLabel.text = nil;
	[self fill:specifier];
}

@end

@interface WillowHistory : WillowText
@end

@implementation WillowHistory

- (NSString *)make
{
	NSData *data = kernel_data(@"willow_battery_history");
	const struct battery_point *p = data.bytes;
	NSMutableString *text = [NSMutableString stringWithString:T(@"kiedy        poziom     mA    mV  °C ekran ładow.\n",
	    @"when          level     mA    mV  °C   lit charger\n")];

	for (NSUInteger i = data.length / sizeof(*p); i-- > 0;) {
		char when[32];
		time_t at = p[i].when;

		strftime(when, sizeof(when), "%d.%m %H:%M", localtime(&at));
		[text appendFormat:@"%s    %3u%%  %5d  %4u  %2u  %3u%% %@\n", when, p[i].percent, p[i].ma, p[i].mv, p[i].celsius, p[i].lit,
		    p[i].charger ? T(@"tak", @"yes") : @"–"];
	}
	return text;
}

- (BOOL)startsAtEnd
{
	return NO;
}

@end

@interface WillowBattery : WillowPage
@end

@implementation WillowBattery

- (PSSpecifier *)chart:(BOOL)ofCurrent
{
	PSSpecifier *s = [PSSpecifier preferenceSpecifierNamed:@"" target:self set:NULL get:NULL detail:Nil cell:PSStaticTextCell edit:Nil];

	[s setProperty:WillowChartCell.class forKey:@"cellClass"];
	[s setProperty:@(ofCurrent) forKey:@"willowCurrent"];
	[s setProperty:@170 forKey:@"willowHeight"];
	[s setProperty:@170 forKey:@"height"];
	s.identifier = ofCurrent ? @"willow-chart-current" : @"willow-chart-level";
	return s;
}

- (NSArray *)rows
{
	NSMutableArray *rows = [NSMutableArray array];

	self.title = T(@"Bateria", @"Battery");
	[rows addObject:[self group:nil footer:T(@"Punkt co 5 minut, do 48 godzin wstecz, od uruchomienia telefonu. Przytrzymaj palec na wykresie, aby odczytać chwilę.",
	    @"A point every 5 minutes, up to 48 hours back, since the phone was started. Hold a finger on a chart to read a moment.")]];
	[rows addObject:[self chart:NO]];
	[rows addObject:[self chart:YES]];
	[rows addObject:[self link:T(@"Historia w tabeli", @"The history as a table") to:WillowHistory.class]];

	[rows addObject:[self group:T(@"Teraz", @"Now") footer:T(@"Prąd i ładunek mierzy układ ładowania telefonu (PMI632). Poziom jest liczony z ładunku od startu, więc po kilku godzinach może odjechać o kilka procent.",
	    @"The current and the charge are measured by the phone's charging chip (PMI632). The level is counted from the charge since the start, so after hours it may be off by a few percent.")]];
	[rows addObject:[self live:T(@"Poziom", @"Level") says:^{
		return [NSString stringWithFormat:@"%ld%%", kernel_number(@"battery_soc", 0)]; }]];
	[rows addObject:[self live:T(@"Stan", @"State") says:^{ return battery_state(); }]];
	[rows addObject:[self live:T(@"Prąd (średnia z minuty)", @"Current (a minute's average)") says:^{ return battery_flow(); }]];
	[rows addObject:[self live:T(@"Napięcie", @"Voltage") says:^{
		return [NSString stringWithFormat:@"%.3f V", kernel_number(@"battery_voltage_mv", 0) / 1000.0]; }]];
	[rows addObject:[self live:T(@"Napięcie bez obciążenia", @"Voltage without load") says:^NSString *{
		long mv = kernel_number(@"willow_battery_ocv_mv", -1);

		return mv > 0 ? [NSString stringWithFormat:@"%.3f V", mv / 1000.0] : @"–"; }]];
	[rows addObject:[self live:T(@"Temperatura", @"Temperature") says:^{
		return [NSString stringWithFormat:@"%ld °C", kernel_number(@"battery_temperature_c", 0)]; }]];
	[rows addObject:[self live:T(@"Ładunek", @"Charge") says:^NSString *{
		long mah = kernel_number(@"willow_battery_charge_mah", -1);

		return mah >= 0 ? [NSString stringWithFormat:T(@"%ld z %ld mAh", @"%ld of %ld mAh"), mah,
		    kernel_number(@"willow_battery_full_mah", -1)] : @"–"; }]];
	[rows addObject:[self live:T(@"Limit ładowarki", @"The charger's limit") says:^NSString *{
		long regs = kernel_number(@"battery_charger_regs", 0);

		return kernel_number(@"battery_charger_present", 0) ? [NSString stringWithFormat:@"%ld mA", (regs >> 8 & 0xff) * 50] : @"–"; }]];

	[rows addObject:[self group:T(@"Od odłączenia ładowarki", @"Since the charger was pulled") footer:nil]];
	[rows addObject:[self live:T(@"Czas na baterii", @"Time on battery") says:^NSString *{
		long s = kernel_number(@"willow_battery_since_s", 0);

		return s > 0 ? duration(s) : @"–"; }]];
	[rows addObject:[self live:T(@"Ekran włączony", @"Screen on") says:^NSString *{
		long s = kernel_number(@"willow_battery_lit_s", 0);

		return s > 0 ? [NSString stringWithFormat:@"%@ · %ld mA", duration(s), kernel_number(@"willow_battery_lit_ma", 0)] : @"–"; }]];
	[rows addObject:[self live:T(@"Ekran zgaszony", @"Screen off") says:^NSString *{
		long s = kernel_number(@"willow_battery_dark_s", 0);

		return s > 0 ? [NSString stringWithFormat:@"%@ · %ld mA", duration(s), kernel_number(@"willow_battery_dark_ma", 0)] : @"–"; }]];
	[rows addObject:[self live:T(@"Wystarczy jeszcze na", @"Will last another") says:^NSString *{
		long m = kernel_number(@"willow_battery_left_min", -1);

		return m >= 0 ? [@"≈ " stringByAppendingString:duration(m * 60)] : T(@"za wcześnie", @"too early to say"); }]];
	return rows;
}

@end

/* ---- the governors ---- */

/* kern.redwood.willow_cpu_spent and its like: "288 1234.5" a line, MHz and seconds */
static NSArray<NSArray<NSString *> *> *
spent(NSString *name)
{
	NSMutableArray *rows = [NSMutableArray array];
	NSArray *lines = [text_of(kernel_data(name)) componentsSeparatedByString:@"\n"];
	double all = 0;

	for (NSString *line in lines) {
		NSArray<NSString *> *parts = [line componentsSeparatedByString:@" "];

		all += parts.count == 2 ? parts[1].doubleValue : 0;
	}
	for (NSString *line in lines) {
		NSArray<NSString *> *parts = [line componentsSeparatedByString:@" "];

		if (parts.count == 2) {
			[rows addObject:@[[parts[0] stringByAppendingString:@" MHz"], [NSString stringWithFormat:@"%.1f%% · %@",
			    all > 0 ? parts[1].doubleValue * 100 / all : 0, duration((long)parts[1].doubleValue)]]];
		}
	}
	return rows;
}

@interface WillowProcessor : WillowPage
@end

@implementation WillowProcessor

- (NSArray *)rows
{
	NSMutableArray *rows = [NSMutableArray array];

	self.title = T(@"Procesor", @"Processor");
	[rows addObject:[self group:nil footer:T(@"Automatyczny: od razu szybko, gdy jest praca, i wolniej, gdy jej nie ma. Zaczyna 90 sekund po starcie.",
	    @"Automatic: fast at once when there is work, slower when there is none. It starts 90 seconds after the phone does.")]];
	[rows addObject:[self choice:@"Governor" name:@"willow_cpu" values:@[@0, @1, @2, @3, @4, @5]
	    titles:@[T(@"Automatyczny", @"Automatic"), T(@"Zawsze maksimum", @"Always the top"),
	    T(@"Automatyczny z limitem baterii", @"Automatic, battery's limit"), T(@"Oszczędny", @"Saving"), T(@"Ostrożny", @"Careful"),
	    T(@"Płynny", @"Smooth")]
	    about:T(@"Automatyczny: skok na limit przy 60% zajętości, w dół stopniami przy 30%.\n\nAutomatyczny z limitem baterii: to samo, ale limit baterii obowiązuje też na ładowarce.\n\nOszczędny: po jednym stopniu, dopiero przy 85%, najwyżej 1017 MHz.\n\nOstrożny: po jednym stopniu w obie strony.\n\nPłynny: przyspiesza już przy 40%, zwalnia późno, z włączonym ekranem nie schodzi poniżej 1017 MHz.",
	    @"Automatic: to the limit at once at 60% busy, down in steps at 30%.\n\nAutomatic, battery's limit: the same, with the battery's limit on a charger too.\n\nSaving: one step at a time and only at 85%, 1017 MHz at most.\n\nCareful: one step at a time both ways.\n\nSmooth: faster from 40% on, slower late, not below 1017 MHz with the screen on.")
	    trial:NO]];

	[rows addObject:[self group:T(@"Limity", @"Limits") footer:T(@"Tryb niskiego zużycia energii w iOS (Ustawienia > Bateria) dodatkowo ogranicza rdzenie do 1305 MHz, grafikę do połowy i pamięć do 1017 MHz.",
	    @"iOS's Low Power Mode (Settings > Battery) holds the cores at 1305 MHz, the GPU at half and the memory at 1017 MHz on top of this.")]];
	[rows addObject:[self choice:T(@"Limit na baterii", @"Limit on battery") name:@"willow_cpu_battery_mhz"
	    values:@[@864, @1018, @1305, @1420, @1612, @1804] titles:@[@"864 MHz", @"1017 MHz", @"1305 MHz", @"1420 MHz", @"1612 MHz",
	    @"1804 MHz"] about:nil trial:NO]];
	[rows addObject:[self choice:T(@"Limit przy zgaszonym ekranie", @"Limit with the screen off") name:@"willow_cpu_dark_mhz"
	    values:@[@614, @864, @1018, @1305] titles:@[@"614 MHz", @"864 MHz", @"1017 MHz", @"1305 MHz"] about:nil trial:NO]];
	[rows addObject:[self toggle:T(@"Szybciej po dotknięciu", @"Faster after a touch") name:@"willow_touch_boost" trial:NO]];
	[rows addObject:[self toggle:T(@"Usypiaj duże rdzenie bez ekranu", @"Big cores rest, screen off") name:@"willow_dark_cores" trial:NO]];

	[rows addObject:[self group:T(@"Teraz", @"Now") footer:nil]];
	[rows addObject:[self live:T(@"Małe rdzenie", @"Small cores") says:^{ return megahertz(kernel_number(@"willow_cpu_mhz", 0)); }]];
	[rows addObject:[self live:T(@"Duże rdzenie", @"Big cores") says:^{
		return kernel_number(@"willow_cpu_parked", 0) ? T(@"śpią", @"resting") : megahertz(kernel_number(@"willow_cpu_gold_mhz", 0)); }]];
	[rows addObject:[self live:T(@"Najbardziej zajęty rdzeń", @"The busiest core") says:^{
		return [NSString stringWithFormat:@"%ld%%", kernel_number(@"willow_cpu_busy", 0)]; }]];

	[rows addObject:[self group:T(@"Czas na taktowaniach (małe rdzenie)", @"Time at each speed (small cores)") footer:nil]];
	for (NSArray *row in spent(@"willow_cpu_spent")) {
		[rows addObject:[self fixed:row[0] says:row[1]]];
	}
	return rows;
}

@end

@interface WillowGraphics : WillowPage
@end

@implementation WillowGraphics

- (NSArray *)rows
{
	NSMutableArray *rows = [NSMutableArray array];
	NSArray *modes = @[T(@"Automatyczny", @"Automatic"), T(@"Zawsze maksimum", @"Always the top"), T(@"Oszczędny", @"Saving")];

	self.title = T(@"Grafika i pamięć", @"Graphics and memory");
	[rows addObject:[self group:nil footer:T(@"Oszczędny: grafika najwyżej na połowie taktowania, pamięć najwyżej na 1017 MHz.",
	    @"Saving: the GPU at half its speed at most, the memory at 1017 MHz at most.")]];
	[rows addObject:[self choice:T(@"Grafika", @"Graphics") name:@"willow_gpu" values:@[@0, @1, @2] titles:modes about:nil trial:NO]];
	[rows addObject:[self choice:T(@"Pamięć RAM", @"Memory") name:@"willow_ddr" values:@[@0, @1, @2] titles:modes about:nil trial:NO]];

	[rows addObject:[self group:T(@"Pamięć w spoczynku", @"The memory at rest") footer:T(@"Gdy nic się nie rysuje i rdzenie mają mało pracy. Im niżej, tym mniej prądu.",
	    @"When nothing is drawn and the cores have little to do. The lower, the less current.")]];
	[rows addObject:[self choice:T(@"Ekran włączony", @"Screen on") name:@"willow_ddr_lit_mhz" values:@[@451, @547, @681, @768, @1017, @1804]
	    titles:@[@"451 MHz", @"547 MHz", @"681 MHz", @"768 MHz", @"1017 MHz", @"1804 MHz"] about:nil trial:NO]];
	[rows addObject:[self choice:T(@"Ekran zgaszony", @"Screen off") name:@"willow_ddr_dark_mhz" values:@[@400, @547, @1017, @1804]
	    titles:@[@"400 MHz", @"547 MHz", @"1017 MHz", @"1804 MHz"] about:nil trial:NO]];

	[rows addObject:[self group:T(@"Teraz", @"Now") footer:nil]];
	[rows addObject:[self live:T(@"Grafika", @"Graphics") says:^{
		return [NSString stringWithFormat:@"%@ · %ld%%", megahertz(kernel_number(@"willow_gpu_mhz", 0)), kernel_number(@"willow_gpu_busy", 0)]; }]];
	[rows addObject:[self live:T(@"Pamięć RAM", @"Memory") says:^{ return megahertz(kernel_number(@"willow_ddr_mhz", 0)); }]];
	[rows addObject:[self live:T(@"Poziom napięcia szyn", @"The rails' level") says:^NSString *{
		long level = kernel_number(@"willow_rail_now", 0);

		return level >= 416 ? @"TURBO_L1" : level >= 384 ? @"TURBO" : level >= 320 ? @"NOM_L1" : level >= 256 ? @"NOM" :
		    level >= 192 ? @"SVS_L1" : level > 0 ? @"SVS" : @"–"; }]];
	[rows addObject:[self live:T(@"Zmian od startu", @"Changes since the start") says:^{
		return [NSString stringWithFormat:@"%ld", kernel_number(@"willow_power_changes", 0)]; }]];

	[rows addObject:[self group:T(@"Czas na taktowaniach: grafika", @"Time at each speed: graphics") footer:nil]];
	for (NSArray *row in spent(@"willow_gpu_spent")) {
		[rows addObject:[self fixed:row[0] says:row[1]]];
	}
	[rows addObject:[self group:T(@"Czas na taktowaniach: pamięć", @"Time at each speed: memory") footer:nil]];
	for (NSArray *row in spent(@"willow_ddr_spent")) {
		[rows addObject:[self fixed:row[0] says:row[1]]];
	}
	return rows;
}

@end

@interface WillowTrials : WillowPage
@end

@implementation WillowTrials

- (NSArray *)rows
{
	NSMutableArray *rows = [NSMutableArray array];

	self.title = T(@"Eksperymentalne", @"Trials");
	[rows addObject:[self group:nil footer:T(@"Nie było jeszcze sprawdzone na telefonie i może go zawiesić. Wtedy przytrzymaj włącznik: po restarcie te ustawienia same wracają do zwykłych.",
	    @"Not tried on the phone yet, and may hang it. Then hold the power key: after the restart these settings are back to the usual by themselves.")]];
	[rows addObject:[self toggle:T(@"Bez obrazu przy zgaszonym ekranie", @"No picture read, screen off") name:@"willow_scanout" trial:YES]];
	[rows addObject:[self choice:T(@"Najniższe napięcie szyn", @"Lowest rail level") name:@"willow_rail" values:@[@256, @192, @128]
	    titles:@[T(@"NOM (zwykłe)", @"NOM (the usual)"), @"SVS_L1", @"SVS"]
	    about:T(@"Napięcie wspólne dla grafiki, ekranu i pamięci flash. Niżej znaczy mniej prądu, ale nikt jeszcze nie sprawdził, czy wszystko to wytrzyma.",
	    @"The voltage shared by the GPU, the screen and the storage. Lower takes less current, but nobody has tried yet whether all of it bears that.") trial:YES]];
	[rows addObject:[self group:nil footer:nil]];
	[rows addObject:[self live:T(@"Obraz przy zgaszonym ekranie", @"The picture, screen off") says:^NSString *{
		return kernel_number(@"willow_scanout_state", 0) < 0 ? T(@"nie da się wyłączyć", @"cannot be stopped") :
		    kernel_number(@"willow_scanout", 0) == 1 ? T(@"będzie wyłączany", @"will be stopped") : T(@"czytany jak zwykle", @"read as usual"); }]];
	return rows;
}

@end

/* ---- the logs ---- */

@interface WillowLogs : WillowPage
@end

@implementation WillowLogs

- (NSArray *)rows
{
	NSMutableArray *rows = [NSMutableArray array];
	NSFileManager *files = NSFileManager.defaultManager;
	NSArray *names = [[files contentsOfDirectoryAtPath:LOGS_DIR error:NULL] sortedArrayUsingComparator:^(NSString *a, NSString *b) {
		return [b compare:a options:NSNumericSearch]; }];
	NSNumber *kept = settings_read()[@"logs_keep"] ?: @20;
	NSMutableArray *values = [@[@0, @5, @10, @20, @50, @200] mutableCopy];
	NSMutableArray *titles = [@[T(@"Nie zapisuj", @"Keep none"), @"5", @"10", @"20", @"50", @"200"] mutableCopy];
	PSSpecifier *keep;

	self.title = T(@"Logi", @"Logs");
	[rows addObject:[self group:T(@"Ten przebieg", @"This run") footer:nil]];
	[rows addObject:[self link:T(@"Log jądra na żywo", @"The kernel's log now") to:WillowText.class]];
	[rows addObject:[self button:T(@"Zapisz kopię teraz", @"Save a copy now") does:@selector(saveNow)]];

	[rows addObject:[self group:T(@"Historia", @"History") footer:T(@"Przebieg to czas od włączenia do wyłączenia albo restartu. Loader odkłada na flashu logi 31 ostatnich, zanim nowy start cokolwiek nadpisze, a iOS robi z nich pliki tutaj. Dopóki dane iOS są w RAM, zostaje najwyżej 5.",
	    @"A run is the time from one start to the next. The loader puts the logs of the last 31 away on the flash before a new start overwrites anything, and iOS makes files of them here. While iOS's data are in the memory, 5 at most are kept.")]];
	keep = [PSSpecifier preferenceSpecifierNamed:T(@"Ile przebiegów trzymać", @"How many runs to keep") target:self
	    set:@selector(setKeep:specifier:) get:@selector(keep:) detail:PSListItemsController.class cell:PSLinkListCell edit:Nil];
	if (![values containsObject:kept]) {
		[values addObject:kept];
		[titles addObject:kept.stringValue];
	}
	[keep setValues:values titles:titles];
	[rows addObject:keep];

	[rows addObject:[self group:T(@"Zapisane przebiegi", @"Runs kept") footer:nil]];
	for (NSString *name in names) {
		NSString *path = [LOGS_DIR stringByAppendingPathComponent:name], *title;
		NSDictionary *about;
		PSSpecifier *s;

		if ([name hasPrefix:@"."] || ![name hasSuffix:@".txt"]) {
			continue;
		}
		about = [files attributesOfItemAtPath:path error:NULL];
		title = [name hasPrefix:@"run-"] ? [NSString stringWithFormat:@"%ld", (long)[name substringFromIndex:4].integerValue] :
		    T(@"kopia", @"copy");
		title = [NSString stringWithFormat:@"%@ · %@ · %@%@", title, day_and_time(about.fileModificationDate), megabytes(about.fileSize),
		    [name containsString:@"-panic"] ? T(@" · panika", @" · panic") : @""];
		s = [self link:title to:WillowText.class];
		[s setProperty:path forKey:@"willowPath"];
		s.identifier = name;
		[rows addObject:s];
	}
	[rows addObject:[self group:nil footer:LOGS_DIR]];
	[rows addObject:[self button:T(@"Usuń wszystkie zapisane", @"Delete all of them") does:@selector(deleteAll)]];
	return rows;
}

- (id)keep:(__unused PSSpecifier *)specifier
{
	return settings_read()[@"logs_keep"] ?: @20;
}

- (void)setKeep:(NSNumber *)value specifier:(__unused PSSpecifier *)specifier
{
	setting_keep(@"logs_keep", value.integerValue);
}

- (void)viewWillAppear:(BOOL)animated
{
	[super viewWillAppear:animated];
	if (_specifiers != nil && !self.isMovingToParentViewController) {
		[self again];           /* (back from a log that may have been deleted) */
	}
}

- (void)saveNow
{
	NSData *data = kernel_data(@"willow_log");
	NSDateFormatter *formatter = [NSDateFormatter new];
	NSError *error = nil;
	NSString *path;

	formatter.locale = [NSLocale localeWithLocaleIdentifier:@"en_US_POSIX"];
	formatter.dateFormat = @"yyyyMMdd-HHmmss";
	path = [LOGS_DIR stringByAppendingFormat:@"/copy-%@.txt", [formatter stringFromDate:NSDate.date]];
	[NSFileManager.defaultManager createDirectoryAtPath:LOGS_DIR withIntermediateDirectories:YES attributes:nil error:NULL];
	if (data == nil || ![data writeToFile:path options:NSDataWritingAtomic error:&error]) {
		[self tell:T(@"Nie zapisano", @"Not saved") text:error.localizedDescription];
		return;
	}
	[self again];
}

- (void)deleteAll
{
	[self ask:T(@"Usunąć wszystkie zapisane logi?", @"Delete all the logs kept?") text:T(@"Tego nie da się cofnąć.", @"This cannot be undone.")
	    yes:T(@"Usuń", @"Delete") then:^{
		NSFileManager *files = NSFileManager.defaultManager;

		for (NSString *name in [files contentsOfDirectoryAtPath:LOGS_DIR error:NULL]) {
			if ([name hasSuffix:@".txt"]) {
				[files removeItemAtPath:[LOGS_DIR stringByAppendingPathComponent:name] error:NULL];
			}
		}
		[self again];
	}];
}

@end

/* ---- the cameras ---- */

@interface WillowCameras : WillowPage
@end

@implementation WillowCameras

- (NSArray *)rows
{
	NSMutableArray *rows = [NSMutableArray array];

	self.title = T(@"Kamery", @"Cameras");
	[rows addObject:[self group:T(@"Czujniki", @"Sensors") footer:T(@"Aparat jeszcze nie działa. Tu widać, co w tym przebiegu znalazła ostatnia próba sterownika WillowCam. Próby uruchamia się z komputera.",
	    @"The camera does not work yet. This is what the WillowCam driver's last probe of this run found. Probes are started from a computer.")]];
	/* a line each: what, a tab, what was found */
	for (NSString *line in [text_of(kernel_data(@"willow_cam_found")) componentsSeparatedByString:@"\n"]) {
		NSArray *parts = [line componentsSeparatedByString:@"\t"];

		if (parts.count >= 2) {
			[rows addObject:[self fixed:parts[0] says:parts[1]]];
		}
	}
	if (rows.count == 1) {
		[rows addObject:[self fixed:T(@"W tym przebiegu nie szukano", @"No probe in this run") says:@""]];
	}
	return rows;
}

@end

/* ---- where the next restart goes ---- */

@interface WillowRestart : WillowPage
@end

@implementation WillowRestart

- (NSArray *)rows
{
	self.title = T(@"Następny restart", @"Next restart");
	return @[
		[self group:nil footer:T(@"Wybór działa na jeden restart.", @"The choice is for one restart.")],
		[self choice:T(@"Uruchom potem", @"Then start") name:@"reboot_to" values:@[@0, @3]
		    titles:@[@"iOS", @"OrangeFox (recovery)"] about:nil trial:YES],
		[self group:nil footer:nil],
		[self button:T(@"Uruchom ponownie teraz", @"Restart now") does:@selector(restart)],
	];
}

- (void)restart
{
	[self ask:T(@"Uruchomić telefon ponownie?", @"Restart the phone?") text:nil yes:T(@"Uruchom ponownie", @"Restart") then:^{
		Class service = NSClassFromString(@"FBSSystemService");
		id shared = [service respondsToSelector:@selector(sharedService)] ? [(id)service sharedService] : nil;

		if ([shared respondsToSelector:@selector(reboot)]) {
			[shared reboot];
		} else {
			[self tell:T(@"Nie udało się", @"That did not work") text:nil];
		}
	}];
}

@end

/* ---- the first page ---- */

/* each setting of these pages as the kernel starts with it */
static NSDictionary<NSString *, NSNumber *> *
defaults(void)
{
	return @{ @"willow_cpu": @0, @"willow_cpu_battery_mhz": @1420, @"willow_cpu_dark_mhz": @1018, @"willow_touch_boost": @1,
	    @"willow_dark_cores": @1, @"willow_gpu": @0, @"willow_ddr": @0, @"willow_ddr_lit_mhz": @547, @"willow_ddr_dark_mhz": @400,
	    @"willow_touch_hz": @0, @"willow_scanout": @0, @"willow_rail": @256 };
}

static NSArray<NSDictionary<NSString *, NSNumber *> *> *
profiles(void)
{
	return @[
		@{ @"willow_cpu": @3, @"willow_gpu": @2, @"willow_ddr": @2 },
		@{ @"willow_cpu": @0, @"willow_gpu": @0, @"willow_ddr": @0 },
		@{ @"willow_cpu": @5, @"willow_gpu": @0, @"willow_ddr": @0 },
		@{ @"willow_cpu": @1, @"willow_gpu": @1, @"willow_ddr": @1 },
	];
}

static NSNumber *
profile_now(void)
{
	NSUInteger at = 0;

	for (NSDictionary<NSString *, NSNumber *> *profile in profiles()) {
		BOOL same = YES;

		for (NSString *name in profile) {
			same = same && kernel_number(name, 0) == profile[name].integerValue;
		}
		if (same) {
			break;
		}
		at++;
	}
	return @(at);                   /* (one past the last: the owner's own) */
}

/* what is being done to the phone from the computer (kern.redwood.willow_note, set with "willowd note TEXT") */
static NSString *
work_note(void)
{
	NSData *data = kernel_data(@"willow_note");
	NSString *note = data.length > 1 ? [[NSString alloc] initWithData:data encoding:NSUTF8StringEncoding] : nil;

	return [note stringByTrimmingCharactersInSet:[NSCharacterSet characterSetWithCharactersInString:@"\0 \n"]] ?: @"";
}

static NSString *
cable_state(void)
{
	long again = kernel_number(@"willow_usb_restarts", 0);
	NSString *state;

	switch (kernel_number(@"willow_usb_state", -1)) {
	case 0: state = T(@"wyłączona, tylko ładowanie", @"off, charging only"); break;
	case 1: state = T(@"bez komputera", @"no computer"); break;
	case 2: state = T(@"łączy się", @"connecting"); break;
	case 3: state = T(@"połączony z komputerem", @"connected to a computer"); break;
	default: return @"–";
	}
	return again > 0 ? [state stringByAppendingFormat:T(@" (naprawiona %ld×)", @" (repaired %ld×)"), again] : state;
}

@interface WillowMain : WillowPage
@property (nonatomic, retain) NSString *note;
@end

@implementation WillowMain

- (void)refresh
{
	if (![work_note() isEqualToString:self.note ?: @""] && !self.table.isDragging) {
		[self again];                   /* (the note stands below the group, which only comes anew) */
		return;
	}
	[super refresh];
}

- (NSArray *)rows
{
	NSMutableArray *rows = [NSMutableArray array];
	PSSpecifier *profile;
	struct statfs var;
	uint64_t memory = 0;
	size_t length = sizeof(memory);

	self.title = @"HackiOS Willow";
	self.note = work_note();
	if (self.note.length) {                 /* (only while something is being done to the phone) */
		[rows addObject:[self group:T(@"Vibeowanie", @"Vibing") footer:self.note]];
		[rows addObject:[self live:T(@"Teraz", @"Now") says:^{ return T(@"pracuje", @"at work"); }]];
	}
	[rows addObject:[self group:T(@"Kabel USB", @"USB cable") footer:nil]];
	[rows addObject:[self toggle:T(@"Komunikacja USB", @"USB connection") name:@"willow_usb" trial:YES]];
	[rows addObject:[self live:T(@"Kabel", @"Cable") says:^{ return cable_state(); }]];
	[rows addObject:[self group:T(@"Bateria", @"Battery") footer:T(@"Przy wyłączonej komunikacji USB telefon się ładuje, ale komputer go nie widzi. Po restarcie włącza się sama.",
	    @"With the USB connection off the phone charges, but the computer does not see it. A restart turns it on again.")]];
	[rows addObject:[self live:T(@"Poziom", @"Level") says:^{
		return [NSString stringWithFormat:@"%ld%% · %@", kernel_number(@"battery_soc", 0), battery_state()]; }]];
	[rows addObject:[self live:T(@"Prąd", @"Current") says:^{ return battery_flow(); }]];
	[rows addObject:[self link:T(@"Szczegóły i historia", @"Details and history") to:WillowBattery.class]];

	[rows addObject:[self group:T(@"Wydajność", @"Performance") footer:T(@"Profil ustawia naraz procesor, grafikę i pamięć. Działa od razu i po restarcie.",
	    @"A profile sets the processor, the graphics and the memory at once. It holds now and after a restart.")]];
	profile = [PSSpecifier preferenceSpecifierNamed:T(@"Profil", @"Profile") target:self set:@selector(setProfile:specifier:)
	    get:@selector(profile:) detail:PSListItemsController.class cell:PSLinkListCell edit:Nil];
	[profile setValues:@[@0, @1, @2, @3, @4] titles:@[T(@"Oszczędny", @"Saving"), T(@"Zrównoważony", @"Balanced"),
	    T(@"Płynny", @"Smooth"), T(@"Maksimum", @"Maximum"), T(@"Własny", @"Own")]];
	[rows addObject:profile];
	[rows addObject:[self link:T(@"Procesor", @"Processor") to:WillowProcessor.class]];
	[rows addObject:[self link:T(@"Grafika i pamięć", @"Graphics and memory") to:WillowGraphics.class]];
	[rows addObject:[self choice:T(@"Odczyt dotyku", @"Touch readings") name:@"willow_touch_hz" values:@[@0, @60, @120, @180]
	    titles:@[T(@"100 na sekundę", @"100 a second"), T(@"60 na sekundę", @"60 a second"), T(@"120 na sekundę", @"120 a second"),
	    T(@"180 na sekundę", @"180 a second")] about:nil trial:NO]];

	[rows addObject:[self group:T(@"System", @"System") footer:nil]];
	[rows addObject:[self link:T(@"Logi", @"Logs") to:WillowLogs.class]];
	[rows addObject:[self link:T(@"Kamery", @"Cameras") to:WillowCameras.class]];
	[rows addObject:[self link:T(@"Następny restart", @"Next restart") to:WillowRestart.class]];
	[rows addObject:[self link:T(@"Eksperymentalne", @"Trials") to:WillowTrials.class]];

	[rows addObject:[self group:T(@"Telefon", @"Phone") footer:nil]];
	if (statfs("/private/var", &var) == 0) {
		[rows addObject:[self fixed:T(@"Dane iOS", @"iOS's data") says:strcmp(var.f_fstypename, "hfs") == 0 ?
		    [NSString stringWithFormat:T(@"na flashu, wolne %.1f GB", @"on the flash, %.1f GB free"),
		    (double)var.f_bavail * var.f_bsize / 1e9] : T(@"w RAM", @"in the memory")]];
	}
	(void)sysctlbyname("hw.memsize", &memory, &length, NULL, 0);
	[rows addObject:[self fixed:@"RAM" says:[NSString stringWithFormat:@"%llu MB", memory >> 20]]];
	[rows addObject:[self live:T(@"Włączony od", @"Running for") says:^NSString *{
		return duration((long)NSProcessInfo.processInfo.systemUptime); }]];
	[rows addObject:[self button:T(@"Sprawdź wibracje", @"Try the vibration") does:@selector(vibrate)]];

	[rows addObject:[self group:nil footer:@"HackiOS · Redmi Note 8T (willow)\ngithub.com/PanS4ge/hakios-willow"]];
	[rows addObject:[self button:T(@"Przywróć domyślne", @"Back to the defaults") does:@selector(reset)]];
	return rows;
}

- (id)profile:(__unused PSSpecifier *)specifier
{
	return profile_now();
}

- (void)setProfile:(NSNumber *)value specifier:(__unused PSSpecifier *)specifier
{
	if (value.unsignedIntegerValue < profiles().count) {
		NSDictionary<NSString *, NSNumber *> *profile = profiles()[value.unsignedIntegerValue];

		for (NSString *name in profile) {
			if (kernel_set(name, profile[name].integerValue)) {
				setting_keep(name, profile[name].integerValue);
			}
		}
	}
}

- (void)vibrate
{
	kernel_set(@"willow_vibrate", 200);
}

- (void)reset
{
	[self ask:T(@"Przywrócić domyślne?", @"Back to the defaults?") text:T(@"Logi zostają.", @"The logs stay.") yes:T(@"Przywróć", @"Reset") then:^{
		NSMutableDictionary *all = settings_read();

		for (NSString *name in defaults()) {
			kernel_set(name, defaults()[name].integerValue);
			[all removeObjectForKey:name];
		}
		settings_write(all);
		[self again];
	}];
}

@end

/* ---- the entry in the root list ---- */

#define ROOT_GROUP      @"WILLOW_GROUP"
#define ROOT_LINK       @"WILLOW"

static NSArray *(*root_specifiers)(id, SEL);
static void (*root_did_appear)(id, SEL, BOOL);

static UIImage *
root_icon(void)
{
	UIGraphicsImageRenderer *renderer = [[UIGraphicsImageRenderer alloc] initWithSize:CGSizeMake(29, 29)];

	return [renderer imageWithActions:^(__unused UIGraphicsImageRendererContext *context) {
		UIImage *leaf = [[UIImage systemImageNamed:@"leaf.fill"
		    withConfiguration:[UIImageSymbolConfiguration configurationWithPointSize:15 weight:UIImageSymbolWeightMedium]]
		    imageWithTintColor:UIColor.whiteColor renderingMode:UIImageRenderingModeAlwaysOriginal];

		[UIColor.systemGreenColor setFill];
		[[UIBezierPath bezierPathWithRoundedRect:CGRectMake(0, 0, 29, 29) cornerRadius:6.5] fill];
		[leaf drawAtPoint:CGPointMake((29 - leaf.size.width) / 2, (29 - leaf.size.height) / 2)];
	}];
}

static NSArray *
root_rows(id controller)
{
	PSSpecifier *group = [PSSpecifier groupSpecifierWithName:@""];
	PSSpecifier *link = [PSSpecifier preferenceSpecifierNamed:@"HackiOS Willow" target:controller set:NULL get:NULL detail:WillowMain.class
	    cell:PSLinkCell edit:Nil];

	group.identifier = ROOT_GROUP;
	link.identifier = ROOT_LINK;
	[link setProperty:root_icon() forKey:@"iconImage"];
	return @[group, link];
}

static NSUInteger
root_place(NSArray *all)
{
	return [all indexOfObjectPassingTest:^BOOL(PSSpecifier *s, __unused NSUInteger i, __unused BOOL *stop) {
		return [s.identifier isEqualToString:ROOT_LINK]; }];
}

static NSArray *
willow_root_specifiers(id self, SEL command)
{
	NSArray *all = root_specifiers(self, command);

	if (all.count > 0 && root_place(all) == NSNotFound) {
		@try {
			NSMutableArray *more = [all mutableCopy];

			[more addObjectsFromArray:root_rows(self)];
			[self setValue:more forKey:@"_specifiers"];
			all = more;
		} @catch (NSException *e) {
			say([NSString stringWithFormat:@"the entry could not be added: %@", e.reason]);
		}
	}
	return all;
}

/* the applications' own entries come later and go to the end: ours is then taken out and put behind them */
static void
root_to_the_end(PSListController *root)
{
	NSArray *all = root.specifiers;
	NSUInteger at = root_place(all);

	if (at == NSNotFound || at == 0 || at + 1 == all.count) {
		return;
	}
	@try {
		NSArray *ours = [all subarrayWithRange:NSMakeRange(at - 1, 2)];

		[root removeContiguousSpecifiers:ours];
		[root addSpecifiersFromArray:ours];
	} @catch (NSException *e) {
		say([NSString stringWithFormat:@"the entry could not be moved to the end: %@", e.reason]);
	}
}

static void
willow_root_did_appear(PSListController *self, SEL command, BOOL animated)
{
	__weak PSListController *root = self;

	root_did_appear(self, command, animated);
	for (int quarters = 1; quarters <= 16; quarters *= 2) {
		dispatch_after(dispatch_time(DISPATCH_TIME_NOW, quarters * (int64_t)NSEC_PER_SEC / 4), dispatch_get_main_queue(), ^{
			PSListController *still = root;

			if (still != nil && still.view.window != nil) {
				root_to_the_end(still);
			}
		});
	}
}

/* `ours' in place of the class's method, and what was there: its own, or its parent's (then ours is this class's alone) */
static IMP
take_over(Class class, SEL command, IMP ours)
{
	Method method = class_getInstanceMethod(class, command);
	IMP was = method_getImplementation(method);

	if (!class_addMethod(class, command, ours, method_getTypeEncoding(method))) {
		method_setImplementation(method, ours);
	}
	return was;
}

static void
root_hook(void)
{
	static BOOL done;
	Class root = objc_getClass("PSUIPrefsListController");

	if (done || root == Nil || class_getInstanceMethod(root, @selector(specifiers)) == NULL) {
		return;
	}
	done = YES;
	root_specifiers = (NSArray *(*)(id, SEL))take_over(root, @selector(specifiers), (IMP)willow_root_specifiers);
	root_did_appear = (void (*)(id, SEL, BOOL))take_over(root, @selector(viewDidAppear:), (IMP)willow_root_did_appear);
	say(@"the entry Willow is at the end of Settings");
}

/*
 * iPhone Storage and About: the size of the phone's flash. StorageData asks MobileGestalt for it (DiskUsage), has no
 * answer on this port and takes 1 GB, so the bar said "1 GB of 1 GB Used" beside a volume of 85 (2026-12-16). As on an
 * iPhone it is the size the phone is sold with, the next power of two above the volume: what is not the volume's --
 * Android, its data, iOS itself -- is in use, and the page counts it as System Data.
 */
@interface NSObject (WillowStorage)
- (instancetype)initWithTotal:(int64_t)total free:(int64_t)free purgeable:(int64_t)purgeable;
@end

static int64_t
flash_size(id self, SEL command)
{
	struct statfs var;
	int64_t gigabytes = 1;

	(void)self;
	(void)command;
	if (statfs("/private/var", &var) != 0) {
		return 0;
	}
	while (gigabytes * 1000000000 < (int64_t)(var.f_blocks * var.f_bsize)) {
		gigabytes *= 2;
	}
	return gigabytes * 1000000000;
}

static id
flash_space(id self, SEL command)
{
	struct statfs var;
	int64_t free = statfs("/private/var", &var) == 0 ? (int64_t)(var.f_bavail * var.f_bsize) : 0;

	return [[objc_getClass("STStorageSpace") alloc] initWithTotal:flash_size(self, command) free:free purgeable:0];
}

static void
storage_hook(void)
{
	Class monitor;
	struct statfs var;

	/* (not for /private/var in RAM: there the small figure is the true one) */
	if (statfs("/private/var", &var) != 0 || strcmp(var.f_fstypename, "hfs") != 0 ||
	    dlopen("/System/Library/PrivateFrameworks/StorageData.framework/StorageData", RTLD_LAZY) == NULL) {
		return;
	}
	monitor = objc_getClass("STStorageDiskMonitor");
	if (monitor != Nil && class_getInstanceMethod(monitor, @selector(deviceSize)) != NULL &&
	    class_getInstanceMethod(monitor, @selector(storageSpace)) != NULL && objc_getClass("STStorageSpace") != Nil) {
		take_over(monitor, @selector(deviceSize), (IMP)flash_size);
		take_over(monitor, @selector(storageSpace), (IMP)flash_space);
	}
}

__attribute__((constructor))
static void
start(void)
{
	@autoreleasepool {
		dlopen("/redwood/lib/libredwood-tweaks.dylib", RTLD_NOW);
		if (![NSProcessInfo.processInfo.processName isEqualToString:@"Preferences"]) {
			return;
		}
		root_hook();
		storage_hook();
		/* (should PreferencesUI be loaded only later) */
		[NSNotificationCenter.defaultCenter addObserverForName:UIApplicationDidFinishLaunchingNotification object:nil queue:nil
		    usingBlock:^(__unused NSNotification *n) { root_hook(); }];
	}
}
