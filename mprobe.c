/*
 * mprobe.c -- Sends IGMP, MLD and multicast router discovery messages
 *
 * SOURCE CODE RELEASED TO THE PUBLIC DOMAIN
 */

#include <sys/types.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <arpa/inet.h>
#include <errno.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdint.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/if_packet.h>
#else
#include <fcntl.h>
#include <net/bpf.h>
#include <net/if_dl.h>
#include <sys/ioctl.h>
#endif

#include "common.h"

#define MAXSRC 64

enum { QUERY, REPORT, LEAVE, SOLICIT, ADVERT, TERM };

static const char *types[] = { "query", "report", "leave", "solicit", "advert", "term" };

/* IGMPv3 and MLDv2 group record types, RFC 3376 sec. 4.2.12 */
#define CHANGE_TO_INCLUDE 3
#define CHANGE_TO_EXCLUDE 4
#define ALLOW_NEW_SOURCES 5
#define BLOCK_OLD_SOURCES 6

static inet_addr_t group, source[MAXSRC];
static inet_addr_t from;		/* -i, send from another address */
static int         has_group, has_from, num_sources;
static int         opt_version;
static int         opt_resp     = -1;	/* max response time, 1/10 sec */
static int         opt_interval = 125;	/* querier's query interval, sec */
static int         opt_robust   = 2;
static int         opt_alert    = 1;

static int usage(int rc)
{
	printf("\
Usage: mprobe [-46hqRv] [-c NUM] [-g GROUP] [-i ADDRESS] -I INTERFACE\n\
              [-P PERIOD] [-Q SEC] [-r SEC] [-s ADDR] ... [-s ADDR]\n\
              [-V VER] [TYPE]\n\
\n\
  -4 | -6      Select IGMP or MLD, when not using -g\n\
  -c NUM       Number of messages to send.  Default: 1\n\
  -g GROUP     Multicast group of a report or leave, or of a group-specific\n\
               query.  Default: none, which makes a query a general query\n\
  -h           This help text.\n\
  -i ADDRESS   Address to send from, any address, also one of another host,\n\
               or 0.0.0.0 for an IGMP proxy query.  Default: the address\n\
               of the interface, the link-local one for IPv6\n\
  -I INTERFACE The interface on which to send.\n\
  -P PERIOD    Interval in milliseconds between messages.  Default 1000 msec\n\
  -q           Quiet, don't print a line for every message\n\
  -Q SEC       Query interval to announce in a query.  Default: 125\n\
  -r SEC       Max response time of a query, decimals allowed.\n\
               Default: 10, for a group-specific query 1\n\
  -R           Send without the Router Alert option\n\
  -s ADDRESS   Source address, for a source-specific report, leave or query.\n\
               May be given more than once, requires IGMPv3 or MLDv2\n\
  -v           Print version information.\n\
  -V VER       Protocol version, IGMP 1-3 or MLD 1-2.  Default: the latest\n\
\n\
TYPE is one of:\n\
\n\
  query        Membership query, as sent by a querier.  This is the default\n\
  report       Membership report, as sent by a host that joins a group\n\
  leave        Leave, or MLD done, as sent by a host that leaves a group\n\
  solicit      Multicast router solicitation, RFC 4286\n\
  advert       Multicast router advertisement, RFC 4286\n\
  term         Multicast router termination, RFC 4286\n\n");

	return rc;
}

static uint16_t cksum(const void *buf, size_t len)
{
	const uint8_t *ptr = buf;
	uint32_t sum = 0;

	for (; len > 1; len -= 2, ptr += 2)
		sum += ptr[0] << 8 | ptr[1];
	if (len)
		sum += ptr[0] << 8;
	sum  = (sum >> 16) + (sum & 0xffff);
	sum += sum >> 16;

	return htons(~sum);
}

/* Exponent and mantissa form of large values, RFC 3376 sec. 4.1.1 and 4.1.7 */
static unsigned int float_code(unsigned int val, int mant)
{
	unsigned int limit = 1U << (mant + 3);
	unsigned int max = ((2U << mant) - 1) << 10;
	unsigned int exp = 0;

	if (val < limit)
		return val;
	if (val > max)
		val = max;

	val >>= 3;
	while (val >= 2U << mant) {
		val >>= 1;
		exp++;
	}

	return limit | exp << mant | (val & ((1U << mant) - 1));
}

