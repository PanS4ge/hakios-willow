/*
 * willow_scale: makes what iOS keeps about the screen agree with the display the kernel offers this
 * boot.   usage: willow_scale [--dry-run]
 *
 * Boot-arg fbscale=2 has MiniIOMobileFramebuffer offer the same 375 x 812 points at two pixels a
 * point (750 x 1624) instead of three (1125 x 2436): 2.25 times fewer pixels for the GPU to draw
 * and to copy to the panel. The kernel puts the scale in the device tree too, but iOS does not read
 * the screen from there on every boot: MobileGestalt answers from its cache in /var, written on an
 * early boot -- when the display was still the panel's own 1080 x 2340 -- and kept since. With that
 * cache as it was, at scale 2 the interface was laid out for 250 x 541 points (the icons over one
 * another), and once the scale was put right the status bar was still half as large again: UIKit
 * took the screen for one drawn at 2 and shown at 1080 pixels (a "native scale" of 2.88), and the
 * status bar grows its items by that ratio.
 *
 * So, for scale S (fbscale=2, or 3 without it), all that the cache says about the main screen:
 *   - CacheData, the block of answers read without a lookup (iOS 16.5, 20F66; each place checked
 *     on the phone): main-screen-scale, a 32-bit float at byte 3032; main-screen-pitch, a 32-bit
 *     integer at byte 3024 (458 pixels an inch on the iPhone X at 3, so 305 at 2);
 *   - CacheExtra, by the obfuscated names MGCopyAnswer asks with:
 *       ArtworkTraits (oPeik/9e8lQWMszEjbPzng): ArtworkDeviceScaleFactor, what images are chosen by;
 *       MainScreenCanvasSizes (ybGkijAwLTwevankfVzsDQ): two doubles, the width and height in pixels;
 *       oBbtJ8x+s1q0OkaiocPuog: the main screen's description, 24 bytes -- width, height and pitch
 *       (32-bit integers), scale (a float), then 0 and -1, which stay -- where main-screen-width and
 *       main-screen-height come from;
 *   so the screen is 375 S x 812 S pixels at scale S, as an iPhone X's is at 3.
 * And the status bar's layout: the iPhone X's own, _UIStatusBarVisualProvider_Split1125, in the
 * global preferences of the user SpringBoard runs as (UIKit's override, UIStatusBarVisualProvider-
 * ClassName). At 750 pixels wide UIKit has no layout of its own and draws its red fallback bar.
 *
 * init runs this from etc/rc after /var is back and before launchd (so before cfprefsd too, which
 * would otherwise keep the old preferences in memory). Anything unexpected (another iOS build,
 * another value at one of those places) and that place is left alone, said.
 */
#include <CoreFoundation/CoreFoundation.h>
#include <sys/sysctl.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CACHE           "/private/var/containers/Shared/SystemGroup/systemgroup.com.apple.mobilegestaltcache/Library/Caches/com.apple.MobileGestalt.plist"
#define GLOBAL_PREFS    "/private/var/mobile/Library/Preferences/.GlobalPreferences.plist"
#define BUILD           "20F66"
#define PITCH_AT        3024            /* main-screen-pitch in CacheData, iOS 16.5 (20F66) */
#define SCALE_AT        3032            /* main-screen-scale */
#define ARTWORK_TRAITS  "oPeik/9e8lQWMszEjbPzng"        /* MGCopyAnswer's name for ArtworkTraits */
#define CANVAS_SIZES    "ybGkijAwLTwevankfVzsDQ"        /* ... for MainScreenCanvasSizes */
#define SCREEN_INFO     "oBbtJ8x+s1q0OkaiocPuog"        /* the main screen's description */
#define STATUS_BAR_KEY  "UIStatusBarVisualProviderClassName"
#define STATUS_BAR      "_UIStatusBarVisualProvider_Split1125"
#define POINTS_WIDE     375
#define POINTS_HIGH     812

static int dry_run, changes;

static int
boot_scale(void)
{
	char args[1024];
	size_t size = sizeof(args) - 1;
	const char *p;

	if (sysctlbyname("kern.bootargs", args, &size, NULL, 0) != 0) {
		return 3;
	}
	args[size] = 0;
	for (p = args; (p = strstr(p, "fbscale=")) != NULL; p += 8) {
		if (p == args || p[-1] == ' ') {
			return atoi(p + 8) == 2 ? 2 : 3;
		}
	}
	return 3;
}

