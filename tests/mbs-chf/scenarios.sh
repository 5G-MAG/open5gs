#!/bin/bash
# The scenarios of tests/mbs-chf/run.sh, in a private network namespace (see there).
# usage: scenarios.sh <tests/mbs-chf> <build dir> [scenario ...]
here=$1
build=$2
shift 2
scenarios=("$@")
[ ${#scenarios[@]} -eq 0 ] && scenarios=(normal denied not-applicable no-chf-terminate no-chf-continue abort reauth local local6 release-error chf-off shutdown upf-refuses chf-late)

work=$(mktemp -d)
trap 'for p in $(cat "$work"/*.pid 2>/dev/null); do kill "$p" 2>/dev/null; done; sleep 1; cp -r "$work"/logs "${KEEP_LOGS:-/dev/null}" 2>/dev/null; rm -rf "$work"' EXIT
mkdir -p "$work/logs"

NRF=127.0.0.10; SMF=127.0.0.4; UPF=127.0.0.7; CHF=127.0.0.20; CHFPORT=7790; CHFURI=http://$CHF:$CHFPORT

cat > "$work/nrf.yaml" <<EOF
logger:
  level: info
  file:
    path: $work/logs/nrf.log
global:
nrf:
  sbi:
    server:
      - address: $NRF
        port: 7777
EOF

cat > "$work/upf.yaml" <<EOF
logger:
  level: ${UPF_LOG_LEVEL:-info}
  file:
    path: $work/logs/upf.log
global:
upf:
  pfcp:
    server:
      - address: $UPF
  gtpu:
    server:
      - address: 127.0.0.31
  session:
    - subnet: 10.46.0.0/16
      gateway: 10.46.0.1
      dev: ogstunt
  mbs:
    udptunnel:
      address: 127.0.0.31
      port: 0
EOF

smf_config() {   # scenario name, selection, failure handling
    cat <<EOF
logger:
  level: debug
  file:
    path: $work/logs/smf-$1.log
global:
smf:
  sbi:
    server:
      - address: $SMF
        port: 7777
    client:
      nrf:
        - uri: http://$NRF:7777
  pfcp:
    server:
      - address: $SMF
    client:
      upf:
        - address: $UPF
  gtpc:
    server:
      - address: $SMF
  gtpu:
    server:
      - address: $SMF
  session:
    - subnet: 10.45.0.0/16
      gateway: 10.45.0.1
  dns:
    - 8.8.8.8
  mtu: 1400
  info:
    - s_nssai:
        - sst: 1
          sd: 1
          dnn:
            - internet
      tai:
        - plmn_id:
            mcc: 001
            mnc: 01
          tac: 1
  mbsServiceArea:
    taiList:
      - plmn_id:
          mcc: 001
          mnc: 01
        tac: 1
  mbsCharging:
    enabled: true
    volumeThreshold: 1000000
    period: 5
EOF
    if [ "$2" != off ]; then
        cat <<EOF
    chf:
      selection: $2
      uri: $CHFURI
      ratingGroup: 1
      failureHandling: $3
EOF
    fi
}

start() {   # name, command...
    local name=$1; shift
    "$@" > "$work/logs/$name.out" 2>&1 &
    echo $! > "$work/$name.pid"
}
stop() {
    [ -f "$work/$1.pid" ] && kill "$(cat "$work/$1.pid")" 2>/dev/null
    rm -f "$work/$1.pid"
    sleep 1
}
wait_tcp() { for i in $(seq 1 50); do (exec 3<>/dev/tcp/$1/$2) 2>/dev/null && return 0; sleep 0.2; done; return 1; }
wait_udp_log() { for i in $(seq 1 50); do grep -q "$2" "$1" 2>/dev/null && return 0; sleep 0.2; done; return 1; }

# The daemons run under names of their own (the name of a process is that of the path it is started by), so that a
# `pkill open5gs-smfd` of another run on this machine does not stop them
mkdir -p "$work/bin"
ln -s "$build/src/nrf/open5gs-nrfd" "$work/bin/mbschf-nrfd"
ln -s "$build/src/upf/open5gs-upfd" "$work/bin/mbschf-upfd"
ln -s "$build/src/smf/open5gs-smfd" "$work/bin/mbschf-smfd"

start nrf "$work/bin/mbschf-nrfd" -c "$work/nrf.yaml"
wait_tcp $NRF 7777 || { echo "NRF did not come up"; exit 2; }
start upf "$work/bin/mbschf-upfd" -c "$work/upf.yaml"
sleep 1

# what is checked after the driver, outside of it
scenario_after() {
    case $1 in
        shutdown)
            # the MB-SMF stops with a charging session open: it ends cleanly and says so
            local pid i
            pid=$(cat "$work/smf.pid")
            kill "$pid"
            for i in $(seq 1 50); do kill -0 "$pid" 2>/dev/null || break; sleep 0.2; done
            if kill -0 "$pid" 2>/dev/null; then echo "  FAIL the MB-SMF did not stop"; return 1; fi
            if grep -q "is not terminated" "$work/logs/smf-$1.log"; then
                echo "  ok   the MB-SMF stopped and logged the charging session that was not terminated"
            else
                echo "  FAIL no log of the open charging session"; return 1
            fi
            if grep -qiE "assertion|SIGSEGV|FATAL" "$work/logs/smf-$1.log"; then echo "  FAIL a fatal message at the stop"; return 1; fi
            echo "  ok   no fatal message at the stop"
            ;;
    esac
    return 0
}

fail=0
for sc in "${scenarios[@]}"; do
    fh=TERMINATE; sel=nrf; mock_opts=(); chf_up=1; late=0; chf_host=$CHF; CHFURI=http://$CHF:$CHFPORT; chf_addr=$CHF:$CHFPORT
    service_id=$(printf '%06x' $((RANDOM % 4000 + 1)))
    case $sc in
        normal) ;;
        denied) mock_opts=(--create-status 403 --create-cause END_USER_REQUEST_DENIED) ;;
        not-applicable) mock_opts=(--create-status 403 --create-cause CHARGING_NOT_APPLICABLE) ;;
        no-chf-terminate) chf_up=0 ;;
        no-chf-continue) chf_up=0; fh=CONTINUE ;;
        abort|reauth) ;;
        local) sel=local ;;
        local6) sel=local; chf_host=::1; CHFURI="http://[::1]:$CHFPORT"; chf_addr="[::1]:$CHFPORT" ;;
        release-error) mock_opts=(--release-status 500) ;;
        chf-off) sel=off ;;
        shutdown) ;;
        upf-refuses) ;;
        chf-late) late=1 ;;   # the CHF registers at the NRF after the MB-SMF is up
        *) echo "unknown scenario $sc"; exit 2 ;;
    esac
    if [ $chf_up = 1 ] && [ $late = 0 ]; then
        start chf node "$here/mock-chf.js" --host $chf_host --port $CHFPORT --strict --log "$work/logs/chf-$sc.jsonl" \
            $([ $sel = nrf ] && echo --nrf http://$NRF:7777) "${mock_opts[@]}"
        wait_tcp $chf_host $CHFPORT || { echo "mock CHF did not come up"; exit 2; }
        sleep 1
    fi
    # a fresh MB-UPF for each scenario: a restarted MB-SMF reuses the PFCP transaction numbers of the one before it, and an
    # MB-UPF that still holds those answers replays them ("Request Duplicated. Retransmit!")
    stop upf
    if [ "$sc" = upf-refuses ]; then
        # an MB-UPF that takes one MBS session only: it refuses the establishment of the second
        sed 's/^global:$/global:\n  max:\n    mbs:\n      mbs_sessions: 1/' "$work/upf.yaml" > "$work/upf-1.yaml"
        start upf "$work/bin/mbschf-upfd" -c "$work/upf-1.yaml"
    else
        start upf "$work/bin/mbschf-upfd" -c "$work/upf.yaml"
    fi
    sleep 1
    smf_config "$sc" $sel $fh > "$work/smf-$sc.yaml"
    start smf "$work/bin/mbschf-smfd" -c "$work/smf-$sc.yaml"
    wait_tcp $SMF 7777 || { echo "SMF did not come up"; exit 2; }
    sleep 2     # the PFCP association with the UPF and the registration at the NRF
    if [ $late = 1 ]; then
        start chf node "$here/mock-chf.js" --host $chf_host --port $CHFPORT --strict --log "$work/logs/chf-$sc.jsonl" \
            --nrf http://$NRF:7777
        wait_tcp $chf_host $CHFPORT || { echo "mock CHF did not come up"; exit 2; }
        sleep 1
    fi
    if node "$here/driver.js" "$sc" "$service_id" $SMF:7777 $chf_addr && scenario_after "$sc"; then
        echo "PASS $sc"
    else
        echo "FAIL $sc"; fail=$((fail + 1))
        grep -i "chf\|charging" "$work/logs/smf-$sc.log" | tail -20
    fi
    stop smf
    [ $chf_up = 1 ] && stop chf
done
echo "mbs-chf: ${#scenarios[@]} scenarios, $fail failed"
[ $fail -eq 0 ]
