#!/bin/bash
# Runs the tests of the HTTP/2 server of the SBI library, in a private user and network namespace (no sudo, no host interface is touched).
# Usage: tests/sbih2/run.sh <build dir>
set -e
here=$(cd "$(dirname "$0")" && pwd)
build=$(cd "${1:?build dir}" && pwd)
status=0
for t in content_length_test.py; do
    unshare -Urn bash -c 'ip link set lo up && exec python3 -I "$0" "$@"' "$here/$t" "$build/src/nrf/open5gs-nrfd" || status=1
done
exit $status