static CFMutableDictionaryRef
read_plist(const char *path, struct stat *st)
{
	int fd = open(path, O_RDONLY);
	CFMutableDataRef data;
	CFPropertyListRef list = NULL;

	if (fd < 0 || fstat(fd, st) != 0 || st->st_size <= 0 || st->st_size > (4 << 20)) {
		if (fd >= 0) {
			close(fd);
		}
		return NULL;
	}
	data = CFDataCreateMutable(NULL, st->st_size);
	CFDataSetLength(data, st->st_size);
	if (read(fd, CFDataGetMutableBytePtr(data), st->st_size) == st->st_size) {
		list = CFPropertyListCreateWithData(NULL, data, kCFPropertyListMutableContainersAndLeaves, NULL, NULL);
	}
	CFRelease(data);
	close(fd);
	if (list != NULL && CFGetTypeID(list) != CFDictionaryGetTypeID()) {
		CFRelease(list);
		list = NULL;
	}
	return (CFMutableDictionaryRef)list;
}

static int
write_plist(const char *path, CFDictionaryRef list, const struct stat *st)
{
	char temp[1100];
	int fd;
	CFDataRef data = CFPropertyListCreateData(NULL, list, kCFPropertyListBinaryFormat_v1_0, 0, NULL);
	CFIndex length;

	if (data == NULL) {
		return -1;
	}
	length = CFDataGetLength(data);
	snprintf(temp, sizeof(temp), "%s.willow_scale", path);
	fd = open(temp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0) {
		CFRelease(data);
		return -1;
	}
	if (write(fd, CFDataGetBytePtr(data), length) != length || fchown(fd, st->st_uid, st->st_gid) != 0 ||
	    fchmod(fd, st->st_mode & 07777) != 0 || fsync(fd) != 0) {
		close(fd);
		unlink(temp);
		CFRelease(data);
		return -1;
	}
	close(fd);
	CFRelease(data);
	if (rename(temp, path) != 0) {
		unlink(temp);
		return -1;
	}
	return 0;
}

/* The bytes of a CFData leaf of `dict`, if it is one of `length` bytes (mutable: the plist was read so). */
static uint8_t *
data_of(CFDictionaryRef dict, const char *key, CFIndex length)
{
	CFStringRef name = CFStringCreateWithCString(NULL, key, kCFStringEncodingUTF8);
	CFTypeRef value = CFDictionaryGetValue(dict, name);

	CFRelease(name);
	if (value == NULL || CFGetTypeID(value) != CFDataGetTypeID() || CFDataGetLength(value) != length) {
		return NULL;
	}
	return CFDataGetMutableBytePtr((CFMutableDataRef)value);
}

static void
set_bytes(uint8_t *at, const void *value, size_t size, const char *what)
{
	if (memcmp(at, value, size) != 0) {
		memcpy(at, value, size);
		changes++;
		printf("willow_scale:   %s\n", what);
	}
}

