#!/bin/sh
# Runs the tests, all of them or the ones named, and merges their TAP
# output into one stream.  They run at the same time, each has network
# namespaces of its own:
#
#     test/check.sh [igmp mld ...]
#
# Exit status: 0 when all pass, 1 when one fails, 77 when a test was
# skipped because the network namespaces could not be set up.

dir=$(dirname "$0")
out=$(mktemp -d) || exit 1
trap 'rm -rf "$out"' EXIT

num=0
fail=0
skip=0

if [ $# -eq 0 ]; then
	for file in "$dir"/*.sh; do
		case $file in
		*/lib.sh | */check.sh) ;;
		*) set -- "$@" "$file" ;;
		esac
	done
fi

for name; do
	name=$(basename "$name" .sh)
	(
		sh "$dir/$name.sh" >"$out/$name" 2>&1
		echo $? >"$out/$name.rc"
	) &
done
wait

for name; do
	name=$(basename "$name" .sh)
	read -r rc <"$out/$name.rc"
	seen=0
	plan=

	while IFS= read -r line; do
		case $line in
		"ok "*)
			num=$((num + 1))
			seen=$((seen + 1))
			echo "ok $num - $name: ${line#ok * - }"
			;;
		"not ok "*)
			num=$((num + 1))
			seen=$((seen + 1))
			fail=$((fail + 1))
			rc=0
			echo "not ok $num - $name: ${line#not ok * - }"
			;;
		"1..0 # SKIP"*)
			num=$((num + 1))
			seen=$((seen + 1))
			skip=$((skip + 1))
			plan=1
			echo "ok $num - $name # SKIP${line#*SKIP}"
			;;
		1..*)
			plan=${line#1..}
			;;
		"#"*)
			echo "$line"
			;;
		*)
			echo "# $line"
			;;
		esac
	done <"$out/$name"

	# a failed check is counted already, a test that broke off is not
	if [ "$rc" -ne 0 ] || [ "$plan" != "$seen" ]; then
		num=$((num + 1))
		fail=$((fail + 1))
		echo "not ok $num - $name: exit status $rc, ${plan:-no} checks planned, $seen run"
	fi
done

echo "1..$num"
[ $fail -eq 0 ] || exit 1
[ $skip -eq 0 ] || exit 77
