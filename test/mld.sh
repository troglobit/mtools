#!/bin/sh
# mprobe with MLD: queries that a member answers, and listen
. "$(dirname "$0")/lib.sh"

listener ff3e::1234

check 0 "MLDv2 general query is answered" \
	./mprobe -q -6 -I va -w 1
check 0 "MLDv2 group query is answered" \
	./mprobe -q -I va -g ff3e::1234 -w 1
check 0 "MLDv1 group query is answered" \
	./mprobe -q -I va -g ff3e::1234 -V 1 -w 1
check 1 "MLD query for a group without members is not" \
	./mprobe -q -I va -g ff3e::9999 -w 0.5
check 1 "MLD query from :: is not" \
	./mprobe -q -6 -I va -i :: -w 0.5
check 0 "MLD query from another link-local address is" \
	./mprobe -q -6 -I va -i fe80::1234 -w 1

capture $peer ./mprobe -6 -I vb -w 1.5 listen
./mprobe -q -I va -g ff3e::5 report
./mprobe -q -I va -g ff3e::5 -V 1 report
./mprobe -q -I va -g ff3e::5 leave
./mprobe -q -I va -g ff3e::5 -V 1 leave
./mprobe -q -I va -g ff3e::5
./mprobe -q -I va -g ff3e::5 -V 1
./mprobe -q -6 -I va -R
reap 0 "mprobe listen hears MLD"

heard "MLDv2 report"               "fe80::.* > ff02::16 .*MLD v2 report ff3e::5, to exclude {}"
heard "MLDv1 report"               "fe80::.* > ff3e::5 .*MLD v1 report ff3e::5"
heard "MLDv2 leave"                "MLD v2 leave ff3e::5, to include {}"
heard "MLDv1 done"                 "fe80::.* > ff02::2 .*MLD v1 leave ff3e::5"
heard "MLDv2 group query"          "fe80::.* > ff3e::5 .*MLD v2 query, group ff3e::5, max resp 1.0\$"
heard "MLDv1 group query"          "MLD v1 query, group ff3e::5"
heard "query without Router Alert" "MLD v2 query, general, max resp 10.0, no router alert"
silent "listen -6 prints no IGMP"  "IGMP"

# va also has a global address, which the kernel prefers for some groups
! grep "MLD" "$bg" | grep -v "  fe80::" >"$log"
result $? 0 "MLD is sent from the link-local address" "$log"

finish