static size_t put16(uint8_t *buf, unsigned int val)
{
	buf[0] = val >> 8;
	buf[1] = val;

	return 2;
}

/* Address in wire format, 4 or 16 bytes */
static size_t put_addr(uint8_t *buf, const inet_addr_t *ina)
{
	if (ina->ss_family == AF_INET6) {
		memcpy(buf, &((const struct sockaddr_in6 *)ina)->sin6_addr, 16);
		return 16;
	}

	memcpy(buf, &((const struct sockaddr_in *)ina)->sin_addr, 4);

	return 4;
}

static size_t put_sources(uint8_t *buf)
{
	size_t len = put16(buf, num_sources);
	int i;

	for (i = 0; i < num_sources; i++)
		len += put_addr(buf + len, &source[i]);

	return len;
}

/* Querier's Robustness Variable and Query Interval Code, then the sources */
static size_t put_query_tail(uint8_t *buf)
{
	buf[0] = opt_robust & 7;
	buf[1] = float_code(opt_interval, 4);

	return 2 + put_sources(buf + 2);
}

/* One group record, the same layout in IGMPv3 and MLDv2 reports */
static size_t put_record(uint8_t *buf, int type)
{
	size_t len = 2;

	if (type == LEAVE)
		buf[0] = num_sources ? BLOCK_OLD_SOURCES : CHANGE_TO_INCLUDE;
	else
		buf[0] = num_sources ? ALLOW_NEW_SOURCES : CHANGE_TO_EXCLUDE;
	buf[1] = 0;

	len += put16(buf + len, num_sources);
	len += put_addr(buf + len, &group);
	for (int i = 0; i < num_sources; i++)
		len += put_addr(buf + len, &source[i]);

	return len;
}

/* Multicast router discovery, RFC 4286, padded to 8 bytes for Linux receivers */
static size_t put_mrdisc(uint8_t *buf, int base, int type)
{
	buf[0] = base + (type == SOLICIT ? 1 : 2);
	if (type == ADVERT) {
		buf[0] = base;
		buf[1] = 20;
		put16(buf + 4, opt_interval);
		put16(buf + 6, opt_robust);
	}

	return 8;
}

static size_t build_igmp(uint8_t *buf, int type, const char **dst)
{
	size_t len = 8;

	switch (type) {
	case QUERY:
		buf[0] = 0x11;
		if (opt_version == 3) {
			buf[1] = float_code(opt_resp, 4);
			len += put_query_tail(buf + 8);
		} else if (opt_version == 2)
			buf[1] = opt_resp > 255 ? 255 : opt_resp;
		put_addr(buf + 4, &group);
		*dst = has_group ? NULL : "224.0.0.1";
		break;

	case REPORT:
	case LEAVE:
		if (opt_version == 3) {
			buf[0] = 0x22;
			put16(buf + 6, 1);
			len += put_record(buf + 8, type);
			*dst = "224.0.0.22";
			break;
		}

		if (type == LEAVE) {
			buf[0] = 0x17;
			*dst = "224.0.0.2";
		} else {
			buf[0] = opt_version == 1 ? 0x12 : 0x16;
			*dst = NULL;
		}
		put_addr(buf + 4, &group);
		break;

	default:
		len = put_mrdisc(buf, 0x30, type);
		*dst = type == SOLICIT ? "224.0.0.2" : "224.0.0.106";
		break;
	}

	put16(buf + 2, ntohs(cksum(buf, len)));

	return len;
}

/* The kernel fills in the ICMPv6 checksum */
static size_t build_mld(uint8_t *buf, int type, const char **dst)
{
	size_t len = 24;

	switch (type) {
	case QUERY:
		buf[0] = 130;
		if (opt_version == 2) {
			put16(buf + 4, float_code(opt_resp * 100, 12));
			len += put_query_tail(buf + 24);
		} else
			put16(buf + 4, opt_resp * 100 > 65535 ? 65535 : opt_resp * 100);
		put_addr(buf + 8, &group);
		*dst = has_group ? NULL : "ff02::1";
		break;

	case REPORT:
	case LEAVE:
		if (opt_version == 2) {
			buf[0] = 143;
			put16(buf + 6, 1);
			len = 8 + put_record(buf + 8, type);
			*dst = "ff02::16";
			break;
		}

		buf[0] = type == LEAVE ? 132 : 131;
		put_addr(buf + 8, &group);
		*dst = type == LEAVE ? "ff02::2" : NULL;
		break;

	default:
		len = put_mrdisc(buf, 151, type);
		*dst = type == SOLICIT ? "ff02::2" : "ff02::6a";
		break;
	}

	return len;
}

