/*
 * mreceive.c  -- Prints UDP messages received from a multicast group. 
 * 
 * (c)  Jianping Wang, Yvan Pointurier, Jorg Liebeherr, 2002
 *      Multimedia Networks Group, University of Virginia
 *
 * SOURCE CODE RELEASED TO THE PUBLIC DOMAIN
 * 
 * version 2.0 - 5/20/2002
 * version 2.1 - 12/4/2002
 *	Update version display. 
 * version 2.2 - 05/17/2003
 *      Assign default values to parameters . The usage information is 
 *      changed according to README_mreceive.txt
 * 
 * Based on this public domain program:
 * u_mctest.c            (c) Bob Quinn           2/4/97
 * 
 */

#include <net/if.h>
#include <poll.h>
#include <time.h>

#include "cap.h"
#include "common.h"

#define MAXIP     16

static struct timespec start;
static int opt_wait;		/* -w, msec */


static int usage(int rc)
{
	printf("\
Usage: mreceive [-46hnqrSv] [-g GROUP] [-i ADDR] ... [-i ADDR] [-I INTERFACE]\n\
                [-c NUM] [-p PORT] [-s ADDR] [-w SEC]\n\
\n\
  -4 | -6      Select IPv4 or IPv6, use with -I, when -i is not used\n\
  -c NUM       Exit after receiving NUM packets.  Default: receive forever\n\
  -g GROUP     IP multicast group address to listen to.\n\
               Default for IPv4: 224.1.1.1, IPv6: ff2e::1\n\
  -h           This help text.\n\
  -i ADDRESS   IP addresses of one or more interfaces to listen for the given\n\
               multicast group.  Default: the system default interface.\n\
  -I INTERFACE The interface on which to receive. Can be specified as an\n\
               alternative to -i.\n\
  -n           Interpret the contents of the message as a number instead of\n\
               a string of characters.  Use this with `msend -n`.  A lost,\n\
               duplicate or reordered message gives exit status 1\n\
  -p PORT      UDP port number used in the multicast packets.  Default: 4444\n\
  -q           Quiet, don't print every received packet, errors still printed\n\
  -r           Reply to the sender of every packet, for `msend -r`\n\
  -s ADDRESS   Source IP address for source-specific filtering (SSM)\n\
  -S           Sniff, receive without joining the group.  Sees the packets\n\
               on INTERFACE, also those this host sends or forwards, and\n\
               sends no IGMP or MLD report.  Needs -I, and root\n\
  -v           Print version information.\n\
  -w SEC       Exit after SEC seconds, decimals allowed, with status 1 unless\n\
               the NUM packets of -c, or without -c at least one packet, were\n\
               received\n\n");

	return rc;
}

/* Msec left of -w, 0 when the time is up and -1 without -w */
static int time_left(void)
{
	struct timespec now;
	long left;

	if (!opt_wait)
		return -1;

	clock_gettime(CLOCK_MONOTONIC, &now);
	left = opt_wait - (now.tv_sec - start.tv_sec) * 1000 - (now.tv_nsec - start.tv_nsec) / 1000000;

	return left > 0 ? left : 0;
}

static unsigned int get16(const uint8_t *buf)
{
	return buf[0] << 8 | buf[1];
}

static void *addr_of(const inet_addr_t *ina)
{
	if (ina->ss_family == AF_INET6)
		return &((struct sockaddr_in6 *)ina)->sin6_addr;

	return &((struct sockaddr_in *)ina)->sin_addr;
}

/*
 * The UDP payload of the IP packet @pkt, if it is for @group and its
 * port, and from @source if set.  Returns its length, or -1.
 */
