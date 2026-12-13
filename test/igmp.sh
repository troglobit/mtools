#!/bin/sh
# mprobe with IGMP: queries that a member answers, and listen
. "$(dirname "$0")/lib.sh"

listener 225.1.2.3

check 0 "IGMPv3 general query is answered" \
	./mprobe -q -I va -w 1
check 0 "IGMPv2 general query is answered" \
	./mprobe -q -I va -V 2 -w 1
check 0 "IGMPv3 group query is answered" \
	./mprobe -q -I va -g 225.1.2.3 -w 1
check 1 "IGMP query for a group without members is not" \
	./mprobe -q -I va -g 225.9.9.9 -w 0.5
check 0 "IGMP proxy query from 0.0.0.0 is answered" \
	./mprobe -q -I va -i 0.0.0.0 -w 1
check 1 "mprobe -w with report requires -e" \
	./mprobe -q -I va -g 225.1.2.3 -w 1 report
check 1 "mprobe -w 0 is rejected" \
	./mprobe -q -I va -w 0

capture $peer ./mprobe -4 -I vb -w 1.5 listen
./mprobe -q -I va -V 1
./mprobe -q -I va -g 225.5.5.5 -s 1.2.3.4 -s 5.6.7.8
./mprobe -q -I va -g 225.5.5.5 report
./mprobe -q -I va -g 225.5.5.5 -V 2 report
./mprobe -q -I va -g 225.5.5.5 -V 1 report
./mprobe -q -I va -g 225.5.5.5 leave
./mprobe -q -I va -g 225.5.5.5 -V 2 leave
./mprobe -q -I va -g 225.5.5.5 -s 1.2.3.4 leave
./mprobe -q -I va -g 225.6.6.6 -R
reap 0 "mprobe listen hears IGMP"

heard "IGMPv1 general query"          "10.0.0.1 > 224.0.0.1 .*IGMP v1 query, general"
heard "IGMPv3 group and source query" "IGMP v3 query, group 225.5.5.5 {1.2.3.4, 5.6.7.8}"
heard "max response time of a query"  "query, group 225.5.5.5 {1.2.3.4, 5.6.7.8}, max resp 1.0\$"
heard "IGMPv3 report"                 "10.0.0.1 > 224.0.0.22 .*IGMP v3 report 225.5.5.5, to exclude {}"
heard "IGMPv2 report"                 "10.0.0.1 > 225.5.5.5 .*IGMP v2 report 225.5.5.5"
heard "IGMPv1 report"                 "IGMP v1 report 225.5.5.5"
heard "IGMPv3 leave"                  "IGMP v3 leave 225.5.5.5, to include {}"
heard "IGMPv2 leave"                  "10.0.0.1 > 224.0.0.2 .*IGMP v2 leave 225.5.5.5"
heard "IGMPv3 leave of a source"      "IGMP v3 leave 225.5.5.5, block {1.2.3.4}"
heard "query without Router Alert"    "query, group 225.6.6.6, max resp 1.0, no router alert"
silent "listen -4 prints no MLD"      "MLD"

finish
