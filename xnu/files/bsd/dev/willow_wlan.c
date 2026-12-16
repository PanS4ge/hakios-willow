/*
 * willow: the Wi-Fi of the Redmi Note 8T, the part after its firmware has come up: the conversation
 * with the firmware's service "WLFW" (QMI service 0x45 over QRTR) that ends with "firmware ready".
 *
 * The radio is a WCN3990 and its firmware (wlanmdsp.mbn, WLAN.HL.3.0.2) a protection domain of the
 * modem: redwood_mss.c starts the modem, serves it, and brings that domain up (mss_step=11). This is
 * mss_step=12. The order and the contents are Android's on this very phone, where two programs share
 * the work -- the kernel's icnss and the daemon cnss-daemon -- as their binaries have them:
 *
 *   IND_REGISTER   which indications we want
 *   MSA_INFO       where the firmware's own memory is (dt: wlan_msa_region, 0x53300000, 1 MB of it);
 *                  it answers with the pieces it wants protected
 *   (TrustZone)    each piece: from us to the modem, the WLAN and, if not "secure", its copy engines
 *   MSA_READY      done; the firmware says MSA_READY back as an indication
 *   CAP            chip, board and firmware numbers
 *   BDF_DOWNLOAD   the board's data file. The daemon takes bdwlan.bXX for board XX; for board 0xff
 *                  it goes by androidboot.hwversion: 1.* and 2.* bdf_c3j.bin, 18.* and 19.*
 *                  bdf_c3x.bin (this phone: 18.39.0), others bdwlan.bin
 *   CAL_REPORT     which calibration files we have: none, as on a phone's first start
 *   (indications)  "give me calibration file N": an empty one, as the daemon answers without a file
 *   FW_READY       the end of this step. After it: the copy engines, HTC, WMI -- a driver.
 *
 * Boot-args: wlan_bdf=NAME another board file; wlan_hostcap=1 says what the host can do first
 * (HOST_CAP, which Linux's ath10k sends and Android does not); wlan_watch=S how long the firmware is
 * watched afterwards (60). sysctl kern.redwood.willow_wlan: how far it got (the list below).
 */
#include <kern/clock.h>
#include <kern/kalloc.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <pexpert/pexpert.h>
#include <sys/errno.h>
#include <sys/param.h>
#include <sys/redwood_qrtr.h>
#include <sys/sysctl.h>
#include <sys/systm.h>
#include <stdarg.h>

extern void IOSleep(unsigned int milliseconds);

/* redwood_mss.c: */
extern bool willow_modem_file(const char *name, uint8_t **bytes, uint32_t *size);       /* kfree_data() it */
extern bool willow_modem_give(const char *what, uint64_t phys, uint64_t size, const uint32_t *owners, unsigned count);
bool willow_wlan_start(uint32_t step, const struct redwood_qrtr_ops *qrtr);

#define SERVICE_WLFW            0x45

enum {
	WLFW_IND_REGISTER = 0x20, WLFW_FW_READY = 0x21, WLFW_CAP = 0x24, WLFW_BDF_DOWNLOAD = 0x25, WLFW_CAL_REPORT = 0x26,
	WLFW_CAL_DOWNLOAD = 0x27, WLFW_CAL_WANTED = 0x28, WLFW_CAL_UPDATE = 0x29, WLFW_CAL_OFFERED = 0x2a, WLFW_MSA_READY = 0x2b,
	WLFW_PIN_RESULT = 0x2c, WLFW_MSA_INFO = 0x2d, WLFW_MSA_DONE = 0x2e, WLFW_HOST_CAP = 0x34,
};

#define CLIENT_ID               0x4b4e454cu     /* icnss's: "KNEL" */
#define MSA_PHYS                0x53300000ull   /* dt: wlan_msa_region@53300000 */
#define MSA_SIZE                0x00100000u     /* dt: qcom,wlan-msa-memory */
#define MSA_REGIONS             2
#define VMID_MSS_MSA            0x0f
#define VMID_WLAN               0x18
#define VMID_WLAN_CE            0x19
#define PIECE                   6144            /* the most data one message holds */