static int udp_payload(const uint8_t *pkt, size_t len, const inet_addr_t *group, const inet_addr_t *source,
		       inet_addr_t *from, int *ttl, char *msg, size_t msglen)
{
	const uint8_t *udp, *src, *dst;
	size_t alen, hlen, num;

	if (len < 20)
		return -1;

	if (pkt[0] >> 4 == 4 && group->ss_family == AF_INET) {
		/* not a fragment, either */
		hlen = (pkt[0] & 15) * 4;
		if (hlen < 20 || pkt[9] != IPPROTO_UDP || (get16(pkt + 6) & 0x3fff))
			return -1;

		alen = 4;
		src  = pkt + 12;
		*ttl = pkt[8];
	} else if (pkt[0] >> 4 == 6 && group->ss_family == AF_INET6) {
		hlen = 40;
		if (len < hlen || pkt[6] != IPPROTO_UDP)
			return -1;

		alen = 16;
		src  = pkt + 8;
		*ttl = pkt[7];
	} else
		return -1;

	dst = src + alen;
	if (memcmp(dst, addr_of(group), alen))
		return -1;
	if (source && memcmp(src, addr_of(source), alen))
		return -1;

	udp = pkt + hlen;
	if (len < hlen + 8 || get16(udp + 2) != inet_port(group) || get16(udp + 4) < 8)
		return -1;

	/* the port is in the same place in sockaddr_in and sockaddr_in6 */
	memset(from, 0, sizeof(*from));
	from->ss_family = group->ss_family;
	memcpy(addr_of(from), src, alen);
	((struct sockaddr_in *)from)->sin_port = htons(get16(udp));

	num = get16(udp + 4) - 8;
	if (num > len - hlen - 8)
		num = len - hlen - 8;
	if (num > msglen)
		num = msglen;
	memcpy(msg, udp + 8, num);

	return num;
}

/* Like sock_recv(), for -S.  Returns -1 when the time of -w is up */
static int sniff(int sd, const inet_addr_t *group, const inet_addr_t *source,
		 inet_addr_t *from, int *ttl, char *msg, size_t msglen)
{
	uint8_t pkt[9216];

	for (;;) {
		int left = time_left();
		ssize_t len;
		int num;

		if (!left)
			return -1;

		len = cap_read(sd, pkt, sizeof(pkt), left);
		if (len < 0)
			return -1;

		num = udp_payload(pkt, len, group, source, from, ttl, msg, msglen);
		if (num < 0)
			continue;

		/* a reply to a link-local sender needs the interface */
		if (from->ss_family == AF_INET6)
			((struct sockaddr_in6 *)from)->sin6_scope_id = if_nametoindex(opt_ifname);

		return num;
	}
}

