# BTCO post-quantum upgrade: pool test guide

This guide tests the post-quantum (PQ) upgrade against your pool setup. Everything runs on **regtest**, a private test chain on your own machine. It does not touch mainnet, your production node or your wallet. Allow about 1 hour.

Testnet rehearsal of the whole schedule with real merge-mined blocks: see [TESTNET-REHEARSAL.md](TESTNET-REHEARSAL.md).

## What changes for a pool (summary)

The upgrade activates in three stages, counted from an activation height that has not been set yet:

| Stage | When | What changes for you |
|---|---|---|
| 0. Guard window | the 720 blocks before PQHeight (~3 days) | No block may create a `btco1z…` output yet (`pq-output-premature`). **Upgrade the pool node before this window:** the old release (v25.3.3) relays and mines payments to `btco1z…` outputs, so inside the window anyone can make a pool that has not upgraded mine blocks that the upgraded network rejects. A node upgraded inside it checks the window's blocks at start-up and continues; a node upgraded at or after PQHeight refuses to start until it is restarted with `-reindex`. |
| 1. PQHeight | activation block | New address type `btco1z…` (P2MR) becomes available. MWEB is paused. |
| 2. Phase A | PQHeight + 2,016 blocks (~8 days) | **The coinbase payout address must be `btco1z…`.** All new outputs must be `btco1z…` too, so miner payouts go only to `btco1z…` addresses. |
| 3. EC-off | PQHeight + 13,440 blocks (~8 weeks) | Old signatures stop working. Coins left on old addresses are frozen. |

Your pool runs YIIMP and mines BTCO as a merged (AuxPoW) coin, so the main points are:
- **The coin's master wallet address in YIIMP** (where merged-mined BTCO block rewards go) must be a `btco1z…` address before Phase A. Otherwise the node rejects the aux block.
- **Miner addresses:** miners will register `btco1z…` addresses, which are 64 characters long. YIIMP checks them with `validateaddress` on the node, which reports them as valid. Please check that the database columns and the stratum username length accept 64 characters.
- **Payouts:** YIIMP payouts (every 2 hours, `sendmany`) will cost more and take longer to sign once the wallet holds only `btco1z…` coins. See below.

Other things to check:
- The pool software accepts a `btco1z…` address. It is 64 characters long, longer than old addresses.
- Payouts from `btco1z…` coins are bigger: each input is about **2,023 vB** (about 20× an old input) and takes 0.2–0.5 s to sign. Fees and payout batching will change.
- The dust limit for a `btco1z…` output is **6,198 sat** (0.00006198 BTCO). Set the minimum payout above it.
- Miners need new `btco1z…` payout addresses before Phase A. From Phase A a `sendmany` with one old-type address in it fails as a whole (`payments can only be sent to post-quantum (P2MR) addresses`), while `validateaddress` still calls old addresses valid: keep balances owed to old addresses out of the payout batch until the miner has registered a `btco1z…` address.
- **Backups:** post-quantum keys come from a new random secret that old wallet backups do not contain. Back up the pool wallet again after its first `btco1z…` address (`backupwallet`), and keep `exportpqsecret` output as a second copy. See step 4b.
- **Encrypted (locked) pool wallets keep working, for a limited number of addresses:** `getauxblock` and `getnewaddress` hand out `btco1z…` addresses while the wallet is locked, as long as the wallet was unlocked once after its post-quantum keys were created. If it was not, `getauxblock` pays a classical address until Phase A and fails from Phase A. Wallets from rc2 test builds are accepted too. A locked wallet can only hand out the addresses derived ahead at its last unlock: `-pqkeypool` of them, **100 by default**, one per block found with `getauxblock` (an old-type wallet has no such limit). Below 10 left, `getauxblock` returns a `warning`; at 0 it fails with -12 and the pool finds no BTCO block until you run `walletpassphrase` again. Set `-pqkeypool` to more than the blocks you find between two unlocks (each key takes about 56 ms to derive), or use `createauxblock` with a fixed `btco1z…` address, which needs no wallet.
- **Multisig and time locks:** after EC-off only single-key `btco1z…` coins can be spent; there is no post-quantum multisig. If pool funds sit in a multisig or time-locked wallet, move them to a single-key `btco1z…` address before EC-off.
- **Signing payouts with your own code** instead of the node wallet: see [doc/p2mr-signing.md](../../doc/p2mr-signing.md) for the exact format and test vectors.
- **MWEB is paused at PQHeight.** If the pool wallet holds MWEB coins, move them out before EC-off; after PQHeight they can only go to a `btco1z…` address.

## Practical notes for pool operators

