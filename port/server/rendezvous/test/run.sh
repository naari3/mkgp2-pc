#!/bin/sh
# Two copies of the no-graphics build, each behind its own NAT router
# (net.sh, run it first, as root), meet through a room.
#   ISO=/path/to/disc.iso port/server/rendezvous/test/run.sh SECONDS
# Logs: $OUT/h1.log, h2.log (default /tmp/mkgp2pc-room). Look for
# "room: cabinet N is at", "connect N: connected" and the traffic lines.
# EXTRA="NAME=VALUE" adds to both copies' environment; EXE= another build.
# The link is on from the start (MKGP2PC_LINK_MODE=arcade), as on a cabinet.
# TURN=1 also runs a TURN relay (coturn's turnserver, apt install coturn) at
# 203.0.113.1:3479; the rendezvous server hands it out with its credentials
# (as the Worker does with Cloudflare's), so cabinets behind NAT=random
# routers connect through it. Its log: $OUT/turn.log.
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../../../.." && pwd)
OUT=${OUT:-/tmp/mkgp2pc-room}
mkdir -p "$OUT/h1" "$OUT/h2"
pkill -f fakestun.py; pkill -f rendezvous/src/local.js; pkill -f "turnserver -n"; sleep 0.3
ip netns exec inet python3 "$HERE/fakestun.py" 203.0.113.1 3478 53 > "$OUT/stun.log" 2>&1 &
if [ "${TURN:-0}" = 1 ]; then
  ip netns exec inet turnserver -n --log-file=stdout --listening-ip=203.0.113.1 --listening-port=3479 \
    --relay-ip=203.0.113.1 --min-port=49152 --max-port=49200 --lt-cred-mech --user=mkgp2:relaytest --realm=mkgp2pc \
    --fingerprint --no-tls --no-dtls --no-tcp-relay --no-cli --allowed-peer-ip=203.0.113.0-203.0.113.255 \
    > "$OUT/turn.log" 2>&1 &
  RELAY="203.0.113.1 3479 mkgp2 relaytest"
fi
ip netns exec inet env MKGP2PC_TEST_TURN="$RELAY" node "$HERE/../src/local.js" 8787 203.0.113.1 > "$OUT/server.log" 2>&1 &
sleep 0.5
for i in 1 2; do
  ( cd "$OUT/h$i" && ip netns exec h$i env MKGP2_ISO="$ISO" MKGP2PC_HZ=60 MKGP2PC_TRACE_LINK=1 \
    MKGP2PC_LINK_ROOM="てすと room" MKGP2PC_LINK_SERVER=http://203.0.113.1:8787 \
    MKGP2PC_LINK_STUN=203.0.113.1:3478,203.0.113.1:53 MKGP2PC_LINK_MODE=arcade $EXTRA \
    timeout "$1" "${EXE:-$ROOT/build/pc-census/mkgp2-nogfx}" 2>&1 | head -c 300000 > "$OUT/h$i.log" ) &
  copies="$copies $!"
  sleep 1
done
wait $copies 2>/dev/null
pkill -f fakestun.py; pkill -f rendezvous/src/local.js; pkill -f "turnserver -n"
grep -h "room:\|relay:\|connected\|accept on" "$OUT/h1.log" "$OUT/h2.log"
