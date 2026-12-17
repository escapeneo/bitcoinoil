#!/usr/bin/env bash
# BTCO post-quantum (P2MR) regtest walkthrough. All three stages in ~130 blocks, under a minute.
# Usage (from the repository root, after building): contrib/pq-testing/pq-regtest-walkthrough.sh  (or SRC=/path/to/src)
# Stages: PQHeight=110 (P2MR on, MWEB paused), Phase A=115 (new outputs must be P2MR), EC-off=120 (ECDSA/Schnorr spends invalid).
set -euo pipefail
SRC=${SRC:-./src}
D=$(mktemp -d); : > "$D/empty.conf"
ARGS=(-regtest -datadir="$D" -conf="$D/empty.conf" -rpcport=28590 -port=28591 -listen=0 -fallbackfee=0.0002
      -pqheight=110 -pqphaseadelay=5 -pqecoffdelay=10)
cli() { "$SRC/bitcoinoil-cli" -regtest -datadir="$D" -conf="$D/empty.conf" -rpcport=28590 "$@"; }
w()   { cli -rpcwallet=t "$@"; }
step() { echo; echo "== $* (height $(cli getblockcount))"; }

"$SRC/bitcoinoild" "${ARGS[@]}" -daemon
trap 'cli stop >/dev/null 2>&1 || true' EXIT
for _ in $(seq 30); do cli getblockcount >/dev/null 2>&1 && break; sleep 1; done
w createwallet t >/dev/null 2>&1 || cli createwallet t >/dev/null

OLD=$(w getnewaddress "" bech32)
w generatetoaddress 109 "$OLD" >/dev/null
step "Before PQHeight: legacy send works"
w sendtoaddress "$OLD" 1 >/dev/null && echo "ok: legacy send"

w generatetoaddress 1 "$OLD" >/dev/null   # height 110 = PQHeight
step "PQHeight: P2MR active"
PQ=$(w getnewaddress "" p2mr); echo "P2MR address: $PQ"
w sendtoaddress "$PQ" 10 >/dev/null && echo "ok: funded P2MR"
w generatetoaddress 1 "$OLD" >/dev/null
w getaddressinfo "$PQ" | grep -m1 '"iswitness"' || true
echo "createauxblock to P2MR:"; cli createauxblock "$PQ" | head -c 200; echo

w generatetoaddress 3 "$OLD" >/dev/null   # -> 114
step "Phase A starts at 115: coinbase and new outputs must be P2MR"
w generatetoaddress 1 "$OLD" >/dev/null 2>&1 && echo "UNEXPECTED: legacy coinbase accepted" || echo "ok: legacy coinbase refused"
w generatetoaddress 1 "$PQ" >/dev/null && echo "ok: P2MR coinbase"
w sendtoaddress "$OLD" 1 >/dev/null 2>&1 && echo "UNEXPECTED: send to legacy accepted" || echo "ok: send to legacy refused"
PQ2=$(w getnewaddress "" p2mr)
w sendtoaddress "$PQ2" 5 >/dev/null && echo "ok: P2MR->P2MR send (legacy inputs still spendable)"

w generatetoaddress 4 "$PQ" >/dev/null   # -> 120
step "EC-off at 120: only P2MR spends valid"
w generatetoaddress 1 "$PQ" >/dev/null
TX=$(w sendtoaddress "$PQ2" 1)
HEX=$(w gettransaction "$TX" | grep -o '"hex": "[^"]*"' | cut -d'"' -f4)
echo "P2MR spend: $TX $(cli decoderawtransaction "$HEX" | grep -m1 '"vsize"')"
w generatetoaddress 1 "$PQ" >/dev/null
echo "Legacy coins are now frozen: they are no longer part of the balance; getbalances lists them as$(w getbalances | grep -m1 '"frozen"' | tr -d ',')"

step "Reorg across the EC-off boundary"
H=$(cli getblockhash 119); cli invalidateblock "$H"; echo "rolled back to $(cli getblockcount)"
cli reconsiderblock "$H"; echo "restored to $(cli getblockcount)"
echo; echo "Done. datadir: $D"
