/*
 * cap.c -- Captures IP packets on the link layer of an interface
 *
 * SOURCE CODE RELEASED TO THE PUBLIC DOMAIN
 */

#include <sys/types.h>
#include <sys/socket.h>
#include <arpa/inet.h>
#include <net/if.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#ifdef __linux__
#include <linux/filter.h>
#include <linux/if_ether.h>
#include <linux/if_packet.h>
#else
#include <fcntl.h>
#include <net/bpf.h>
#include <sys/ioctl.h>
#endif

#include "cap.h"
#include "common.h"

/*
 * All multicast is enabled on the interface: an IGMPv2 report goes to
 * the group itself, and a group nobody on this host has joined is not
 * received otherwise.
 */
#ifdef __linux__
#define NET(off) ((unsigned int)SKF_NET_OFF + (off))

/* IGMP, and ICMPv6 with or without a Hop-by-Hop header, drop the rest */
static struct sock_filter ctrl_code[] = {
	BPF_STMT(BPF_LD  | BPF_W | BPF_ABS, (unsigned int)SKF_AD_OFF + SKF_AD_PROTOCOL),
	BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, ETH_P_IP, 1, 0),
	BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, ETH_P_IPV6, 2, 8),
	BPF_STMT(BPF_LD  | BPF_B | BPF_ABS, NET(9)),
	BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, IPPROTO_IGMP, 5, 6),
	BPF_STMT(BPF_LD  | BPF_B | BPF_ABS, NET(6)),
	BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, IPPROTO_ICMPV6, 3, 0),
	BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, IPPROTO_HOPOPTS, 0, 3),
	BPF_STMT(BPF_LD  | BPF_B | BPF_ABS, NET(40)),
	BPF_JUMP(BPF_JMP | BPF_JEQ | BPF_K, IPPROTO_ICMPV6, 0, 1),
	BPF_STMT(BPF_RET | BPF_K, 0xffffffff),
	BPF_STMT(BPF_RET | BPF_K, 0),
};

static int cap_ifindex, cap_sent;

int cap_open(const char *ifname, int family, int flags)
{
	struct sock_fprog prog = { .len = NELEMS(ctrl_code), .filter = ctrl_code };
	struct packet_mreq mr = { .mr_type = PACKET_MR_ALLMULTI };
	struct sockaddr_ll sll = {
		.sll_family   = AF_PACKET,
		.sll_protocol = htons(ETH_P_ALL),
	};
	int sd;

	cap_sent    = flags & CAP_SENT;
	cap_ifindex = if_nametoindex(ifname);
	mr.mr_ifindex   = cap_ifindex;
	sll.sll_ifindex = cap_ifindex;

	/* only ETH_P_ALL sees what this host sends */
	if (!cap_sent)
		sll.sll_protocol = htons(family == AF_INET6 ? ETH_P_IPV6 : ETH_P_IP);

	/* nothing is queued before bind(), when the filter is in place */
	sd = socket(AF_PACKET, SOCK_DGRAM, 0);
	if (sd < 0 || ((flags & CAP_CTRL) && setsockopt(sd, SOL_SOCKET, SO_ATTACH_FILTER, &prog, sizeof(prog))) ||
	    bind(sd, (struct sockaddr *)&sll, sizeof(sll)) ||
	    setsockopt(sd, SOL_PACKET, PACKET_ADD_MEMBERSHIP, &mr, sizeof(mr))) {
		perror("Failed opening packet socket");
		exit(1);
	}

	return sd;
}

ssize_t cap_read(int sd, uint8_t *buf, size_t len, int timeout)
{
	struct pollfd pfd = { .fd = sd, .events = POLLIN };
	struct sockaddr_ll sll;
	socklen_t sllen = sizeof(sll);
	ssize_t num;

	if (poll(&pfd, 1, timeout) <= 0)
		return -1;

	num = recvfrom(sd, buf, len, 0, (struct sockaddr *)&sll, &sllen);
	if (num < 0 || sll.sll_ifindex != cap_ifindex)
		return 0;
	if (sll.sll_pkttype == PACKET_OUTGOING && !cap_sent)
		return 0;

	return num;
}
#else
static uint8_t *bpf_buf;
static size_t   bpf_size, bpf_len, bpf_pos;

int bpf_open(const char *ifname, int mode)
{
	struct ifreq ifr = { 0 };
	int sd, i;

	sd = open("/dev/bpf", mode);
	for (i = 0; sd < 0 && i < 10; i++) {
		char dev[16];

		snprintf(dev, sizeof(dev), "/dev/bpf%d", i);
		sd = open(dev, mode);
	}
	if (sd < 0) {
		perror("Failed opening /dev/bpf");
		exit(1);
	}

	strlcpy(ifr.ifr_name, ifname, sizeof(ifr.ifr_name));
	if (ioctl(sd, BIOCSETIF, &ifr)) {
		perror("Failed setting up /dev/bpf");
		exit(1);
	}

	return sd;
}

int cap_open(const char *ifname, int family, int flags)
{
	unsigned int size, on = 1;
	int sd;

	(void)family;
	sd = bpf_open(ifname, O_RDWR);
	if (ioctl(sd, BIOCIMMEDIATE, &on) || ioctl(sd, BIOCPROMISC, NULL) || ioctl(sd, BIOCGBLEN, &size)) {
		perror("Failed setting up /dev/bpf");
		exit(1);
	}
#ifdef BIOCSSEESENT
	on = !!(flags & CAP_SENT);
	ioctl(sd, BIOCSSEESENT, &on);
#endif

	bpf_size = size;
	bpf_buf  = malloc(bpf_size);
	if (!bpf_buf) {
		perror("malloc");
		exit(1);
	}

	return sd;
}

ssize_t cap_read(int sd, uint8_t *buf, size_t len, int timeout)
{
	struct bpf_hdr *hdr;
	uint8_t *frame;
	size_t num;
	int type;

	if (bpf_pos >= bpf_len) {
		struct pollfd pfd = { .fd = sd, .events = POLLIN };
		ssize_t rc;

		if (poll(&pfd, 1, timeout) <= 0)
			return -1;

		rc = read(sd, bpf_buf, bpf_size);
		if (rc <= 0)
			return 0;
		bpf_len = rc;
		bpf_pos = 0;
	}

	hdr      = (struct bpf_hdr *)(bpf_buf + bpf_pos);
	frame    = bpf_buf + bpf_pos + hdr->bh_hdrlen;
	num      = hdr->bh_caplen;
	bpf_pos += BPF_WORDALIGN(hdr->bh_hdrlen + hdr->bh_caplen);

	/* Ethernet only, and no VLAN tag */
	type = frame[12] << 8 | frame[13];
	if (num <= 14 || (type != 0x0800 && type != 0x86dd))
		return 0;
	num -= 14;
	if (num > len)
		num = len;
	memcpy(buf, frame + 14, num);

	return num;
}
#endif

/**
 * Local Variables:
 *  c-file-style: "linux"
 *  indent-tabs-mode: t
 * End:
 */
