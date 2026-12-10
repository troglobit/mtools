MPROBE(8) - System Manager's Manual (smm)

# NAME

**mprobe** - send and listen for IGMP, MLD and multicast router discovery messages

# SYNOPSIS

**mprobe**
\[**-46hqRv**]
\[**-c**&nbsp;*NUM*]
\[**-e**&nbsp;*TYPE*]
\[**-g**&nbsp;*GROUP*]
\[**-i**&nbsp;*ADDRESS*]
**-I**&nbsp;*INTERFACE*
\[**-P**&nbsp;*PERIOD*]
\[**-Q**&nbsp;*SEC*]
\[**-r**&nbsp;*SEC*]
\[**-s**&nbsp;*ADDRESS*]
\[...]
\[**-s**&nbsp;*ADDRESS*]
\[**-V**&nbsp;*VER*]
\[**-w**&nbsp;*SEC*]
\[*TYPE*]

# DESCRIPTION

**mprobe**
sends one protocol message of the given
*TYPE*
on an interface, the way a querier or a host would, to test multicast
routers, proxies and snooping switches.  The default is a general
query.

The messages are sent with TTL 1 and the Router Alert option, from the
address of the interface, the link-local address for IPv6.  With
**-i**
they are sent from any other address, for example as a proxy query from
0\.0.0.0, or as a report from a host that does not exist.

**mprobe**
needs root privileges, or
`CAP_NET_RAW`.

With
**-w**
it then listens for the answer, and the exit status tells if one came.
The type
**listen**
sends nothing, it prints the messages seen on the link: the time since
start, the sender, the destination and the message.  A query is printed with its max
response time, and a message without the Router Alert option is marked.
Listening is done on the link layer, on an Ethernet interface.

# OPTIONS

**-4**

> Send IGMP.  This is the default when no group is given.

**-6**

> Send MLD, when no group is given.  With
> **-g**
> the group selects the protocol.

**-c** *NUM*

> Number of messages to send, default 1.  With
> **listen**
> the number of messages to wait for.

**-e** *TYPE*

> Listen for messages of this type only.  The default is the usual answer
> to what was sent: a report to a query, a query to a leave and an advert
> to a solicit.  A report, advert and term have no usual answer, so with
> them
> **-w**
> requires
> **-e**.
> With
> **listen**
> the default is any type.

**-g** *GROUP*

> The multicast group of a report or leave.  For a query it makes the
> query group-specific, without it the query is a general query.  When
> listening, only messages for this group are counted.

**-h**

> Print the command usage.

**-i** *ADDRESS*

> The address to send from.  It does not have to be an address of this
> host.  Use 0.0.0.0 for an IGMP proxy query, RFC 4541.  The message is
> then sent on the link layer, so
> *INTERFACE*
> must be an Ethernet interface.

> A host answers an MLD query only if it comes from a link-local address,
> so a query from :: gets no answer.

**-I** *INTERFACE*

> The interface to send on.  Mandatory.

**-P** *PERIOD*

> Interval in milliseconds between messages, default 1000.

**-q**

> Quiet mode, do not log to stdout every time a message is sent.

**-Q** *SEC*

> The query interval a query announces, in the QQIC field of IGMPv3 and
> MLDv2, default 125.

**-r** *SEC*

> Max response time of a query, in seconds with decimals.  Default 10, and
> 1 for a group-specific query, but with
> **-w**
> no more than half the time to listen, so the answers arrive before
> **mprobe**
> exits.

**-R**

> Send without the Router Alert option.

**-s** *ADDRESS*

> A source address.  May be given more than once.  It makes a report or
> leave source-specific, and a query group-and-source-specific.  Requires
> IGMPv3 or MLDv2.

**-v**

> Print version information.

**-V** *VER*

> Protocol version: 1, 2 or 3 for IGMP and 1 or 2 for MLD.  The default
> is the latest.

**-w** *SEC*

> Listen for
> *SEC*
> seconds after sending, decimals allowed, and print the messages heard
> from other hosts.  The exit status is 1 if there were none.  Hosts wait
> up to the max response time before they answer, see
> **-r**.

> With
> **listen**
> this is the time to wait for the
> *NUM*
> messages of
> **-c**,
> or without
> **-c**
> for at least one.  The default is to listen forever.

# TYPES

**query**

> Membership query, as sent by a querier.

**report**

> Membership report, as sent by a host that joins a group.  For IGMPv3 and
> MLDv2 the record is a change to exclude mode, or with
> **-s**
> an allow of new sources.

**leave**

> IGMPv2 leave or MLDv1 done.  For IGMPv3 and MLDv2 a report with a change
> to include mode, or with
> **-s**
> a block of old sources.

**solicit**

> Multicast router solicitation, RFC 4286.

**advert**

> Multicast router advertisement, RFC 4286.

**term**

> Multicast router termination, RFC 4286.

**listen**

> Send nothing, print the messages seen on the link, also those this host
> sends.  Each line has the time since start in seconds, the sender, the
> destination and the message.  Every group record of an IGMPv3 or MLDv2 report is a
> message of its own, a report or a leave.

# EXAMPLE

Act as querier, then as a host that joins and leaves a group:

	# mprobe -I eth0
	Sent IGMP v3 query to 224.0.0.1 on eth0
	# mprobe -I eth0 -g 225.1.2.3 report
	Sent IGMP v3 report to 224.0.0.22 on eth0
	# mprobe -I eth0 -g 225.1.2.3 -V 2 leave
	Sent IGMP v2 leave to 224.0.0.2 on eth0

Ask who is a member of any group, and wait two seconds for the answers:

	# mprobe -I eth0 -w 2
	Sent IGMP v3 query to 224.0.0.1 on eth0
	   0.874  10.0.0.2 > 224.0.0.22     IGMP v3 report 225.1.2.3, exclude {}
	Heard 1 messages

In a script, check that a router queries the group when a host leaves
it, and that it sends at least two general queries in 30 seconds:

	mprobe -q -I eth0 -g 225.1.2.3 -V 2 -w 2 leave || echo "No query"
	mprobe -q -I eth0 -c 2 -w 30 -e query listen   || echo "No querier"

Send a proxy query, as an IGMP snooping switch would:

	# mprobe -I eth0 -i 0.0.0.0
	Sent IGMP v3 query to 224.0.0.1 on eth0 from 0.0.0.0

Ask the multicast routers on an IPv6 link to announce themselves:

	# mprobe -6 -I eth0 solicit
	Sent mrdisc solicit to ff02::2 on eth0

# SEE ALSO

mreceive(8),
msend(8)

# AUTHORS

Joachim Wiberg

Debian - December 10, 2026
