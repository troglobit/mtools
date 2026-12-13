#!/bin/sh
# msend -n to mreceive -n, numbered messages and the ones that are lost
. "$(dirname "$0")/lib.sh"

start $peer ./mreceive -q -I vb -n -c 5 -w 3
joined 224.1.1.1
./msend -q -I va -n -c 5 -P 50
reap 0 "mreceive -n sees no loss"

# The receiver starts late and misses the first messages
start ./msend -q -I va -n -c 100 -P 50
sleep 0.3
check 1 "mreceive -n reports the messages it missed" \
	$peer ./mreceive -q -I vb -n -c 3 -w 3

finish