- **Set the `btco1z…` payout before Phase A.** From Phase A `createauxblock <old address>` fails with error code **-5**: `From block N every coinbase output must be post-quantum (P2MR): this payout address is not. Use a P2MR (btco1z...) payout address.` The pool then has no work for BTCO until the address is changed. Below PQHeight a `btco1z…` payout is refused, also with -5.
- **The share rate sets the pace of a test.** With merge mining, each share that meets the BTCO target gives at most one BTCO block. On a test port, use a low share difficulty: with a high one, few shares arrive and blocks come slowly, however low the BTCO difficulty is.
- **Work and timestamps.** `createauxblock` and `getauxblock` return the same work until the tip changes or the work is 20 minutes old (testnet: 2 minutes, one ASERT half-life), then new work with a current timestamp. Work handed out before can be submitted until the tip changes. Poll at least every few seconds and rebuild the parent job when the hash changes. Do not cache the work longer on the pool side: a block with an old timestamp makes the next block harder than it should be.
- **Chain IDs.** Mainnet uses chain ID 2828 (0x0B0C) and testnet 2829 (0x0B0D). They never take the same slot in a merged-mining tree, so a pool can carry both in one parent job. Regtest uses 0x0B0C, like mainnet.
- **Fees for large payouts and sweeps.** A `btco1z…` input is about 2,023 vB, and a transaction holds at most 49 of them (400,000 weight units). Nodes relay, and by default mine, from 1 sat/vB (`-minrelaytxfee` and `-blockmintxfee`, both 0.00001 BTCO/kvB): at least 2,023 sat (0.00002023 BTCO) per input, about 0.001 BTCO for a full 49-input transaction. A transaction that pays less than the `-blockmintxfee` of the pools finding the blocks stays in the mempool. If you raise `-blockmintxfee` on the pool node, your own sweeps must pay that rate too. The wallet refuses a transaction whose total fee is above `-maxtxfee` (default 0.1 BTCO): a full 49-input transaction reaches that at about 100 sat/vB, so at high fee rates send fewer inputs per transaction.
- **Signing and verifying times** (Apple M2 Ultra, one thread, node wallet): signing takes 0.2–0.5 s per input, so a 49-input transaction takes 10–25 s; set the RPC timeout of the payout script accordingly. Verifying takes about 0.4 ms per input, about 0.2 s for a block full of post-quantum inputs (about 490). Your own signer can sign the inputs in parallel, since each input is signed on its own: an independent signer using all cores measured 25–108 ms per input to sign and 0.15–0.40 ms to verify.

On regtest all three stages are shortened to a few blocks, so you can see everything in minutes.

## Step 1: build (separate folder, separate binaries)

Use a new folder. Do not build over your production node.

```bash
git clone https://github.com/escapeneo/bitcoinoil.git btco-pq-test
cd btco-pq-test
git fetch origin pull/27/head:pq-test
git checkout pq-test
./autogen.sh
./configure --disable-fuzz-binary --without-gui
make -j"$(nproc)"
```

The binaries are in `src/` (`bitcoinoild`, `bitcoinoil-cli`).

## Step 2: start a test node

These settings make the stages short: PQHeight = 110, Phase A = 115, EC-off = 120. The ports differ from mainnet, so this can run next to your production node.

```bash
mkdir -p ~/btco-pq-regtest && : > ~/btco-pq-regtest/empty.conf
alias pqd='./src/bitcoinoild -regtest -datadir=$HOME/btco-pq-regtest -conf=$HOME/btco-pq-regtest/empty.conf -rpcport=28590 -port=28591 -fallbackfee=0.0002 -pqheight=110 -pqphaseadelay=5 -pqecoffdelay=10'
alias pqcli='./src/bitcoinoil-cli -regtest -datadir=$HOME/btco-pq-regtest -conf=$HOME/btco-pq-regtest/empty.conf -rpcport=28590'
pqd -daemon
sleep 5
pqcli createwallet pool
```

## Step 3: quick check with the script (2 minutes)

The script runs all three stages on its own fresh node and prints `ok:` for each check:

```bash
contrib/pq-testing/pq-regtest-walkthrough.sh
```

Every line should start with `ok:`. Lines with `UNEXPECTED` or `error` are failures: please send them to us.

## Step 4: walk the stages by hand with your pool calls

Use the node from step 2.

**Before activation (blocks 0–109):**
```bash
OLD=$(pqcli -rpcwallet=pool getnewaddress "" bech32)
pqcli -rpcwallet=pool generatetoaddress 108 "$OLD"
pqcli -rpcwallet=pool getnewaddress "" p2mr          # MUST FAIL: the next block (109) is below PQHeight
pqcli -rpcwallet=pool generatetoaddress 1 "$OLD"     # block 109
```

