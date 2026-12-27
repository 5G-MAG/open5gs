#!/bin/bash
# Runs the N4mb tests of the MB-UPF and the N4 tests of 5GC Individual MBS traffic delivery and the IPTV tests of the UPF, each in a private user and
# network namespace (no sudo, no host interface is touched).
# Usage: tests/mbupf/run.sh <build dir> [test name filter]
set -e
here=$(cd "$(dirname "$0")" && pwd)
build=$(cd "${1:?build dir}" && pwd)
shift || true
status=0
for t in n4mb_test.py n4_individual_test.py iptv_test.py vn_group_test.py charging_pause_test.py smf_set_test.py sset_test.py tsn_tl_test.py tsn_dataplane_test.py pim_test.py pim_session_test.py nw_tt_test.py; do
    unshare -Urn bash -c 'ip link set lo up && exec python3 -I "$0" "$@"' "$here/$t" "$build/src/upf/open5gs-upfd" "$@" || status=1
done
exit $status
