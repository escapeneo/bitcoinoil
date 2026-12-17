# BTCO post-quantum upgrade: node, explorer and ElectrumX test guide

This guide is for people who run BTCO infrastructure: a full node, a block explorer or an ElectrumX server. Everything runs on **regtest**, a private test chain on your own machine. Nothing touches mainnet, your production node or your wallet. Allow 1–2 hours.

Pool operators: see [POOL-TEST-GUIDE.md](POOL-TEST-GUIDE.md).

Testnet rehearsal of the whole schedule with real blocks: see [TESTNET-REHEARSAL.md](TESTNET-REHEARSAL.md).

## What changes (summary)

New output type **P2MR** (BIP 360, witness version 2). Spends are signed with SLH-DSA-SHA2-128s (NIST FIPS 205), a hash-based signature that relies only on SHA-256.

| Stage | When (mainnet) | What changes |
|---|---|---|
| 0. Guard window | the 720 blocks before PQHeight (~3 days) | No block may create a P2MR output (`pq-output-premature`). Upgrade before this window if you can. A node that first starts this release with its tip inside the window checks the blocks of the window at start-up (a few seconds) and continues; if one of them breaks the rule it refuses to start until restarted with `-reindex`. A node first started at or after PQHeight refuses to start until restarted with `-reindex` (regtest only logs a warning). |
| 1. PQHeight | activation block, not set yet | `btco1z…` addresses (P2MR) become usable. MWEB is paused: no peg-ins or new MWEB outputs; MWEB coins may only leave MWEB, to a `btco1z…` address, until EC-off. |
| 2. Phase A | PQHeight + 2,016 blocks (~8 days) | Every new output, the coinbase included, must be P2MR. |
| 3. EC-off | PQHeight + 13,440 blocks (~8 weeks) | ECDSA/Schnorr spends become invalid. Coins not migrated, and MWEB coins not moved out, are frozen. |

What infrastructure will see:
- Addresses `btco1z…` (`rbtco1z…` on regtest), **64 characters** long.
- The output script is `OP_2 <32 bytes>`. RPC reports its type as **`witness_v2_p2mr`**.
- Inputs are large: each one has a **7,856-byte signature, about 2,023 vB**. A full block holds about 490 PQ inputs.
- Signing takes 0.2–0.5 s per input. Verifying is fast: about 0.4 ms per input, about 0.2 s for a full block on one core.
- The dust limit for a P2MR output is 6,198 sat.
- Once a height is set, the node reports the stages in `getdeploymentinfo` (`pq`, `pq_phase_a`, `pq_ec_off`, as buried deployments) and in `getblocktemplate`. Full details: [doc/post-quantum.md](../../doc/post-quantum.md) and [doc/release-notes-pq.md](../../doc/release-notes-pq.md).

On regtest the three stages are shortened to a few blocks: PQHeight = 110, Phase A = 115, EC-off = 120.

## Step 1: build (separate folder)

```bash
git clone https://github.com/escapeneo/bitcoinoil.git btco-pq-test
cd btco-pq-test
git fetch origin pull/27/head:pq-test
git checkout pq-test
./autogen.sh
./configure --disable-fuzz-binary --without-gui
make -j"$(nproc)"
```

## Step 2: quick check (2 minutes)

```bash
contrib/pq-testing/pq-regtest-walkthrough.sh
```
Every line should start with `ok:`. Lines with `UNEXPECTED` or `error` are failures: please send them to us.

## Step 3: start a test node with txindex

Explorers and ElectrumX need `-txindex`. The ports differ from mainnet, so this node can run next to your production node.

```bash
mkdir -p ~/btco-pq-regtest && : > ~/btco-pq-regtest/empty.conf
alias pqd='./src/bitcoinoild -regtest -datadir=$HOME/btco-pq-regtest -conf=$HOME/btco-pq-regtest/empty.conf -rpcport=28590 -port=28591 -txindex -fallbackfee=0.0002 -rpcuser=test -rpcpassword=test -pqheight=110 -pqphaseadelay=5 -pqecoffdelay=10'
alias pqcli='./src/bitcoinoil-cli -regtest -datadir=$HOME/btco-pq-regtest -conf=$HOME/btco-pq-regtest/empty.conf -rpcport=28590 -rpcuser=test -rpcpassword=test'
pqd -daemon; sleep 5
pqcli createwallet t
OLD=$(pqcli -rpcwallet=t getnewaddress "" bech32)
pqcli -rpcwallet=t generatetoaddress 110 "$OLD"           # reach PQHeight
PQ=$(pqcli -rpcwallet=t getnewaddress "" p2mr)
pqcli -rpcwallet=t generatetoaddress 5 "$PQ"              # Phase A: coinbase must be P2MR
pqcli -rpcwallet=t generatetoaddress 101 "$PQ"            # mature rewards; chain is now past EC-off
```
Use `test`/`test` only on this throwaway regtest node.