**Stage 1 (block 110): create a PQ address**
```bash
pqcli -rpcwallet=pool generatetoaddress 1 "$OLD"
PQ=$(pqcli -rpcwallet=pool getnewaddress "" p2mr)
echo $PQ                       # starts with rbtco1z… on regtest (btco1z… on mainnet)
pqcli -rpcwallet=pool validateaddress "$PQ"
pqcli createauxblock "$PQ"     # the merge-mining call
pqcli getblocktemplate '{"rules":["segwit","mweb"]}' | head -40
pqcli getdeploymentinfo | grep -A4 '"pq'   # pq, pq_phase_a, pq_ec_off with their heights
```
Once the upgrade is scheduled the template carries `pq_p2mr_active` (true from block `pq_height`: P2MR spends are validated and may be in the block), `pq_coinbase_must_be_p2mr` (true from Phase A), and the three heights `pq_height`, `pq_phase_a_height`, `pq_ec_off_height`. Pool software that builds its own coinbase or filters transactions should read these instead of hard-coding heights.
👉 **Optional, on a test YIIMP instance only:** add BTCO as a coin pointing at this node (RPC port 28590, `-rpcallowip` as needed), set its master wallet to `$PQ`, and check that it starts, accepts the address and builds aux work. Log in a test miner with a `btco1z…` address too.

Both merge-mining calls are covered:
- `createauxblock <address>`: you choose the payout address, so from Phase A it must be a `btco1z…` address.
- `getauxblock` (wallet): the node picks the payout address by itself and switches to a `btco1z…` address automatically from PQHeight. The wallet must be loaded. If a locked wallet has no usable post-quantum keys (it was never unlocked after they were created), `getauxblock` pays a classical address of the same wallet from PQHeight until Phase A and warns about it; from Phase A it fails with instructions. Unlock the wallet once and run `keypoolrefill` before PQHeight to avoid this.

```bash
pqcli -rpcwallet=pool getauxblock     # wallet version, if your pool uses it
```

**Stage 2 (block 115): Phase A, coinbase must be P2MR**
```bash
pqcli -rpcwallet=pool generatetoaddress 4 "$OLD"      # up to block 114
pqcli -rpcwallet=pool generatetoaddress 1 "$OLD"      # MUST FAIL: old coinbase address
pqcli -rpcwallet=pool generatetoaddress 1 "$PQ"       # must work
```
👉 Let your pool find a block here (or submit one), and check that the reward lands on the `btco1z…` address.

**Payout test (works from stage 1 on):**
```bash
A=$(pqcli -rpcwallet=pool getnewaddress "" p2mr)
B=$(pqcli -rpcwallet=pool getnewaddress "" p2mr)
pqcli -rpcwallet=pool generatetoaddress 101 "$PQ"     # mature the rewards
pqcli -rpcwallet=pool sendmany "" "{\"$A\":1,\"$B\":2}"
pqcli -rpcwallet=pool sendtoaddress "$OLD" 1          # MUST FAIL after Phase A:
# "Since the post-quantum upgrade, payments can only be sent to post-quantum (P2MR) addresses"
```
👉 Run your real payout script against this node. Note the time it takes and the fee per payout.

**Stage 3 (block 120 and later): only PQ spends work**

The `generatetoaddress 101` above already took the chain past block 120.
```bash
pqcli getblockcount
pqcli -rpcwallet=pool sendtoaddress "$A" 0.5          # PQ coins still spend fine
pqcli -rpcwallet=pool getbalances                     # classical coins are listed as frozen
```

**Step 4b: backup and locked wallet**
```bash
pqcli -rpcwallet=pool getwalletinfo | grep pq_        # pq_keys true, pq_backup_warning shown
pqcli -rpcwallet=pool backupwallet "$HOME/btco-pq-regtest/pool-backup.dat"
pqcli -rpcwallet=pool exportpqsecret                  # secret, counters and fingerprint: store offline
pqcli -rpcwallet=pool encryptwallet test-passphrase
pqcli -rpcwallet=pool walletpassphrase test-passphrase 10
pqcli -rpcwallet=pool getnewaddress "" p2mr           # unlocked once after encryption
sleep 11                                              # the wallet locks again
pqcli -rpcwallet=pool getauxblock                     # must still work while locked
pqcli -rpcwallet=pool getnewaddress "" p2mr           # must still work while locked
```
👉 If your production pool wallet is encrypted, this is the case to check with your setup.

**Reorg test:**
```bash
H=$(pqcli getblockhash 119)
pqcli invalidateblock "$H"; pqcli getblockcount
pqcli reconsiderblock "$H"; pqcli getblockcount
```
👉 Check that your pool follows the reorg without getting stuck.

## Step 5: clean up

```bash
pqcli stop
sleep 5
rm -rf ~/btco-pq-regtest
```

## What to send us

1. Did both `getauxblock` and `createauxblock` work in every stage, also with the wallet locked?
2. Did YIIMP accept a `btco1z…` master wallet and miner address (64 characters), and did a block reward land there?
3. Did your payout script work from `btco1z…` coins? How long did it take, and what was the fee?
4. Did the pool follow the reorg?
5. Is your minimum payout above the 6,198 sat dust limit, and does YIIMP store 64-character addresses?
6. Any error message: copy and paste it, or comment on the PR: https://github.com/escapeneo/bitcoinoil/pull/27

Thank you! No mainnet date is set yet. We will agree on the activation height with you before anything goes live.
