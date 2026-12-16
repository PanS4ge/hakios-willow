/*
 * en0: a network interface that is Ethernet as far as the rest of the kernel and iOS can tell.
 *
 * iOS expects its interfaces from IONetworkingFamily, which this kernel does not have; the BSD
 * half of the kernel does not need it. The interface is made with the kernel's own interface
 * KPI, the way bsd/net/if_fake.c makes its "feth": family Ethernet, the stock Ethernet framing
 * and demultiplexing, one function that is given a frame to send and one call to hand a frame
 * that has arrived to the stack. What iOS's user space makes of an interface that has no
 * IOKit object behind it is another matter: see userland/src/net_test.m.
 *
 * What carries the frames is a link driver's business; sys/redwood_net.h is all that the two
 * know of each other. The first link is QEMU's virtio network device (redwood_virtio_net.c).
 */
#include <kern/clock.h>
#include <kern/locks.h>
#include <kern/thread.h>
#include <libkern/libkern.h>
#include <mach/mach_types.h>
#include <net/bpf.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <net/if_arp.h>
#include <net/if_ether.h>
#include <net/if_media.h>
#include <net/if_types.h>
#include <net/kpi_interface.h>
#include <netinet/in.h>
#include <pexpert/pexpert.h>
#include <sys/kern_event.h>
#include <sys/kpi_mbuf.h>
#include <sys/proc.h>
#include <sys/redwood_net.h>
#include <sys/sockio.h>
#include <sys/systm.h>

extern void RedwoodWLANStart(const char *interface, const uint8_t *address);  /* iokit/Kernel/RedwoodWLAN.cpp */
extern void loader_log_putc(char c);

/* every line to the loader's log as well (logdump keeps it; the kernel's own buffer is gone with the run) */
static int say(const char *format, ...) __printflike(1, 2);
static int
say(const char *format, ...)
{
	char line[400];
	va_list list;

	va_start(list, format);
	vsnprintf(line, sizeof(line), format, list);
	va_end(list);
	for (const char *c = line; *c != 0; c++) {
		loader_log_putc(*c);
	}
	return printf("%s", line);
}
#define printf say

static LCK_GRP_DECLARE(net_lck_grp, "redwood-net");
static LCK_MTX_DECLARE(net_tx_lock_0, &net_lck_grp);
static LCK_MTX_DECLARE(net_tx_lock_1, &net_lck_grp);

/* An interface and the link it is on; its number is its place here. */
static struct net_if {
	lck_mtx_t *tx_lock;
	const struct redwood_net_link *link;
	bool up;
	ifnet_t ifp;
	/* what has gone through: said once a minute while anything moves */
	struct {
		uint64_t sent, received, sent_bytes, received_bytes, dropped_out, dropped_in;
	} count;
} net_ifs[2] = { { .tx_lock = &net_tx_lock_0 }, { .tx_lock = &net_tx_lock_1 } };

/*
 * Boot-arg net_trace=N: a line in the log for each of the first N frames, either way.
 * Boot-arg net_names=1: a line for every name asked of a DNS server and for every TCP connection
 * begun from here -- which is how to see what a system that has just been given a network does
 * with it (up to NAMES_MAX lines).
 */
#define NAMES_MAX       3000
static uint32_t net_trace, net_names;