enum { WLAN_NOT_ASKED, WLAN_FOUND, WLAN_REGISTERED, WLAN_MEMORY, WLAN_BOARD, WLAN_READY, WLAN_STAYS, WLAN_FAILED = 100 };

SYSCTL_DECL(_kern_redwood);
static int wlan_state;
SYSCTL_INT(_kern_redwood, OID_AUTO, willow_wlan, CTLFLAG_RD | CTLFLAG_LOCKED, &wlan_state, 0,
    "the Wi-Fi firmware: 1 found, 2 registered, 3 has its memory, 4 has the board file, 5 ready, 6 still there after the watch; 100: failed");

static const struct redwood_qrtr_ops *ops;
static struct redwood_qrtr_port *port;
static volatile uint32_t server_node, server_port;
static volatile bool server_there, server_left;

static uint8_t message[7 + PIECE + 128], answer[1024];
static uint32_t message_length;                 /* of the content so far, behind the 7 bytes of the header */
static volatile uint32_t answer_length;         /* 0: not yet */
static volatile uint16_t asked_number, asked_message;
static uint16_t exchange;

static struct {
	uint16_t id;
	uint32_t first;                         /* its first TLV's value, if that has four bytes: a calibration file's number */
} told[32];
static volatile uint32_t told_in;               /* written by the link's thread */
static uint32_t told_out;                       /* ... and read by ours */
static bool msa_ready, firmware_ready;

static uint64_t
now_ms(void)
{
	uint64_t nanoseconds;

	absolutetime_to_nanoseconds(mach_absolute_time(), &nanoseconds);
	return nanoseconds / NSEC_PER_MSEC;
}

static void say(const char *format, ...) __printflike(1, 2);

static void
say(const char *format, ...)
{
	char text[320];
	va_list arguments;

	va_start(arguments, format);
	vsnprintf(text, sizeof(text), format, arguments);
	va_end(arguments);
	printf("[%llu] willow: wlan: %s\n", now_ms(), text);
}

static uint32_t
le32(const uint8_t *at)
{
	return at[0] | (uint32_t)at[1] << 8 | (uint32_t)at[2] << 16 | (uint32_t)at[3] << 24;
}

/* ---- what comes in (in the link's thread) ---- */

static void
wlan_server(__unused void *context, bool arrived, __unused uint32_t service, __unused uint32_t version,
    __unused uint32_t instance, uint32_t node, uint32_t at)
{
	if (arrived) {
		server_node = node;
		server_port = at;
		server_there = true;
	} else if (server_there) {
		server_left = true;
		say("THE FIRMWARE'S SERVICE HAS GONE");
	}
}

static void
wlan_receive(__unused void *context, __unused uint32_t node, __unused uint32_t from, const void *data, size_t length)
{
	const uint8_t *m = data;
	uint16_t number, id;

	if (length < 7) {
		return;
	}
	number = (uint16_t)(m[1] | m[2] << 8);
	id = (uint16_t)(m[3] | m[4] << 8);
	if (m[0] == 2) {                                /* an answer */
		if (number == asked_number && id == asked_message && answer_length == 0) {
			size_t take = length < sizeof(answer) ? length : sizeof(answer);

			memcpy(answer, m, take);
			__builtin_arm_dmb(0xb);
			answer_length = (uint32_t)take;
		}
	} else if (m[0] == 4) {                         /* an indication */
		uint32_t slot = told_in;

		told[slot % 32].id = id;
		told[slot % 32].first = length >= 14 && m[8] + (m[9] << 8) >= 4 ? le32(m + 10) : 0;
		__builtin_arm_dmb(0xb);
		told_in = slot + 1;
	}
}

/* ---- what goes out ---- */

static void
put(uint8_t type, const void *value, uint32_t length)
{
	uint8_t *at = message + 7 + message_length;

	if (7 + message_length + 3 + length > sizeof(message)) {
		panic("willow: wlan: a message of %u bytes and more", message_length + length);
	}
	at[0] = type;
	at[1] = (uint8_t)length;
	at[2] = (uint8_t)(length >> 8);
	memcpy(at + 3, value, length);
	message_length += 3 + length;
}

static void
put8(uint8_t type, uint8_t value)
{
	put(type, &value, 1);
}

