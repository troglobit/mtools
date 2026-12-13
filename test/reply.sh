#!/bin/sh
# msend -r to mreceive -r, replies that verify the path back
. "$(dirname "$0")/lib.sh"

start $peer ./mreceive -q -I vb -r -c 3 -w 3
joined 224.1.1.1
check 0 "msend -r 3 gets three replies, IPv4" \
	./msend -q -I va -c 3 -P 100 -r 3 -w 0.5
reap 0 "mreceive -r replies to three packets, IPv4"

start $peer ./mreceive -q -6 -I vb -r -c 3 -w 3
joined ff2e::1
check 0 "msend -r 3 gets three replies, IPv6" \
	./msend -q -6 -I va -c 3 -P 100 -r 3 -w 0.5
reap 0 "mreceive -r replies to three packets, IPv6"

check 1 "msend -r gets no reply without a receiver" \
	./msend -q -I va -c 2 -P 100 -r 2 -w 0.3

finish