## Step 4: make some PQ transactions to look at

```bash
A=$(pqcli -rpcwallet=t getnewaddress "" p2mr)
B=$(pqcli -rpcwallet=t getnewaddress "" p2mr)
TX1=$(pqcli -rpcwallet=t sendtoaddress "$A" 3)
TX2=$(pqcli -rpcwallet=t sendmany "" "{\"$A\":1,\"$B\":2}")
pqcli -rpcwallet=t generatetoaddress 1 "$PQ"
pqcli getrawtransaction "$TX1" true | head -60          # look for "type": "witness_v2_p2mr"
pqcli getblock "$(pqcli getbestblockhash)" 2 | head -40
```

## Step 5: explorer

The BTCO explorer already has P2MR support on the branch `pq-p2mr` of https://github.com/Pan0ramix/btco-explorer (P2MR type label and addresses, large witnesses shown collapsed with their size, and a stage indicator on the home and status pages, hidden while no height is set). Its bundled ElectrumX patch needed no change. We tested it on regtest with Docker, including a reorg across all stages; please test it on your setup.

Point a **test copy** of your explorer (branch `pq-p2mr`) at this node (RPC 127.0.0.1:28590, user/password `test`). Check:
1. P2MR outputs show the address (`rbtco1z…`, 64 characters) and are not shown as "unknown" or "nonstandard".
2. The address page for `$A` shows its balance and history.
3. Transaction pages show the large witness (about 7.9 KB per input) without breaking the layout, and sizes and fees are right.
4. Blocks after block 115 show the coinbase paying a P2MR address.
5. The explorer survives the reorg in step 8.
6. The stage indicator shows the right stage and the blocks left (compare with `pqcli getdeploymentinfo`).
7. The MWEB page notes the pause after block 110.

## Step 6: ElectrumX

Point a **test ElectrumX** at this node (`DAEMON_URL=http://test:test@127.0.0.1:28590/`, BTCO regtest coin settings). Check:
1. It indexes the chain through all three stages without errors.
2. `blockchain.scripthash.get_balance` and `get_history` work for a P2MR output. The scripthash is the SHA-256 of the output script, byte-reversed, as usual:
   ```bash
   SPK=$(pqcli -rpcwallet=t getaddressinfo "$A" | grep -o '"scriptPubKey": "[^"]*"' | cut -d'"' -f4)
   echo -n "$SPK" | xxd -r -p | sha256sum | cut -d' ' -f1 | fold -w2 | tac | tr -d '\n'; echo
   ```
3. `blockchain.transaction.get` returns the big PQ transactions.