static void
trace_frame(const char *way, const uint8_t *frame, size_t length, size_t whole)
{
	static uint32_t said, names;
	const uint8_t *end = frame + length, *ip = frame + ETHER_HDR_LEN, *l4;
	uint16_t type;
	bool ports;

	if (length < ETHER_HDR_LEN + 28 || (said >= net_trace && (!net_names || names >= NAMES_MAX))) {
		return;
	}
	type = (uint16_t)(frame[12] << 8 | frame[13]);
	l4 = ip + 4 * (ip[0] & 0xf);
	ports = type == ETHERTYPE_IP && (ip[9] == IPPROTO_TCP || ip[9] == IPPROTO_UDP) && l4 + 4 <= end;
	if (net_names && names < NAMES_MAX && ports && way[0] == 'o') {
		if (ip[9] == IPPROTO_UDP && (l4[2] << 8 | l4[3]) == 53 && l4 + 8 + 12 < end) {
			char name[128];
			const uint8_t *label = l4 + 8 + 12;
			size_t n = 0;

			/* the question: lengths and labels, up to a zero */
			while (label < end && *label != 0 && *label < 64 && label + 1 + *label < end && n + *label + 2 < sizeof(name)) {
				memcpy(name + n, label + 1, *label);
				n += *label;
				name[n++] = '.';
				label += 1 + *label;
			}
			name[n ? n - 1 : 0] = 0;
			names++;
			printf("net: asks for the name %s (type %u)\n", name, label + 2 < end ? label[1] << 8 | label[2] : 0);
		} else if (ip[9] == IPPROTO_TCP && l4 + 14 <= end && (l4[13] & 0x12) == 0x02) {
			names++;
			printf("net: connects to %u.%u.%u.%u port %u\n", ip[16], ip[17], ip[18], ip[19], l4[2] << 8 | l4[3]);
		}
	}
	if (said >= net_trace) {
		return;
	}
	said++;
	if (type == ETHERTYPE_IP) {
		printf("net: %s %zu bytes: IPv4 %s %u.%u.%u.%u:%u -> %u.%u.%u.%u:%u%s\n", way, whole, ip[9] == IPPROTO_TCP ? "TCP" :
		    ip[9] == IPPROTO_UDP ? "UDP" : ip[9] == IPPROTO_ICMP ? "ICMP" : "protocol?", ip[12], ip[13], ip[14], ip[15],
		    ports ? l4[0] << 8 | l4[1] : 0, ip[16], ip[17], ip[18], ip[19], ports ? l4[2] << 8 | l4[3] : 0,
		    ip[9] == IPPROTO_TCP && ports && l4 + 14 <= end ? (l4[13] & 2 ? " SYN" : l4[13] & 1 ? " FIN" : l4[13] & 4 ? " RST" : "") : "");
	} else {
		printf("net: %s %zu bytes: %s (type %#x) to %02x:%02x:%02x:%02x:%02x:%02x\n", way, whole, type == ETHERTYPE_ARP ? "ARP" :
		    type == ETHERTYPE_IPV6 ? "IPv6" : "?", type, frame[0], frame[1], frame[2], frame[3], frame[4], frame[5]);
	}
}

/* ... of a frame on its way out: the start of it is enough */
static void
trace_packet(mbuf_t packet, size_t length)
{
	uint8_t start[192];
	size_t have = length < sizeof(start) ? length : sizeof(start);

	if ((net_trace || net_names) && mbuf_copydata(packet, 0, have, start) == 0) {
		trace_frame("out", start, have, length);
	}
}

/* ---- the interface -------------------------------------------------------------------------------- */

/* The stack has a frame to send (a chain of mbufs that starts with the Ethernet header). */
static errno_t
net_output(ifnet_t ifp, mbuf_t packet)
{
	struct net_if *net = ifnet_softc(ifp);
	size_t length = mbuf_pkthdr_len(packet);
	bool sent = false;

	if (length <= REDWOOD_NET_FRAME_MAX && net->up) {
		bpf_tap_out(ifp, DLT_EN10MB, packet, NULL, 0);
		trace_packet(packet, length);
		lck_mtx_lock(net->tx_lock);
		sent = net->link->transmit(packet, length);
		lck_mtx_unlock(net->tx_lock);
	}
	if (sent) {
		net->count.sent++;
		net->count.sent_bytes += length;
		ifnet_stat_increment_out(ifp, 1, (uint32_t)length, 0);
	} else {
		net->count.dropped_out++;
		ifnet_stat_increment_out(ifp, 0, 0, 1);
	}
	mbuf_freem(packet);
	return 0;
}