#ifndef __linux__
/* The BSDs select the outbound interface by its address */
static struct in_addr ifaddr4(void)
{
	struct in_addr addr = { 0 };
	struct ifaddrs *ifa, *ifap;

	if (getifaddrs(&ifap)) {
		perror("getifaddrs");
		exit(1);
	}

	for (ifa = ifap; ifa; ifa = ifa->ifa_next) {
		if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET || strcmp(ifa->ifa_name, opt_ifname))
			continue;

		addr = ((struct sockaddr_in *)ifa->ifa_addr)->sin_addr;
		break;
	}
	freeifaddrs(ifap);

	if (!addr.s_addr) {
		fprintf(stderr, "No IPv4 address on %s, use -i\n", opt_ifname);
		exit(1);
	}

	return addr;
}
#endif

/*
 * The IP packet around @msg, from the address of -i to @to, with TTL 1
 * and Router Alert, for sending on the link layer.
 */
static size_t build_packet(uint8_t *pkt, uint8_t *msg, size_t len, const inet_addr_t *to)
{
	size_t hlen;

	if (to->ss_family == AF_INET6) {
		struct {
			uint8_t src[16], dst[16];
			uint8_t len[4], zero[3], nxt;
		} ph = { .nxt = IPPROTO_ICMPV6 };
		uint32_t sum;

		hlen = opt_alert ? 48 : 40;
		memset(pkt, 0, hlen);
		pkt[0] = 0x60;
		put16(pkt + 4, hlen - 40 + len);
		pkt[6] = opt_alert ? IPPROTO_HOPOPTS : IPPROTO_ICMPV6;
		pkt[7] = 1;
		put_addr(pkt + 8, &from);
		put_addr(pkt + 24, to);
		if (opt_alert) {
			/* Hop-by-Hop with Router Alert for MLD, RFC 2711, and PadN */
			const uint8_t hbh[8] = { IPPROTO_ICMPV6, 0, 5, 2, 0, 0, 1, 0 };

			memcpy(pkt + 40, hbh, sizeof(hbh));
		}

		/* ICMPv6 checksum with the pseudo-header, RFC 8200 sec. 8.1 */
		memcpy(ph.src, pkt + 8, 32);
		put16(ph.len + 2, len);
		sum  = (uint16_t)~ntohs(cksum(&ph, sizeof(ph)));
		sum += (uint16_t)~ntohs(cksum(msg, len));
		sum  = (sum >> 16) + (sum & 0xffff);
		sum += sum >> 16;
		put16(msg + 2, ~sum);
	} else {
		hlen = opt_alert ? 24 : 20;
		memset(pkt, 0, hlen);
		pkt[0] = 0x40 | hlen >> 2;
		pkt[1] = 0xc0;
		put16(pkt + 2, hlen + len);
		pkt[6] = 0x40;
		pkt[8] = 1;
		pkt[9] = IPPROTO_IGMP;
		put_addr(pkt + 12, &from);
		put_addr(pkt + 16, to);
		if (opt_alert) {
			pkt[20] = 0x94;
			pkt[21] = 4;
		}
		put16(pkt + 10, ntohs(cksum(pkt, hlen)));
	}

	memcpy(pkt + hlen, msg, len);

	return hlen + len;
}