int main(int argc, char *argv[])
{
	inet_addr_t *source = NULL, group;
	inet_addr_t ifaddr[MAXIP];
	size_t num_ifaddr = 0;
	char pkt[sizeof(REPLY) + BUFSIZE] = REPLY;
	char *msg = pkt + strlen(REPLY);
	int opt_reply = 0;
	int opt_sniff = 0;
	int reply_sd = -1;
	int starttime;
	int prev = 0;
	int lost = 0;
	int ret, c;
	int num;
	int sd;

	while ((c = getopt(argc, argv, "46c:g:hi:I:np:qrs:Svw:")) != EOF) {
		switch (c) {
		case '4':
			opt_family = AF_INET; /* for completeness */
			break;
		case '6':
			opt_family = AF_INET6;
			break;
		case 'c':
			opt_count = atoi(optarg);
			break;
		case 'g':
			group_addr = optarg;
			break;
		case 'h':
			return usage(0);
		case 'i':
			if (num_ifaddr >= NELEMS(ifaddr)) {
				fprintf(stderr, "Too many addresses, max %zu supported.\n", NELEMS(ifaddr));
				exit(1);
			}

			ret = inet_parse(&ifaddr[num_ifaddr], optarg, 0);
			if (ret)
				exit(1);

			opt_family = ifaddr[num_ifaddr++].ss_family;
			break;
		case 'I':
			if (opt_ifname) {
				fprintf(stderr, "Single interface expected\n");
				exit(1);
			}

			opt_ifname = optarg;
			break;
		case 'n':
			opt_isnum = 1;
			break;
		case 'p':
			group_port = atoi(optarg);
			break;
		case 'q':
			opt_verbose = 0;
			break;
		case 'r':
			opt_reply = 1;
			break;
		case 's':
			if (source) {
				fprintf(stderr, "Only single source filtering supported currently.\n");
				exit(1);
			}
			source = calloc(1, sizeof(inet_addr_t));
			if (!source) {
				perror("calloc");
				exit(1);
			}
			ret = inet_parse(source, optarg, 0);
			if (ret)
				exit(1);
			break;
		case 'S':
			opt_sniff = 1;
			break;
		case 'v':
			printf("mreceive version %s\n", VERSION);
			return 0;
		case 'w':
			opt_wait = atof(optarg) * 1000;
			if (opt_wait < 1) {
				fprintf(stderr, "Invalid time %s\n", optarg);
				exit(1);
			}
			break;
		default:
			fprintf(stderr, "wrong parameters!\n\n");
			return usage(1);
		}
	}

	if (group_addr == NULL) {
		if (opt_family == AF_INET)
			group_addr = TEST_ADDR_IPV4;
		else if (opt_family == AF_INET6)
			group_addr = TEST_ADDR_IPV6;
		else
			exit(1);
	}

	ret = inet_parse(&group, group_addr, group_port);
	if (ret)
		exit(1);

	if (group.ss_family == AF_INET6 && num_ifaddr) {
		fprintf(stderr, "Joining IPv6 groups by source address not supported, use -I\n");
		exit(1);
	}

	if (group.ss_family == AF_INET6 && !opt_ifname) {
		fprintf(stderr, "-I is mandatory with IPv6\n");
		exit(1);
	}

	if (opt_sniff) {
		if (!opt_ifname || num_ifaddr) {
			fprintf(stderr, "-S needs -I, and does not work with -i\n");
			exit(1);
		}

		sd = cap_open(opt_ifname, group.ss_family, CAP_SENT);
	} else {
		/* get a datagram socket */
		sd = sock_create(&group, opt_ifname);
		if (sd < 0)
			exit(1);

		/* join the multicast group. */
		ret = sock_mc_join(sd, source, &group, opt_ifname, num_ifaddr, ifaddr);
		if (ret)
			exit(1);

		sock_recv_ttl(sd);
	}

	/* replies are not sent from the socket bound to the group */
	if (opt_reply) {
		reply_sd = socket(group.ss_family, SOCK_DGRAM, 0);
		if (reply_sd < 0) {
			perror("socket");
			exit(1);
		}
	}

	logit("Now receiving from multicast group: [%s]:%d\n", group_addr, group_port);

	if (opt_wait > 0)
		clock_gettime(CLOCK_MONOTONIC, &start);

	for (num = 0; !opt_count || num < opt_count; num++) {
		char from_buf[INET_ADDRSTR_LEN];
		inet_addr_t from = group;
		static int counter = 1;
		const char *from_str;
		char ttl_str[24] = "";
		socklen_t len;
		int ttl;

		if (opt_sniff) {
			ret = sniff(sd, &group, source, &from, &ttl, msg, BUFSIZE);
			if (ret < 0)
				break;
		} else {
			struct pollfd pfd = { .fd = sd, .events = POLLIN };
			int left = time_left();

			if (!left || (left > 0 && poll(&pfd, 1, left) <= 0))
				break;

			/* receive from the multicast address */
			ret = sock_recv(sd, msg, BUFSIZE, &from, &ttl);
			if (ret < 0) {
				perror("recvmsg");
				exit(1);
			}
		}
		msg[ret] = 0;
		len = inet_addrlen(&from);
		if (ttl >= 0)
			snprintf(ttl_str, sizeof(ttl_str), ", TTL %d,", ttl);

		from_str = inet_address(&from, from_buf, sizeof(from_buf));
		if (!from_str) {
			perror("inet_ntop");
			exit(1);
		}

		if (opt_reply && sendto(reply_sd, pkt, strlen(REPLY) + ret, 0, (struct sockaddr *)&from, len) < 0)
			perror("Failed sending reply");

		if (opt_isnum) {
			int now, curr = atoi(msg);
			struct timeval tv;

			gettimeofday(&tv, NULL);
			if (num == 0)
				/* 500 to adjust for already executed instructions */
				starttime = tv.tv_sec * 1000000 + tv.tv_usec - 500;

			now = tv.tv_sec * 1000000 + tv.tv_usec - starttime;
			logit("%5d\t[%s]:%5d\t%d.%03d\t%5u\n", counter, from_str, inet_port(&from),
			      now / 1000000, (now % 1000000) / 1000, curr);

			if (curr > prev + 1) {
				lost += curr - prev - 1;
				if (prev + 1 == curr - 1)
					printf("****************\nMessage not received: %d\n****************\n", prev + 1);
				else
					printf("****************\nMessages not received: %d to %d\n****************\n",
					       prev + 1, curr - 1);
			}
			if (curr == prev) {
				lost++;
				printf("Duplicate message received: %d\n", curr);
			}
			if (curr < prev && ++lost)
				printf("****************\nGap detected: %d from %d\n****************\n", curr, prev);
			prev = curr;
		} else {
			logit("Receive msg %d%s from [%s]:%d: %s\n", counter, ttl_str, from_str, inet_port(&from), msg);
		}
		counter++;
	}

	logit("Received %d messages\n", num);

	return lost || num < (opt_count ? opt_count : 1);
}

/**
 * Local Variables:
 *  c-file-style: "linux"
 *  indent-tabs-mode: t
 * End:
 */