/* A frame has arrived. */
void
redwood_net_input(const struct redwood_net_link *link, const uint8_t *frame, size_t length)
{
	struct net_if *net = &net_ifs[link->unit];
	ifnet_t ifp = net->ifp;
	struct ifnet_stat_increment_param stats = { .packets_in = 1, .bytes_in = (uint32_t)length };
	unsigned int chunks = 1;
	mbuf_t packet = NULL;
	char *header;

	trace_frame("in ", frame, length, length);
	if (length >= ETHER_HDR_LEN + 28 && frame[12] == 0x08 && frame[13] == 0x06) {
		static unsigned arps;
		const uint8_t *a = frame + ETHER_HDR_LEN;

		/* every ARP, up to 30: who asks for whom (op 1 a request, 2 a reply) */
		if (arps++ < 30) {
			printf("net: ARP in: op %u, %u.%u.%u.%u (%02x:%02x:%02x:%02x:%02x:%02x) asks for %u.%u.%u.%u; to %02x:%02x:%02x:%02x:%02x:%02x\n",
			    a[6] << 8 | a[7], a[14], a[15], a[16], a[17], a[8], a[9], a[10], a[11], a[12], a[13], a[24], a[25], a[26],
			    a[27], frame[0], frame[1], frame[2], frame[3], frame[4], frame[5]);
		}
	}
	/*
	 * rcon's port (userland/src/rcon.c: a console without a password, for whoever holds the cable) is
	 * nobody's business on the air: a radio's frames to it end here.
	 */
	if (link->wireless && length >= ETHER_HDR_LEN + 28 && frame[12] == 0x08 && frame[13] == 0x00 && frame[23] == IPPROTO_TCP) {
		size_t ports = ETHER_HDR_LEN + 4 * (frame[14] & 0xf);

		if (ports + 4 <= length && (frame[ports + 2] << 8 | frame[ports + 3]) == 2323) {
			net->count.dropped_in++;
			return;
		}
	}
	if (ifp == NULL || net->link != link || length < ETHER_HDR_LEN || length > REDWOOD_NET_FRAME_MAX ||
	    mbuf_allocpacket(MBUF_DONTWAIT, length, &chunks, &packet) != 0) {
		net->count.dropped_in++;
		return;
	}
	if (mbuf_copyback(packet, 0, length, frame, MBUF_DONTWAIT) != 0) {
		mbuf_freem(packet);
		net->count.dropped_in++;
		return;
	}
	/* as every Ethernet driver hands a frame up: the header noted and stepped over */
	header = mbuf_data(packet);
	mbuf_pkthdr_setrcvif(packet, ifp);
	mbuf_pkthdr_setheader(packet, header);
	mbuf_pkthdr_adjustlen(packet, -ETHER_HDR_LEN);
	mbuf_setdata(packet, header + ETHER_HDR_LEN, length - ETHER_HDR_LEN);
	bpf_tap_in(ifp, DLT_EN10MB, packet, header, ETHER_HDR_LEN);
	net->count.received++;
	net->count.received_bytes += length;
	ifnet_input(ifp, packet, &stats);
}

static unsigned net_ioctls_said;

static errno_t
net_ioctl(ifnet_t ifp, u_long command, void *data)
{
	struct net_if *net = ifnet_softc(ifp);
	const struct redwood_net_link *net_link = net->link;
	/* (a radio says it is one here too: IO80211.framework lists the interfaces whose media is 802.11) */
	const int media[] = { (net_link->wireless ? IFM_IEEE80211 : IFM_ETHER) | IFM_AUTO };
	struct ifreq *request = data;
	struct ifmediareq *media_request = data;
	user_addr_t list;
	errno_t error = 0;

	if (net_link->wireless && net_ioctls_said < 80) {
		char who[32] = "?";

		/* (while iOS's Wi-Fi side is being got to talk to this: who asks the interface what) */
		proc_selfname(who, sizeof(who));
		if (strcmp(who, "configd") != 0) {
			net_ioctls_said++;
			printf("net: en%u is asked %#lx by %s\n", net_link->unit, command, who);
		}
	}
	switch (command) {
	case SIOCSIFADDR:
		ifnet_set_flags(ifp, IFF_UP, IFF_UP);
		break;
	case SIOCSIFFLAGS:
		/* running whenever it is up: the link is there or it is not, nothing is switched on */
		ifnet_set_flags(ifp, (ifnet_flags(ifp) & IFF_UP) ? IFF_RUNNING : 0, IFF_RUNNING);
		break;
	case SIOCGIFMEDIA32:
	case SIOCGIFMEDIA64:
		/* what configd asks to learn whether the cable is in */
		list = command == SIOCGIFMEDIA64 ? ((struct ifmediareq64 *)media_request)->ifmu_ulist :
		    CAST_USER_ADDR_T(((struct ifmediareq32 *)media_request)->ifmu_ulist);
		media_request->ifm_active = media_request->ifm_current = media[0];
		media_request->ifm_mask = 0;
		media_request->ifm_status = IFM_AVALID | (net->up ? IFM_ACTIVE : 0);
		if (list != USER_ADDR_NULL && media_request->ifm_count > 0) {
			error = copyout(media, list, sizeof(media));
		}
		media_request->ifm_count = 1;
		break;
	case SIOCGIFDEVMTU:
		request->ifr_devmtu.ifdm_current = ifnet_mtu(ifp);
		request->ifr_devmtu.ifdm_max = ETHERMTU;
		request->ifr_devmtu.ifdm_min = IF_MINMTU;
		break;
	case SIOCSIFMTU:
		error = request->ifr_mtu > ETHERMTU || request->ifr_mtu < IF_MINMTU ? EINVAL : ifnet_set_mtu(ifp, request->ifr_mtu);
		break;
	case SIOCADDMULTI:
	case SIOCDELMULTI:
		break;                          /* the link hands us everything anyway */
	default:
		/* what iOS's Wi-Fi side asks of a radio's interface: bsd/dev/redwood_apple80211.c */
		error = net_link->wireless ? redwood_apple80211_ioctl(command, data) : EOPNOTSUPP;
		break;
	}
	return error;
}