/* Ethernet address of a multicast group, RFC 1112 sec. 6.4 and RFC 2464 sec. 7 */
static void group_mac(uint8_t *mac, const inet_addr_t *to)
{
	if (to->ss_family == AF_INET6) {
		const uint8_t *addr = ((const struct sockaddr_in6 *)to)->sin6_addr.s6_addr;

		mac[0] = mac[1] = 0x33;
		memcpy(mac + 2, addr + 12, 4);
	} else {
		uint32_t addr = ntohl(((const struct sockaddr_in *)to)->sin_addr.s_addr);

		mac[0] = 0x01;
		mac[1] = 0x00;
		mac[2] = 0x5e;
		mac[3] = (addr >> 16) & 0x7f;
		mac[4] = addr >> 8;
		mac[5] = addr;
	}
}

/*
 * Send an IP packet on the link layer, the only way to choose the source
 * address freely: the kernel replaces 0.0.0.0 and :: on a raw IP socket.
 */
#ifdef __linux__
static int link_open(int ifindex)
{
	int sd;

	(void)ifindex;
	sd = socket(AF_PACKET, SOCK_DGRAM, 0);
	if (sd < 0) {
		perror("Failed opening packet socket");
		exit(1);
	}

	return sd;
}

static ssize_t link_send(int sd, int ifindex, const inet_addr_t *to, const uint8_t *pkt, size_t len)
{
	struct sockaddr_ll sll = {
		.sll_family   = AF_PACKET,
		.sll_protocol = htons(to->ss_family == AF_INET6 ? 0x86dd : 0x0800),
		.sll_ifindex  = ifindex,
		.sll_halen    = 6,
	};

	group_mac(sll.sll_addr, to);

	return sendto(sd, pkt, len, 0, (struct sockaddr *)&sll, sizeof(sll));
}
#else
static uint8_t ifmac[6];

static int link_open(int ifindex)
{
	struct ifaddrs *ifa, *ifap;
	struct ifreq ifr = { 0 };
	int on = 1;
	int sd, i;

	(void)ifindex;
	sd = open("/dev/bpf", O_WRONLY);
	for (i = 0; sd < 0 && i < 10; i++) {
		char dev[16];

		snprintf(dev, sizeof(dev), "/dev/bpf%d", i);
		sd = open(dev, O_WRONLY);
	}
	if (sd < 0) {
		perror("Failed opening /dev/bpf");
		exit(1);
	}

	strlcpy(ifr.ifr_name, opt_ifname, sizeof(ifr.ifr_name));
	if (ioctl(sd, BIOCSETIF, &ifr) || ioctl(sd, BIOCSHDRCMPLT, &on)) {
		perror("Failed setting up /dev/bpf");
		exit(1);
	}

	if (getifaddrs(&ifap)) {
		perror("getifaddrs");
		exit(1);
	}
	for (ifa = ifap; ifa; ifa = ifa->ifa_next) {
		struct sockaddr_dl *sdl = (struct sockaddr_dl *)ifa->ifa_addr;

		if (!sdl || sdl->sdl_family != AF_LINK || strcmp(ifa->ifa_name, opt_ifname))
			continue;
		if (sdl->sdl_alen == sizeof(ifmac))
			memcpy(ifmac, LLADDR(sdl), sizeof(ifmac));
		break;
	}
	freeifaddrs(ifap);

	return sd;
}

static ssize_t link_send(int sd, int ifindex, const inet_addr_t *to, const uint8_t *pkt, size_t len)
{
	uint8_t frame[14 + 48 + 32 + MAXSRC * 16];

	(void)ifindex;
	group_mac(frame, to);
	memcpy(frame + 6, ifmac, sizeof(ifmac));
	put16(frame + 12, to->ss_family == AF_INET6 ? 0x86dd : 0x0800);
	memcpy(frame + 14, pkt, len);

	return write(sd, frame, 14 + len);
}
#endif

/* MLD is sent from the link-local address, RFC 2710 sec. 3 */
static int bind_linklocal(int sd, int ifindex)
{
	struct sockaddr_in6 sin6 = { 0 };
	struct ifaddrs *ifa, *ifap;

	if (getifaddrs(&ifap))
		return -1;

	for (ifa = ifap; ifa; ifa = ifa->ifa_next) {
		struct sockaddr_in6 *addr = (struct sockaddr_in6 *)ifa->ifa_addr;

		if (!addr || addr->sin6_family != AF_INET6 || strcmp(ifa->ifa_name, opt_ifname))
			continue;
		if (!IN6_IS_ADDR_LINKLOCAL(&addr->sin6_addr))
			continue;

		sin6 = *addr;
		break;
	}
	freeifaddrs(ifap);

	if (sin6.sin6_family != AF_INET6) {
		fprintf(stderr, "No link-local address on %s\n", opt_ifname);
		exit(1);
	}

	/* the BSDs keep the scope in the address */
	sin6.sin6_addr.s6_addr[2] = sin6.sin6_addr.s6_addr[3] = 0;
	sin6.sin6_scope_id = ifindex;

	return bind(sd, (struct sockaddr *)&sin6, sizeof(sin6));
}

