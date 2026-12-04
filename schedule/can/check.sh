#!/bin/sh
set -eu
cd "$(dirname "$0")"
out=$(mktemp -d)
trap 'rm -f "$out/receiver.so"; rmdir "$out"' EXIT
cc -std=c23 -D_GNU_SOURCE -DSCHEDULE_CAN_TEST -ffp-contract=off -Wall -Wextra -Werror -shared -fPIC capture.c frame.c -lpthread -lsqlite3 -o "$out/receiver.so"
if unshare -Urn true 2>/dev/null; then
    SCHEDULE_TEST_PARENT_NET=$(stat -Lc %i /proc/self/ns/net)
    export SCHEDULE_TEST_PARENT_NET
    unshare -Urn python3 check.py "$out/receiver.so" --vcan "$@"
else
    python3 check.py "$out/receiver.so" "$@"
    echo 'SKIP the virtual CAN part: this computer gives no user network namespace' >&2
    exit 77
fi