/* Tell whoever listens for kernel events (configd does) that the link is up, or down. */
static void
net_link_event(ifnet_t ifp, uint32_t code)
{
	_Alignas(struct kern_event_msg) char message[sizeof(struct kern_event_msg) + sizeof(struct net_event_data)] = { 0 };
	struct kern_event_msg *header = (struct kern_event_msg *)message;
	struct net_event_data *about = (struct net_event_data *)(header + 1);

	header->total_size = sizeof(message);
	header->vendor_code = KEV_VENDOR_APPLE;
	header->kev_class = KEV_NETWORK_CLASS;
	header->kev_subclass = KEV_DL_SUBCLASS;
	header->event_code = code;
	about->if_family = ifnet_family(ifp);
	about->if_unit = ifnet_unit(ifp);
	strlcpy(about->if_name, ifnet_name(ifp), IFNAMSIZ);
	ifnet_event(ifp, header);
}

void
redwood_net_link_state(const struct redwood_net_link *link, bool up)
{
	struct net_if *net = &net_ifs[link->unit];

	if (net->ifp == NULL || net->link != link || up == net->up) {
		return;
	}
	net->up = up;
	printf("net: en%u: the link (%s) is %s\n", link->unit, link->name, up ? "up" : "down");
	net_link_event(net->ifp, up ? KEV_DL_LINK_ON : KEV_DL_LINK_OFF);
}

/* The interface's own thread: for a link that wants to be asked, and for the minute's line in the log. */
static void
net_thread(void *parameter, __unused wait_result_t result)
{
	struct net_if *net = parameter;
	const struct redwood_net_link *net_link = net->link;
	uint64_t said = 0, total;
	unsigned quiet = 0;

	for (unsigned tick = 1;; tick++) {
		quiet = net_link->poll != NULL && net_link->poll() ? 0 : quiet + 1;
		/* about once a minute, if anything has moved since */
		total = net->count.sent + net->count.received + net->count.dropped_out + net->count.dropped_in;
		if (tick % 8192 == 0 && total != said) {
			said = total;
			struct ifnet_stats_param ifs = {};

			printf("net: en%u: so far %llu frames sent (%llu bytes), %llu received (%llu bytes); dropped: %llu out, %llu in\n",
			    net_link->unit, net->count.sent, net->count.sent_bytes, net->count.received, net->count.received_bytes,
			    net->count.dropped_out, net->count.dropped_in);
			/* where a frame handed up goes: the stack's own counts (no protocol = not IPv4 nor ARP for it) */
			if (net->ifp != NULL && ifnet_stat(net->ifp, &ifs) == 0) {
				printf("net: the stack: %llu in, %llu errors, %llu with no protocol, %llu dropped; %llu out, %llu errors; "
				    "flags %#x, extended %#x\n", ifs.packets_in, ifs.errors_in, ifs.no_protocol, ifs.dropped, ifs.packets_out,
				    ifs.errors_out, ifnet_flags(net->ifp), ifnet_eflags(net->ifp));
			}
			printf("net: ARP: %u received (%u requests, %u replies); sent %u replies, %u requests, %u announcements; "
			    "%u duplicate addresses\n", arpstat.received, arpstat.rxrequests, arpstat.rxreplies, arpstat.txreplies,
			    arpstat.txrequests, arpstat.txannounces, arpstat.dupips);
		}
		delay_for_interval(quiet < 100 ? 2 : 10, NSEC_PER_MSEC);
	}
}