/* Raw socket for IGMP or MLD on @ifindex: TTL 1 and Router Alert */
static int sock_open(int family, int ifindex)
{
	int ttl = 1;
	int sd;

	if (family == AF_INET6) {
		/* Hop-by-Hop with Router Alert for MLD, RFC 2711, and PadN */
		uint8_t hbh[8] = { 0, 0, 5, 2, 0, 0, 1, 0 };

		sd = socket(AF_INET6, SOCK_RAW, IPPROTO_ICMPV6);
		if (sd < 0)
			goto fail;

		if (bind_linklocal(sd, ifindex) ||
		    setsockopt(sd, IPPROTO_IPV6, IPV6_MULTICAST_IF, &ifindex, sizeof(ifindex)) ||
		    setsockopt(sd, IPPROTO_IPV6, IPV6_MULTICAST_HOPS, &ttl, sizeof(ttl)))
			goto fail;
		if (opt_alert && setsockopt(sd, IPPROTO_IPV6, IPV6_HOPOPTS, hbh, sizeof(hbh)))
			goto fail;
	} else {
#ifdef __linux__
		struct ip_mreqn imr = { .imr_ifindex = ifindex };
#else
		struct in_addr imr = ifaddr4();
#endif
		uint8_t ra[4] = { 0x94, 4, 0, 0 };

		sd = socket(AF_INET, SOCK_RAW, IPPROTO_IGMP);
		if (sd < 0)
			goto fail;

		if (setsockopt(sd, IPPROTO_IP, IP_MULTICAST_IF, &imr, sizeof(imr)) ||
		    setsockopt(sd, IPPROTO_IP, IP_MULTICAST_TTL, &ttl, sizeof(ttl)))
			goto fail;
		if (opt_alert && setsockopt(sd, IPPROTO_IP, IP_OPTIONS, ra, sizeof(ra)))
			goto fail;
	}

	return sd;
fail:
	perror("Failed opening raw socket");
	if (errno == EPERM || errno == EACCES)
		fprintf(stderr, "mprobe needs root, or CAP_NET_RAW.\n");
	exit(1);
}

