#!/bin/bash
# Runs the MB-SMF against a mock CHF (tests/mbs-chf/mock-chf.js) in a private user and network namespace: a real NRF, a real
# MB-SMF and a real MB-UPF of the build, the mock CHF registered at the NRF as a CHF, and a driver that does what an MBS
# Session consumer (the MBSF) does. No sudo, no host interface is touched.
# Usage: tests/mbs-chf/run.sh <build dir> [scenario ...]
set -e
here=$(cd "$(dirname "$0")" && pwd)
build=$(cd "${1:?build dir}" && pwd)
shift || true
exec unshare -Urn bash -c 'ip link set lo up && exec bash "$0" "$@"' "$here/scenarios.sh" "$here" "$build" "$@"