bool
redwood_net_attach(const struct redwood_net_link *link)
{
	struct ifnet_init_eparams init = {
		.ver = IFNET_INIT_CURRENT_VERSION,
		.len = sizeof(init),
		/*
		 * The simple model: every frame straight to net_output(). And no Skywalk "nexus" made for
		 * the interface by itself: sockets are all that is asked of it so far.
		 */
		.flags = IFNET_INIT_LEGACY | IFNET_INIT_NX_NOAUTO,
		.uniqueid = link->unit == 0 ? "redwood-en0" : "redwood-en1",
		.uniqueid_len = 11,
		.name = "en",
		.unit = link->unit,
		.softc = &net_ifs[link->unit],
		.family = IFNET_FAMILY_ETHERNET,
		.subfamily = link->wireless ? IFNET_SUBFAMILY_WIFI : IFNET_SUBFAMILY_ANY,
		.type = IFT_ETHER,
		.output = net_output,
		.demux = ether_demux,
		.add_proto = ether_add_proto,
		.del_proto = ether_del_proto,
		.check_multi = ether_check_multi,
		.framer_extended = ether_frameout_extended,
		.ioctl = net_ioctl,
		.broadcast_addr = etherbroadcastaddr,
		.broadcast_len = ETHER_ADDR_LEN,
	};
	const uint8_t *address = link->address;
	struct net_if *net = &net_ifs[link->unit];
	ifnet_t ifp = NULL;
	thread_t thread;
	errno_t error;

	if (net->link != NULL) {
		printf("net: en%u is on %s already; %s is not attached\n", link->unit, net->link->name, link->name);
		return false;
	}
	net->link = link;
	net->up = link->up;
	error = ifnet_allocate_extended(&init, &ifp);
	if (error != 0) {
		printf("net: the interface cannot be made: error %d\n", error);
		net->link = NULL;
		return false;
	}
	ifnet_set_capabilities_enabled(ifp, 0, -1);
	ifnet_set_addrlen(ifp, ETHER_ADDR_LEN);
	ifnet_set_baudrate(ifp, 100 * 1000 * 1000);
	ifnet_set_mtu(ifp, ETHERMTU);
	ifnet_set_flags(ifp, IFF_BROADCAST | IFF_MULTICAST | IFF_SIMPLEX, 0xffff);
	ifnet_set_hdrlen(ifp, ETHER_HDR_LEN);
	ifnet_set_offload(ifp, 0);
	error = ifnet_attach(ifp, NULL);
	if (error != 0) {
		printf("net: the interface cannot be attached: error %d\n", error);
		ifnet_release(ifp);
		net->link = NULL;
		return false;
	}
	ifnet_set_lladdr(ifp, address, ETHER_ADDR_LEN);
	bpfattach(ifp, DLT_EN10MB, ETHER_HDR_LEN);
	net->ifp = ifp;
	if (net->up) {
		net_link_event(ifp, KEV_DL_LINK_ON);
	}
	if (link->wireless) {
		/* (a radio's address is the phone's own: not for the log; and iOS's Wi-Fi side finds the interface by a service) */
		printf("net: en0 attached on %s (a radio), link %s\n", link->name, net->up ? "up" : "down");
		RedwoodWLANStart("en0", address);
	} else {
		printf("net: en%u attached on %s, address %02x:%02x:%02x:%02x:%02x:%02x, link %s\n", link->unit, link->name, address[0],
		    address[1], address[2], address[3], address[4], address[5], net->up ? "up" : "down");
	}
	if (kernel_thread_start(net_thread, net, &thread) == KERN_SUCCESS) {
		thread_deallocate(thread);
	}
	return true;
}

void
redwood_net_init(void)
{
	PE_parse_boot_argn("net_trace", &net_trace, sizeof(net_trace));
	PE_parse_boot_argn("net_names", &net_names, sizeof(net_names));
	redwood_virtio_net_init();
}
