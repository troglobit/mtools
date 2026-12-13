# Shared by the tests: TAP output, and two network namespaces joined by a
# veth pair.  The test runs in the one with interface va, 10.0.0.1 and
# 2001:db8::1, and reaches the other with $peer: vb, 10.0.0.2 and
# 2001:db8::2.  Needs root, or unprivileged user namespaces, and iproute2.
#
# A test sources this file first, and ends with finish.

top=$(cd "$(dirname "$0")/.." && pwd)

skip_all()
{
	echo "1..0 # SKIP $*"
	exit 0
}

if [ -z "$MTOOLS_CHECK" ]; then
	for cmd in unshare nsenter ip; do
		command -v $cmd >/dev/null || skip_all "$cmd not found"
	done
	for tool in msend mreceive mprobe; do
		[ -x "$top/$tool" ] || skip_all "$tool not built, run make first"
	done

	opt=-rn
	[ "$(id -u)" -eq 0 ] && opt=-n
	unshare $opt true 2>/dev/null || skip_all "cannot create a network namespace, try as root"

	MTOOLS_CHECK=1 exec unshare $opt sh "$0" "$@"
fi

cd "$top" || exit 1
tmp=$(mktemp -d) || exit 1
log=$tmp/log
bg=$tmp/bg
num=0
fail=0
pids=

cleanup()
{
	kill $pids 2>/dev/null
	rm -rf "$tmp"
}
trap cleanup EXIT
trap 'exit 1' INT TERM HUP

# result STATUS EXPECTED DESCRIPTION FILE, the file has the output
result()
{
	num=$((num + 1))
	if [ "$1" -eq "$2" ]; then
		echo "ok $num - $3"
	else
		fail=$((fail + 1))
		echo "not ok $num - $3"
		echo "# exit status $1, expected $2"
		sed 's/^/# /' "$4"
	fi
}

finish()
{
	echo "1..$num"
	[ $fail -eq 0 ]
	exit
}

# until_ok COMMAND... retries it for up to five seconds
until_ok()
{
	for i in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20 21 22 23 24 25; do
		"$@" && return 0
		sleep 0.2
	done

	return 1
}

# check STATUS DESCRIPTION COMMAND...
check()
{
	want=$1
	desc=$2
	shift 2

	"$@" >"$log" 2>&1
	result $? "$want" "$desc" "$log"
}

# start COMMAND... runs it in the background, reap STATUS DESCRIPTION
# waits for it.  Only one at a time.
start()
{
	"$@" >"$bg" 2>&1 &
	bgpid=$!
	pids="$pids $bgpid"
}

capturing()
{
	{ cat /proc/net/packet; $peer cat /proc/net/packet; } | awk '$5 > 0 { found = 1 } END { exit !found }'
}

# capture COMMAND... is start for mprobe listen and mreceive -S, which
# join no group: it waits for their packet socket to be bound
capture()
{
	start "$@"
	until_ok capturing
}

reap()
{
	wait $bgpid
	result $? "$1" "$2" "$bg"
}

# heard DESCRIPTION PATTERN, in the output of the last reaped command
heard()
{
	grep -q -- "$2" "$bg"
	result $? 0 "$1" "$bg"
}

# silent DESCRIPTION PATTERN, no line with it in that output
silent()
{
	! grep -- "$2" "$bg" >"$log"
	result $? 0 "$1" "$log"
}

member()
{
	$peer ip maddr show dev vb | grep -q " $1\$"
}

# joined GROUP waits for a receiver in the peer to join it
joined()
{
	until_ok member "$1"
}

# listener GROUP... keeps a member of each group in the peer
listener()
{
	for group; do
		$peer ./mreceive -q -I vb -g "$group" >/dev/null 2>&1 &
		pids="$pids $!"
		joined "$group"
	done

	# the reports the peer sends on its own when it joins must not count
	sleep 1
}

in_own_netns()
{
	[ "$(readlink /proc/$1/ns/net)" != "$(readlink /proc/$$/ns/net)" ]
}

# Both ends have a link-local address that is ready for use
linklocal()
{
	ip -6 addr show dev va scope link -tentative | grep -q inet6 &&
		$peer ip -6 addr show dev vb scope link -tentative | grep -q inet6
}

no_dad="echo 0 >/proc/sys/net/ipv6/conf/default/accept_dad"

unshare -n sleep infinity &
pids=$!
peer="nsenter -t $! -n"
until_ok in_own_netns $! || skip_all "cannot create the peer namespace"

# The link-local addresses are tentative for a second or two with DAD
sh -c "$no_dad" 2>/dev/null
$peer sh -c "$no_dad" 2>/dev/null

ip link set lo up
ip link add va type veth peer name vb || skip_all "cannot create a veth pair"
ip link set vb netns $! || skip_all "cannot move an interface to the peer namespace"
$peer ip link set lo up
ip link set va up
$peer ip link set vb up
ip addr add 10.0.0.1/24 dev va
$peer ip addr add 10.0.0.2/24 dev vb
ip -6 addr add 2001:db8::1/64 dev va nodad
$peer ip -6 addr add 2001:db8::2/64 dev vb nodad

until_ok linklocal