static void
put32(uint8_t type, uint32_t value)             /* (both sides are little-endian) */
{
	put(type, &value, 4);
}

static const uint8_t *
answered(uint8_t type, uint32_t *size)
{
	for (uint32_t at = 7; at + 3 <= answer_length;) {
		uint32_t n = answer[at + 1] | (uint32_t)answer[at + 2] << 8;

		if (at + 3 + n > answer_length) {
			break;
		}
		if (answer[at] == type) {
			*size = n;
			return answer + at + 3;
		}
		at += 3 + n;
	}
	*size = 0;
	return NULL;
}

/* The message put together so far goes out as `id'; waits for its answer (10 s, as the daemon). */
static bool
ask(const char *name, uint16_t id)
{
	uint64_t began = now_ms();
	const uint8_t *result;
	uint32_t size;
	int error;

	exchange++;
	message[0] = 0;
	message[1] = (uint8_t)exchange;
	message[2] = (uint8_t)(exchange >> 8);
	message[3] = (uint8_t)id;
	message[4] = (uint8_t)(id >> 8);
	message[5] = (uint8_t)message_length;
	message[6] = (uint8_t)(message_length >> 8);
	asked_number = exchange;
	asked_message = id;
	answer_length = 0;
	__builtin_arm_dmb(0xb);
	error = ops->send(port, server_node, server_port, message, 7 + message_length);
	message_length = 0;
	while (error == 0 && answer_length == 0 && !server_left && now_ms() - began < 10000) {
		IOSleep(1);
	}
	if (error != 0 || answer_length == 0) {
		say("%s: %s (%d)", name, error != 0 ? "COULD NOT BE SENT" : server_left ? "THE FIRMWARE WENT AWAY INSTEAD OF ANSWERING" :
		    "NO ANSWER IN 10 s", error);
		return false;
	}
	__builtin_arm_dmb(0xb);
	result = answered(0x02, &size);
	if (result == NULL || size < 4 || result[0] != 0 || result[1] != 0) {
		say("%s: REFUSED, error %d", name, result != NULL && size >= 4 ? result[2] | result[3] << 8 : -1);
		return false;
	}
	say("%s: taken (%llu ms)", name, now_ms() - began);
	return true;
}

/* ---- the conversation ---- */

/* what the firmware has told us meanwhile; a calibration file it wants is answered with an empty one */
static bool
listen(void)
{
	while (told_out != told_in) {
		uint16_t id;
		uint32_t first;

		__builtin_arm_dmb(0xb);
		id = told[told_out % 32].id;
		first = told[told_out % 32].first;
		told_out++;
		switch (id) {
		case WLFW_FW_READY:
			say("THE FIRMWARE IS READY");
			firmware_ready = true;
			break;
		case WLFW_MSA_READY:
			say("the firmware says its memory is ready");
			msa_ready = true;
			break;
		case WLFW_CAL_WANTED:
			say("the firmware wants calibration file %u: we have none", first);
			put8(0x01, 0);                          /* not valid */
			put32(0x11, 0);                         /* and empty */
			if (!ask("CAL_DOWNLOAD", WLFW_CAL_DOWNLOAD)) {
				return false;
			}
			break;
		case WLFW_CAL_OFFERED:
			say("the firmware has made calibration file %u, for us to keep: left for later", first);
			break;
		default:
			say("the firmware says %#x (%#x)", id, first);
			break;
		}
	}
	return !server_left;
}

/* until *what, or so many seconds */
static bool
wait_for(const bool *what, const char *name, unsigned seconds)
{
	for (uint64_t began = now_ms(); !*what && now_ms() - began < seconds * 1000ull;) {
		if (!listen()) {
			return false;
		}
		IOSleep(1);
	}
	if (!*what) {
		say("NO %s IN %u s", name, seconds);
	}
	return *what;
}