int main(int argc, char *argv[])
{
	uint8_t buf[32 + MAXSRC * 16] = { 0 };
	uint8_t pkt[48 + sizeof(buf)];
	char src[INET_ADDRSTR_LEN + 8] = "";
	int family = 0, type = QUERY;
	const char *dst = NULL;
	char str[INET_ADDRSTR_LEN];
	inet_addr_t to;
	int ifindex;
	size_t len;
	int sd, c;

	opt_count = 1;
	while ((c = getopt(argc, argv, "46c:g:hi:I:P:qQ:r:Rs:vV:")) != EOF) {
		switch (c) {
		case '4':
			family = AF_INET;
			break;
		case '6':
			family = AF_INET6;
			break;
		case 'c':
			opt_count = atoi(optarg);
			break;
		case 'g':
			if (inet_parse(&group, optarg, 0)) {
				fprintf(stderr, "Invalid group address %s\n", optarg);
				exit(1);
			}
			has_group = 1;
			break;
		case 'h':
			return usage(0);
		case 'i':
			if (inet_parse(&from, optarg, 0)) {
				fprintf(stderr, "Invalid address %s\n", optarg);
				exit(1);
			}
			has_from = 1;
			break;
		case 'I':
			opt_ifname = optarg;
			break;
		case 'P':
			opt_period = atoi(optarg);
			break;
		case 'q':
			opt_verbose = 0;
			break;
		case 'Q':
			opt_interval = atoi(optarg);
			break;
		case 'r':
			opt_resp = atof(optarg) * 10;
			break;
		case 'R':
			opt_alert = 0;
			break;
		case 's':
			if (num_sources >= MAXSRC) {
				fprintf(stderr, "Too many sources, max %d supported.\n", MAXSRC);
				exit(1);
			}
			if (inet_parse(&source[num_sources++], optarg, 0)) {
				fprintf(stderr, "Invalid source address %s\n", optarg);
				exit(1);
			}
			break;
		case 'v':
			printf("mprobe version %s\n", VERSION);
			return 0;
		case 'V':
			opt_version = atoi(optarg);
			break;
		default:
			fprintf(stderr, "wrong parameters!\n\n");
			return usage(1);
		}
	}

	if (optind < argc) {
		for (type = 0; type < (int)NELEMS(types); type++) {
			if (!strcmp(argv[optind], types[type]))
				break;
		}
		if (type == (int)NELEMS(types)) {
			fprintf(stderr, "Unknown message type %s\n\n", argv[optind]);
			return usage(1);
		}
	}

	if (!opt_ifname) {
		fprintf(stderr, "-I is mandatory\n");
		exit(1);
	}
	ifindex = if_nametoindex(opt_ifname);
	if (!ifindex) {
		fprintf(stderr, "No such interface %s\n", opt_ifname);
		exit(1);
	}

	if (has_group)
		family = group.ss_family;
	else if (has_from)
		family = from.ss_family;
	else if (!family)
		family = AF_INET;
	if (has_from && from.ss_family != family) {
		fprintf(stderr, "The address of -i and the group must be of the same address family\n");
		exit(1);
	}
	if ((type == REPORT || type == LEAVE) && !has_group) {
		fprintf(stderr, "A %s needs a group, use -g\n", types[type]);
		exit(1);
	}

	if (!opt_version)
		opt_version = family == AF_INET6 ? 2 : 3;
	if (opt_version < 1 || opt_version > (family == AF_INET6 ? 2 : 3)) {
		fprintf(stderr, "Invalid %s version %d\n", family == AF_INET6 ? "MLD" : "IGMP", opt_version);
		exit(1);
	}
	if (num_sources && opt_version != (family == AF_INET6 ? 2 : 3)) {
		fprintf(stderr, "Sources need IGMPv3 or MLDv2\n");
		exit(1);
	}
	for (c = 0; c < num_sources; c++) {
		if (source[c].ss_family != family) {
			fprintf(stderr, "Source and group must be of the same address family\n");
			exit(1);
		}
	}
	if (opt_resp < 0)
		opt_resp = has_group ? 10 : 100;

	group.ss_family = family;
	if (family == AF_INET6)
		len = build_mld(buf, type, &dst);
	else
		len = build_igmp(buf, type, &dst);

	/* no fixed destination, the message goes to the group itself */
	if (dst)
		inet_parse(&to, dst, 0);
	else
		to = group;
	if (family == AF_INET6)
		((struct sockaddr_in6 *)&to)->sin6_scope_id = ifindex;

	if (has_from) {
		len = build_packet(pkt, buf, len, &to);
		sd  = link_open(ifindex);
		snprintf(src, sizeof(src), " from ");
		inet_address(&from, src + 6, sizeof(src) - 6);
	} else
		sd  = sock_open(family, ifindex);

	inet_address(&to, str, sizeof(str));
	for (c = 0; c < opt_count; c++) {
		ssize_t rc;

		if (c)
			usleep(opt_period * 1000);

		if (has_from)
			rc = link_send(sd, ifindex, &to, pkt, len);
		else
			rc = sendto(sd, buf, len, 0, (struct sockaddr *)&to, inet_addrlen(&to));
		if (rc < 0) {
			perror("Failed sending");
			exit(1);
		}

		if (type >= SOLICIT) {
			logit("Sent mrdisc %s to %s on %s%s\n", types[type], str, opt_ifname, src);
		} else {
			logit("Sent %s v%d %s to %s on %s%s\n", family == AF_INET6 ? "MLD" : "IGMP",
			      opt_version, types[type], str, opt_ifname, src);
		}
	}

	return 0;
}

/**
 * Local Variables:
 *  c-file-style: "linux"
 *  indent-tabs-mode: t
 * End:
 */
