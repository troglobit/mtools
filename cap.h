/*
 * cap.h -- Captures IP packets on the link layer of an interface
 */

#ifndef MTOOLS_CAP_H_
#define MTOOLS_CAP_H_

#include <stdint.h>
#include <sys/types.h>

#define CAP_SENT 1		/* also what this host sends */
#define CAP_CTRL 2		/* only IGMP and ICMPv6 */

/*
 * cap_read() returns the length of one IP packet, 0 for a frame to skip
 * and -1 when @timeout msec have passed, forever when -1.
 */
int     cap_open(const char *ifname, int family, int flags);
ssize_t cap_read(int sd, uint8_t *buf, size_t len, int timeout);

#ifndef __linux__
int     bpf_open(const char *ifname, int mode);
#endif

#endif /* MTOOLS_CAP_H_ */

/**
 * Local Variables:
 *  c-file-style: "linux"
 *  indent-tabs-mode: t
 * End:
 */
