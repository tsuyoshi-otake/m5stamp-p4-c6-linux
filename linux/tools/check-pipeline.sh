#!/bin/sh
# Run on the board with sh /tmp/check-pipeline.sh [rounds].
set -e
set -o pipefail
rounds=${1:-3}
case "$rounds" in *[!0-9]*|'') exit 2 ;; esac
[ "$rounds" -gt 0 ] || exit 2
dir=$(mktemp -d /tmp/check-pipeline.XXXXXX) || exit 1
case "$dir" in
	/tmp/check-pipeline.??????) [ -d "$dir" ] || exit 1 ;;
	*) echo 'Cannot create pipeline work directory' >&2; exit 1 ;;
esac
trap 'rm -rf "$dir"' EXIT
trap 'exit 1' HUP INT TERM

# Stage a valid fixture without relying on the pipeline under test.
gzip -c "$0" > "$dir/fixture.gz"
xxd -p "$dir/fixture.gz" > "$dir/in"
md5sum < "$0" > "$dir/expected"
i=0
while [ "$i" -lt "$rounds" ]; do
	xxd -r -p "$dir/in" | gunzip > "$dir/out"
	cmp "$0" "$dir/out"
	cat "$dir/in" | xxd -r -p | gunzip | md5sum > "$dir/digest"
	cmp "$dir/expected" "$dir/digest"
	i=$((i + 1))
	echo "PASS $i/$rounds"
done
