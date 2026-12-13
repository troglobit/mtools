#!/bin/sh
# mreceive -S, receives without joining the group
. "$(dirname "$0")/lib.sh"

capture $peer ./mreceive -S -I vb -g 225.7.7.7 -c 3 -w 3
check 1 "mreceive -S does not join the group" \
	member 225.7.7.7
./msend -q -I va -g 225.7.7.7 -c 3 -P 100 -t 4
reap 0 "mreceive -S gets three packets, IPv4"
heard "mreceive -S prints the sender and the TTL" "msg 1, TTL 4, from \[10.0.0.1\]:4444:"

capture $peer ./mreceive -q -S -I vb -g ff3e::7 -c 3 -w 3
./msend -q -I va -g ff3e::7 -c 3 -P 100
reap 0 "mreceive -S gets three packets, IPv6"

capture ./mreceive -q -S -I va -g 225.7.7.7 -c 3 -w 3
./msend -q -I va -g 225.7.7.7 -c 3 -P 100
reap 0 "mreceive -S sees what this host sends"

capture $peer ./mreceive -q -S -I vb -g 225.7.7.7 -c 4 -w 1.5
./msend -q -I va -g 225.7.7.8 -c 3 -P 100
./msend -q -I va -g 225.7.7.7 -p 5555 -c 3 -P 100
./msend -q -I va -g 225.7.7.7 -c 3 -P 100
reap 1 "mreceive -S counts only its group and port"

check 1 "mreceive -S requires -I" \
	./mreceive -q -S -w 0.5

# A link-local sender, and a second interface in the peer whose route to
# fe80::/64 comes first: the reply must still leave on vb
ip -6 addr del 2001:db8::1/64 dev va
$peer ip link add dummy0 type dummy
$peer ip link set dummy0 up
$peer ip link set vb down
$peer ip link set vb up
until_ok linklocal

capture $peer ./mreceive -q -S -r -I vb -g ff3e::7 -c 3 -w 3
check 0 "mreceive -S -r replies on its interface to a link-local sender" \
	./msend -q -I va -g ff3e::7 -c 3 -P 100 -r 3 -w 0.5
reap 0 "mreceive -S -r gets three packets"

finish
