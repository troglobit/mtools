#!/bin/sh
# mprobe with multicast router discovery, RFC 4286, for IGMP and MLD
. "$(dirname "$0")/lib.sh"

check 1 "solicit is not answered without a router" \
	./mprobe -q -I va -w 0.5 solicit

capture $peer ./mprobe -I vb -w 1.5 listen
for type in solicit advert term; do
	./mprobe -q -I va $type
	./mprobe -q -6 -I va $type
done
reap 0 "mprobe listen hears mrdisc"

heard "IGMP mrdisc solicit" "10.0.0.1 > 224.0.0.2 .*mrdisc solicit"
heard "IGMP mrdisc advert"  "10.0.0.1 > 224.0.0.106 .*mrdisc advert"
heard "IGMP mrdisc term"    "10.0.0.1 > 224.0.0.106 .*mrdisc term"
heard "MLD mrdisc solicit"  "fe80::.* > ff02::2 .*mrdisc solicit"
heard "MLD mrdisc advert"   "fe80::.* > ff02::6a .*mrdisc advert"
heard "MLD mrdisc term"     "fe80::.* > ff02::6a .*mrdisc term"

capture $peer ./mprobe -I vb -w 1 -e advert listen
./mprobe -q -I va solicit
./mprobe -q -I va advert
reap 0 "mprobe listen -e advert hears the advert"
silent "listen -e advert prints nothing else" "solicit"

finish