static int
fix_gestalt(int scale)
{
	struct stat st;
	CFMutableDictionaryRef cache = read_plist(CACHE, &st);
	CFStringRef version;
	CFDictionaryRef extra, traits;
	uint8_t *block, *canvas, *info;
	char text[64] = "";
	uint32_t width = POINTS_WIDE * scale, height = POINTS_HIGH * scale, pitch = scale == 3 ? 458 : 305, u;
	float fscale = (float)scale, f;
	double sizes[2] = { width, height };

	if (cache == NULL) {
		printf("willow_scale: no MobileGestalt cache yet (%s): iOS writes it from the device\n", CACHE);
		return 0;
	}
	version = CFDictionaryGetValue(cache, CFSTR("CacheVersion"));
	if (version == NULL || CFGetTypeID(version) != CFStringGetTypeID() ||
	    !CFStringGetCString(version, text, sizeof(text), kCFStringEncodingUTF8) || strcmp(text, BUILD) != 0) {
		printf("willow_scale: the cache is of iOS build %s, not %s: left alone\n", text[0] ? text : "?", BUILD);
		return 1;
	}
	changes = 0;

	block = data_of(cache, "CacheData", 5337);
	if (block == NULL) {
		printf("willow_scale: CacheData is not the 5337 bytes of 20F66: its scale and pitch left alone\n");
	} else {
		memcpy(&f, block + SCALE_AT, 4);
		memcpy(&u, block + PITCH_AT, 4);
		if ((f == 2.0f || f == 3.0f) && (u == 305 || u == 439 || u == 458)) {
			set_bytes(block + SCALE_AT, &fscale, 4, "main-screen-scale");
			set_bytes(block + PITCH_AT, &pitch, 4, "main-screen-pitch");
		} else {
			printf("willow_scale: CacheData has %g and %u where scale and pitch were: left alone\n", (double)f, u);
		}
	}

	extra = CFDictionaryGetValue(cache, CFSTR("CacheExtra"));
	if (extra == NULL || CFGetTypeID(extra) != CFDictionaryGetTypeID()) {
		printf("willow_scale: no CacheExtra\n");
	} else {
		traits = CFDictionaryGetValue(extra, CFSTR(ARTWORK_TRAITS));
		if (traits != NULL && CFGetTypeID(traits) == CFDictionaryGetTypeID()) {
			CFNumberRef factor = CFDictionaryGetValue(traits, CFSTR("ArtworkDeviceScaleFactor"));
			int old = 0;

			if (factor != NULL && CFGetTypeID(factor) == CFNumberGetTypeID() &&
			    CFNumberGetValue(factor, kCFNumberIntType, &old) && old != scale) {
				CFNumberRef wanted = CFNumberCreate(NULL, kCFNumberIntType, &scale);

				CFDictionarySetValue((CFMutableDictionaryRef)traits, CFSTR("ArtworkDeviceScaleFactor"), wanted);
				CFRelease(wanted);
				changes++;
				printf("willow_scale:   ArtworkDeviceScaleFactor\n");
			}
		}
		canvas = data_of(extra, CANVAS_SIZES, 16);
		if (canvas != NULL) {
			set_bytes(canvas, sizes, sizeof(sizes), "MainScreenCanvasSizes");
		}
		info = data_of(extra, SCREEN_INFO, 24);
		if (info != NULL) {
			memcpy(&u, info, 4);
			memcpy(&f, info + 12, 4);
			if ((u == 750 || u == 1080 || u == 1125) && (f == 2.0f || f == 3.0f)) {
				uint32_t three[3] = { width, height, pitch };

				set_bytes(info, three, sizeof(three), "main-screen-width, -height, -pitch (the screen's description)");
				set_bytes(info + 12, &fscale, 4, "the scale in the screen's description");
			} else {
				printf("willow_scale: the screen's description says %u wide at %g: left alone\n", u, (double)f);
			}
		}
	}

	if (changes == 0) {
		printf("willow_scale: MobileGestalt already has %u x %u at scale %d\n", width, height, scale);
	} else if (dry_run) {
		printf("willow_scale: would set %u x %u at scale %d (%d places)\n", width, height, scale, changes);
	} else if (write_plist(CACHE, cache, &st) != 0) {
		printf("willow_scale: could not write %s\n", CACHE);
		CFRelease(cache);
		return 1;
	} else {
		printf("willow_scale: MobileGestalt now has %u x %u at scale %d (%d places)\n", width, height, scale, changes);
	}
	CFRelease(cache);
	return 0;
}

static int
fix_status_bar(void)
{
	struct stat st;
	CFMutableDictionaryRef prefs = read_plist(GLOBAL_PREFS, &st);
	CFStringRef now;

	if (prefs == NULL) {
		printf("willow_scale: no %s yet: the status bar's layout is UIKit's choice\n", GLOBAL_PREFS);
		return 0;
	}
	now = CFDictionaryGetValue(prefs, CFSTR(STATUS_BAR_KEY));
	if (now != NULL && CFGetTypeID(now) == CFStringGetTypeID() && CFStringCompare(now, CFSTR(STATUS_BAR), 0) == 0) {
		printf("willow_scale: the status bar's layout is already %s\n", STATUS_BAR);
	} else if (dry_run) {
		printf("willow_scale: would set the status bar's layout to %s\n", STATUS_BAR);
	} else {
		CFDictionarySetValue(prefs, CFSTR(STATUS_BAR_KEY), CFSTR(STATUS_BAR));
		if (write_plist(GLOBAL_PREFS, prefs, &st) != 0) {
			printf("willow_scale: could not write %s\n", GLOBAL_PREFS);
			CFRelease(prefs);
			return 1;
		}
		printf("willow_scale: the status bar's layout is now %s\n", STATUS_BAR);
	}
	CFRelease(prefs);
	return 0;
}

int
main(int argc, char **argv)
{
	int scale = boot_scale(), failed = 0;

	dry_run = argc > 1 && strcmp(argv[1], "--dry-run") == 0;
	failed |= fix_gestalt(scale);
	failed |= fix_status_bar();
	return failed;
}