Note: Electrum wallets cannot hold P2MR coins or sign PQ spends. The BTCO Electrum branch `btco-pq` (https://github.com/Pan0ramix/electrum-btco) can send to `btco1z…` addresses and has a "move all coins to a post-quantum address" tool; holding PQ coins needs BitcoinOil Core. Only the server side is tested here.

## Step 7: full blocks of PQ spends (validation and propagation)

Start a second node and connect it, so that you can measure propagation:

```bash
mkdir -p ~/btco-pq-regtest2 && : > ~/btco-pq-regtest2/empty.conf
./src/bitcoinoild -regtest -datadir=$HOME/btco-pq-regtest2 -conf=$HOME/btco-pq-regtest2/empty.conf -rpcport=28592 -port=28593 -txindex -rpcuser=test -rpcpassword=test -pqheight=110 -pqphaseadelay=5 -pqecoffdelay=10 -daemon
sleep 5; pqcli addnode 127.0.0.1:28593 onetry
```

Fill the mempool with many single-input PQ spends (one input each, about 2 KB per transaction; this takes a few minutes because of signing):

```bash
for i in $(seq 200); do pqcli -rpcwallet=t generatetoaddress 1 "$PQ" >/dev/null; done   # 200 extra P2MR coins
pqcli -rpcwallet=t generatetoaddress 101 "$PQ" >/dev/null                              # mature them
time (for i in $(seq 500); do pqcli -rpcwallet=t sendtoaddress "$A" 0.01 >/dev/null || break; done)
pqcli getmempoolinfo
pqcli -rpcwallet=t generatetoaddress 1 "$PQ"
pqcli getblock "$(pqcli getbestblockhash)" 1 | grep -E '"(size|weight|nTx)"'
```
Check `debug.log` on the second node for the time the block took to connect (`UpdateTip` / `ConnectBlock` lines) and compare it with a normal block.

## Step 8: reorg across the stage boundaries

```bash
H=$(pqcli getblockhash 114)          # just before Phase A
pqcli invalidateblock "$H"; pqcli getblockcount
pqcli reconsiderblock "$H"; pqcli getblockcount
```
Check that the explorer and ElectrumX follow both directions.

## Step 9: wallet backup

```bash
pqcli -rpcwallet=t getwalletinfo | grep pq_keys      # true once a P2MR address exists
```
PQ keys come from a random secret, independent of the seed and the descriptors (a master public key is not secret against a quantum attacker), so `getwalletinfo` shows `pq_backup_warning` for every wallet with PQ keys: back up the wallet file again after the first `btco1z…` address, or keep `exportpqsecret`. `listdescriptors true` and a wallet file backed up before the first PQ key do not restore P2MR coins; restore them with `importpqsecret <secret> <receive_index> <change_index> true <fingerprint>` (the `fingerprint` from `exportpqsecret` makes a mistyped secret fail). `importpqsecret` into a wallet that has no PQ keys works at any time; replacing a different secret is refused once the next block is at or past PQHeight. Wallets of the 4-5 December test builds report `pq_secret_from_master: true` and `pq_secret_warning`: move their coins to a new wallet. If `getwalletinfo` shows `pq_rescan_needed: true` (a locked wallet found a used P2MR address at the end of its stored keys, also during the initial sync), unlock the wallet and run `rescanblockchain <pq_rescan_from>` (PQHeight, no stop height); the flag survives restarts until that rescan completes with the wallet unlocked. A locked wallet whose stored PQ keys or encrypted secret no longer match their recorded hash refuses to hand out a P2MR address until it is unlocked once; wallets of the rc2 and round-3 test builds are accepted and get the new hash at the next unlock.

## Clean up

```bash
pqcli stop; ./src/bitcoinoil-cli -regtest -rpcport=28592 -rpcuser=test -rpcpassword=test stop
sleep 5; rm -rf ~/btco-pq-regtest ~/btco-pq-regtest2
```

## Known limitations (also for the release notes)

- **No post-quantum multisig or scripts.** After the switch-off only single-key P2MR outputs can be spent. Multisig and other script wallets must move their coins to a single-key `btco1z…` address before the switch-off.

- **libbitcoinoilconsensus cannot check P2MR.** Its `verify_script` calls take one spent output, but a P2MR signature covers all of them (as with taproot). The library treats witness v2 as an unknown program and does not know the switch-off. Explorers and verifiers that use it must check P2MR spends with the node (`testmempoolaccept`, `getrawtransaction` of confirmed blocks) instead.
- **Classical timelocked contracts that open after the switch-off cannot be migrated.** A coin whose only spending path unlocks after `pq_ec_off_height` (CLTV/CSV contracts, HTLC refunds, pre-signed transactions with a later nLockTime, payment-channel penalty or refund paths) needs a classical signature when the timelock opens, and from the switch-off none is valid. Close such contracts, or move the coins through a cooperative path, before the switch-off. Otherwise they are frozen.

- **Relay policy differs from v25.3.3 while no PQHeight is set (intentional).** This release refuses to relay or accept into its mempool any transaction that pays to a witness v2 32-byte program (P2MR) before PQHeight, also when no PQHeight is scheduled (mainnet today): `p2mr-not-active`. v25.3.3 relays them as an unknown witness version. Such an output is spendable by anyone until PQHeight, so the refusal protects senders, and keeping these payments out of mempools is what makes the guard window effective (no miner sees them to confirm below PQHeight). It is a policy difference only: blocks with such outputs stay valid outside the guard window. Explorers and services that broadcast through an upgraded node get `p2mr-not-active`.

## What to send us

Comment on https://github.com/escapeneo/bitcoinoil/pull/27 with:
1. The output of the quick check script (step 2).
2. Explorer: did P2MR addresses, balances and big transactions display correctly?
3. ElectrumX: did indexing and the scripthash queries work?
4. Full block: size, weight and the connect time on the second node.
5. Stage indicator and MWEB page of the explorer branch `pq-p2mr`.
6. Reorgs: did everything follow?
7. Any error message, copied in full.

No mainnet height is set yet. It will be agreed with node, explorer and pool operators before anything goes live.
