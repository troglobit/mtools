#!/bin/sh
# msend to mreceive, the options that select and count packets
. "$(dirname "$0")/lib.sh"

start $peer ./mreceive -q -I vb -c 3 -w 3
joined 224.1.1.1
./msend -q -I va -c 3 -P 100
reap 0 "mreceive -c 3 gets three packets, IPv4"

start $peer ./mreceive -q -6 -I vb -c 3 -w 3
joined ff2e::1
./msend -q -6 -I va -c 3 -P 100
reap 0 "mreceive -c 3 gets three packets, IPv6"

check 1 "mreceive -w 0.5 gives up when nothing is sent" \
	$peer ./mreceive -q -I vb -c 3 -w 0.5
check 1 "mreceive -w 0 is rejected" \
	$peer ./mreceive -q -I vb -w 0

start $peer ./mreceive -I vb -c 1 -w 3
joined 224.1.1.1
./msend -q -I va -c 1 -t 5
reap 0 "mreceive gets one packet"
heard "mreceive prints the port of the sender" "\[10.0.0.1\]:4444:"
heard "mreceive prints the TTL"                "msg 1, TTL 5, from"

start $peer ./mreceive -6 -I vb -c 1 -w 3
joined ff2e::1
./msend -q -6 -I va -c 1 -t 7
reap 0 "mreceive gets one packet, IPv6"
heard "mreceive prints the hop limit" "msg 1, TTL 7, from"

start $peer ./mreceive -q -I vb -g 232.1.2.3 -s 10.0.0.1 -c 2 -w 3
joined 232.1.2.3
./msend -q -I va -g 232.1.2.3 -c 2 -P 100
reap 0 "mreceive -s gets packets from that source"

finish