static bool
give_memory(void)
{
	static const uint32_t owners[] = { VMID_MSS_MSA, VMID_WLAN, VMID_WLAN_CE };
	uint64_t at = MSA_PHYS;
	const uint8_t *list;
	uint32_t size;
	struct {
		uint64_t phys;
		uint32_t size;
		bool secure;
	} regions[MSA_REGIONS];
	unsigned count;

	put(0x01, &at, 8);
	put32(0x02, MSA_SIZE);
	if (!ask("MSA_INFO", WLFW_MSA_INFO)) {
		return false;
	}
	list = answered(0x03, &size);
	count = list != NULL && size >= 1 ? list[0] : 0;
	if (count == 0 || count > MSA_REGIONS || size < 1 + 13 * count) {
		say("its answer names %u regions (%u bytes): NOT UNDERSTOOD", count, size);
		return false;
	}
	for (unsigned r = 0; r < count; r++) {          /* (all looked at before any is given away) */
		const uint8_t *one = list + 1 + 13 * r;

		regions[r].phys = le32(one) | (uint64_t)le32(one + 4) << 32;
		regions[r].size = le32(one + 8);
		regions[r].secure = one[12] != 0;
		say("region %u: %#llx, %#x bytes%s", r, regions[r].phys, regions[r].size, regions[r].secure ? ", secure" : "");
		if (regions[r].size == 0 || (regions[r].size & 0xfff) != 0 || (regions[r].phys & 0xfff) != 0 ||
		    regions[r].size > MSA_SIZE || regions[r].phys < MSA_PHYS ||
		    regions[r].phys + regions[r].size > MSA_PHYS + MSA_SIZE) {
			say("THAT IS NOT IN THE MEMORY WE NAMED: stop");
			return false;
		}
	}
	IOSleep(20);                                    /* (as ath10k: the firmware needs a moment before it loses the memory) */
	for (unsigned r = 0; r < count; r++) {
		if (!willow_modem_give("to give the Wi-Fi firmware a piece of its memory", regions[r].phys, regions[r].size, owners,
		    regions[r].secure ? 2 : 3)) {
			return false;
		}
	}
	return ask("MSA_READY", WLFW_MSA_DONE);
}

static bool
capabilities(uint32_t *board)
{
	const uint8_t *chip, *id, *soc, *version;
	uint32_t a, b, c, d;
	char made[33] = "";

	if (!ask("CAP", WLFW_CAP)) {
		return false;
	}
	chip = answered(0x10, &a);
	id = answered(0x11, &b);
	soc = answered(0x12, &c);
	version = answered(0x13, &d);
	if (version != NULL && d > 4) {
		uint32_t text = d - 4 < sizeof(made) - 1 ? d - 4 : sizeof(made) - 1;

		for (uint32_t i = 0; i < text && version[4 + i] != 0; i++) {
			made[i] = version[4 + i] >= ' ' && version[4 + i] < 0x7f ? (char)version[4 + i] : '.';
		}
	}
	*board = id != NULL && b >= 4 ? le32(id) : 0xff;
	say("chip %#x of family %#x, board %#x%s, SoC %#x, firmware %#x of %s", chip != NULL && a >= 8 ? le32(chip) : 0,
	    chip != NULL && a >= 8 ? le32(chip + 4) : 0, *board, id != NULL ? "" : " (not given)", soc != NULL && c >= 4 ? le32(soc) : 0,
	    version != NULL && d >= 4 ? le32(version) : 0, made);
	return true;
}

static bool
send_board_file(uint32_t board)
{
	char name[16] = "";
	uint8_t *bytes = NULL;
	uint32_t size = 0;
	bool good = true;

	if (!PE_parse_boot_arg_str("wlan_bdf", name, sizeof(name))) {
		if (board == 0xff) {
			strlcpy(name, "bdf_c3x.bin", sizeof(name));     /* androidboot.hwversion 18.39.0 */
		} else {
			snprintf(name, sizeof(name), "bdwlan.b%02x", board & 0xff);
		}
	}
	if (!willow_modem_file(name, &bytes, &size)) {
		say("the board file %s: NOT THERE", name);
		return false;
	}
	say("the board file: %s, %u bytes", name, size);
	for (uint32_t at = 0, piece = 0; good && at < size; piece++) {
		uint32_t take = size - at < PIECE ? size - at : PIECE;
		uint8_t *data;

		put8(0x01, 1);                                  /* valid */
		put32(0x10, 0);                                 /* file 0 */
		put32(0x11, size);
		put32(0x12, piece);
		data = message + 7 + message_length;            /* 0x13: a length of two bytes, then the data */
		data[0] = 0x13;
		data[1] = (uint8_t)(take + 2);
		data[2] = (uint8_t)((take + 2) >> 8);
		data[3] = (uint8_t)take;
		data[4] = (uint8_t)(take >> 8);
		memcpy(data + 5, bytes + at, take);
		message_length += 5 + take;
		at += take;
		put8(0x14, at == size);                         /* the last one */
		put8(0x15, 0);                                  /* the plain binary kind */
		good = ask("BDF_DOWNLOAD", WLFW_BDF_DOWNLOAD) && !server_left;
	}
	kfree_data(bytes, size);
	return good;
}

