# BTCO post-quantum upgrade: pool test guide

This guide tests the post-quantum (PQ) upgrade against your pool setup. Everything runs on **regtest**, a private test chain on your own machine. It does not touch mainnet, your production node or your wallet. Allow about 1 hour.

## What changes for a pool (summary)

The upgrade activates in three stages, counted from an activation height that has not been set yet:

| Stage | When | What changes for you |
|---|---|---|
| 0. Guard window | the 720 blocks before PQHeight (~3 days) | No block may create a `btco1z…` output yet (`pq-output-premature`). Upgrade before this window if you can. A node upgraded inside it checks the window's blocks at start-up and continues; a node upgraded at or after PQHeight refuses to start until it is restarted with `-reindex`. |
| 1. PQHeight | activation block | New address type `btco1z…` (P2MR) becomes available. MWEB is paused. |
| 2. Phase A | PQHeight + 2,016 blocks (~8 days) | **The coinbase payout address must be `btco1z…`.** All new outputs must be `btco1z…` too, so miner payouts go only to `btco1z…` addresses. |
| 3. EC-off | PQHeight + 6,720 blocks (~4 weeks) | Old signatures stop working. Coins left on old addresses are frozen. |

Your pool runs YIIMP and mines BTCO as a merged (AuxPoW) coin, so the main points are:
- **The coin's master wallet address in YIIMP** (where merged-mined BTCO block rewards go) must be a `btco1z…` address before Phase A. Otherwise the node rejects the aux block.
- **Miner addresses:** miners will register `btco1z…` addresses, which are 64 characters long. YIIMP checks them with `validateaddress` on the node, which reports them as valid. Please check that the database columns and the stratum username length accept 64 characters.
- **Payouts:** YIIMP payouts (every 2 hours, `sendmany`) will cost more and take longer to sign once the wallet holds only `btco1z…` coins. See below.

Other things to check:
- The pool software accepts a `btco1z…` address. It is 64 characters long, longer than old addresses.
- Payouts from `btco1z…` coins are bigger: each input is about **2,023 vB** (about 20× an old input) and takes 0.2–0.5 s to sign. Fees and payout batching will change.
- The dust limit for a `btco1z…` output is **6,198 sat** (0.00006198 BTCO). Set the minimum payout above it.
- Miners need new `btco1z…` payout addresses before Phase A.
- **Backups:** post-quantum keys come from a new random secret that old wallet backups do not contain. Back up the pool wallet again after its first `btco1z…` address (`backupwallet`), and keep `exportpqsecret` output as a second copy. See step 4b.
- **Encrypted (locked) pool wallets keep working:** `getauxblock` and `getnewaddress` hand out `btco1z…` addresses while the wallet is locked, as long as the wallet was unlocked once after its post-quantum keys were created. If it was not, `getauxblock` pays a classical address until Phase A and fails from Phase A. Wallets from rc2 test builds are accepted too.
- **Multisig and time locks:** after EC-off only single-key `btco1z…` coins can be spent; there is no post-quantum multisig. If pool funds sit in a multisig or time-locked wallet, move them to a single-key `btco1z…` address before EC-off.
- **MWEB is paused at PQHeight.** If the pool wallet holds MWEB coins, move them out before EC-off; after PQHeight they can only go to a `btco1z…` address.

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