static bool
converse(void)
{
	uint32_t say_first = 0, board = 0xff;
	const uint8_t *status;
	uint32_t size;

	put8(0x10, 1);                                  /* "firmware ready" */
	put8(0x11, 1);                                  /* "I want a calibration file" */
	put8(0x12, 1);                                  /* "I have made one" */
	put8(0x13, 1);                                  /* "memory ready" */
	put8(0x14, 1);                                  /* the result of its look at the chip's pins */
	put32(0x15, CLIENT_ID);
	if (!ask("IND_REGISTER", WLFW_IND_REGISTER)) {
		return false;
	}
	status = answered(0x10, &size);
	say("the firmware's state now: %#x", status != NULL && size >= 4 ? le32(status) : 0);
	wlan_state = WLAN_REGISTERED;
	if (PE_parse_boot_argn("wlan_hostcap", &say_first, sizeof(say_first)) && say_first) {
		put32(0x10, 1);                         /* one client */
		put8(0x14, 1);                          /* it sends the board file */
		put8(0x18, 1);                          /* it has a file system for calibration files */
		put8(0x1a, 0);                          /* and none yet */
		if (!ask("HOST_CAP", WLFW_HOST_CAP)) {
			return false;
		}
	}
	if (!give_memory()) {
		return false;
	}
	wlan_state = WLAN_MEMORY;
	if (!capabilities(&board) || !wait_for(&msa_ready, "WORD THAT THE MEMORY IS READY", 10) || !send_board_file(board)) {
		return false;
	}
	wlan_state = WLAN_BOARD;
	{
		static const uint8_t none = 0;          /* how many files: 0 */

		put(0x01, &none, 1);
		put8(0x11, 0);
	}
	if (!ask("CAL_REPORT", WLFW_CAL_REPORT) || !wait_for(&firmware_ready, "\"READY\" FROM THE FIRMWARE", 60)) {
		return false;
	}
	wlan_state = WLAN_READY;
	return true;
}

/* mss_step=12; in the thread of redwood_mss.c's steps. The port stays open: the firmware's client is us from here on. */
bool
willow_wlan_start(uint32_t step, const struct redwood_qrtr_ops *qrtr)
{
	uint32_t watch = 60;

	ops = qrtr;
	PE_parse_boot_argn("wlan_watch", &watch, sizeof(watch));
	say("step %u: the conversation with the Wi-Fi firmware, in Android's order, up to \"ready\"", step);
	port = ops->open(wlan_receive, wlan_server, NULL);
	if (port == NULL || ops->lookup(port, SERVICE_WLFW, 1, 0) != 0) {
		say("no port");
		wlan_state = WLAN_FAILED;
		return false;
	}
	for (unsigned ms = 0; ms < 5000 && !server_there; ms++) {
		IOSleep(1);
	}
	if (!server_there) {
		say("THE FIRMWARE'S SERVICE IS NOT THERE");
		wlan_state = WLAN_FAILED;
		return false;
	}
	wlan_state = WLAN_FOUND;
	if (!converse()) {
		say("STOPPED at state %d", wlan_state);
		wlan_state = WLAN_FAILED;
		return false;
	}
	for (uint64_t began = now_ms(); now_ms() - began < watch * 1000ull;) {
		if (!listen()) {
			say("THE FIRMWARE WENT AWAY %llu ms after it was ready", now_ms() - began);
			wlan_state = WLAN_FAILED;
			return false;
		}
		IOSleep(10);
	}
	wlan_state = WLAN_STAYS;
	say("the firmware is still there %u s after it was ready", watch);
	return true;
}
