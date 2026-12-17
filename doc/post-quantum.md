# Post-quantum upgrade (BTCOIL-PQ-001)

This document is for node operators, miners, pools, exchanges and wallet
users. It describes what the post-quantum upgrade changes, when, and what each
of them has to do.

**Status: no activation height is set on mainnet.** Until one is, none of the
consensus rules described here is in force there. The only difference from
v25.3.3 is a relay policy (see "Known limitations"). Testnet, a private
rehearsal network, has a fixed short schedule: PQHeight 180, Phase A 190,
switch-off 295 (see "Testing on testnet").

## Summary

BitcoinOil's classical outputs are protected by secp256k1 signatures (ECDSA
and Schnorr), which a large enough quantum computer could forge. The upgrade
adds an output type protected by a hash-based signature and then, in announced
stages, switches the classical signatures off.

| | |
|---|---|
| Output type | Pay-to-Merkle-Root (P2MR, BIP 360), witness version 2, 32-byte program, native only |
| Address | bech32m, starts with `btco1z` (mainnet), `tbtco1z` (testnet), `rbtco1z` (regtest) |
| Signature | SLH-DSA-SHA2-128s (FIPS 205), 7,856 bytes, in the witness |
| Leaf version | `0xc2`, leaf script `0x01` followed by the 32-byte public key |
| Sighash | the BIP 341/342 tapscript sighash, `SIGHASH_DEFAULT` only |
| Wallet output | a two-leaf tree: the SLH-DSA leaf and an `OP_RETURN` padding leaf (depth 1, never anyone-can-spend) |
| Requires | segwit, BIP65 and CSV active at the activation height |

A post-quantum leaf runs no script: one signature, one verification. Tapscript
leaves (`0xc0`) inside a P2MR tree are valid until the switch-off; after it
they are frozen like every other classical signature check.

## The stages

All heights are heights of the block being checked. Each rule applies to that
block and to every block after it. On mainnet the schedule will be:

| Stage | Height | Rule |
|---|---|---|
| Guard window | PQHeight - 720 to PQHeight - 1 (about 3 days) | No output may be P2MR, coinbase and HogEx included (`pq-output-premature`) |
| Activation (`pq`) | PQHeight | P2MR is validated. MWEB is paused: no peg-ins, no new MWEB outputs; MWEB coins may only leave to P2MR |
| Phase A (`pq_phase_a`) | PQHeight + 2,016 (about 8 days) | Every new output must be P2MR (or `OP_RETURN`, the witness commitment, or the MWEB HogAddr). This includes the block reward |
| Classical switch-off (`pq_ec_off`) | PQHeight + 13,440 (about 8 weeks, 56 days of 240 blocks) | Every secp256k1 signature check fails. The MWEB block must be empty |

The mainnet heights chosen for the release that activates the upgrade:

| Stage | Mainnet height | Expected (UTC, at 6-minute blocks) |
|---|---|---|
| Guard window starts | 164,280 | about 21 December 2026 |
| Activation (PQHeight) | 165,000 | about 24 December 2026 |
| Phase A | 167,016 | about 2 January 2027 |
| Classical switch-off | 178,440 | about 18 February 2027 |

The dates are estimates from block 163,321 on 17 December 2026; only the
heights count. The build described by this document does not contain them yet
(see "Status" above): they are in force only in the release whose
`getdeploymentinfo` reports them. The guard window starts only a few days
after that release: miners, pools and exchanges must upgrade before block
164,280.

- **Before activation** a witness v2 output is spendable by anyone. Wallets
  start paying to P2MR when the next block is PQHeight. The guard window means
  a miner who wants to confirm such a payment below PQHeight and take it must
  replace more than 720 blocks.
- **From Phase A** classical coins can still be spent, but only to P2MR
  addresses.
- **From the switch-off** coins still in classical addresses (and MWEB coins
  not moved out) cannot be spent: they are **frozen**. They stay in the UTXO
  set; they are not destroyed or moved, and their keys remain in the owner's
  wallet.

The node checks the schedule at start-up (`IsPQScheduleSane`): segwit, BIP65
(`OP_CHECKLOCKTIMEVERIFY`) and CSV must be active at PQHeight (a tapscript leaf
in a P2MR tree runs under the block's script flags, and its timelocks would do
nothing otherwise; on mainnet all three are active from the genesis block), the stages must be in order, Phase A cannot be the genesis
block, and the switch-off must come at least the coinbase maturity (100) plus
1,440 blocks after Phase A. The last classical block reward is in the block
before Phase A, so every mined coin matures and can still be moved. The
default schedule leaves 11,424 blocks.

**Frozen coins: no recovery is promised.** No recovery mechanism exists, and
none is promised. If one is ever added, it will never accept a bare ECDSA or
Schnorr signature as proof of ownership (after the switch-off a quantum
attacker can produce one). It would use commit-delay-reveal, only for coins
whose public key was never exposed on chain, and it would be a hard fork. Move
your coins before the switch-off.

**Upgrade before the guard window starts.** A node that first runs this
release after the guard window started checks the blocks of the window itself
when it starts, if its tip is still below PQHeight. A node upgraded at or after
PQHeight did not check the blocks it accepted in the meantime: it refuses to
start and asks for `-reindex`.

At each stage boundary the mempool is checked against the rules of the next
block, and only the transactions that became invalid (and their descendants)
are removed.

## Wallet users

- **Move your coins to a post-quantum address of your own wallet before the
  switch-off.** In the graphical wallet the Overview page shows how much is
  still in classical addresses and how many blocks are left, with a "Migrate
  now" link that prepares the payment on the Send page. On the command line,
  `getnewaddress` returns a P2MR address from activation on, and
  `sendtoaddress` works as usual. Before the block before PQHeight the wallet
  hands out no P2MR address (`getnewaddress "" p2mr` is refused), because coins
  sent to one could be spent by anyone.
- **MWEB coins** cannot be spent normally from activation on. During the window
  up to the switch-off, `exitmweb` moves every confirmed MWEB coin of the
  wallet to one P2MR address. `getbalances` reports them as `mweb_exit`.
- **Key derivation and backups.** The post-quantum keys are derived from a
  32-byte secret that is **random** (strong randomness) and stored with the
  wallet's other private keys, encrypted when the wallet is. It is not derived
  from the seed, the master key or the descriptors: the master public key (the
  root xpub in the descriptor strings, the legacy HD seed key) is in clear in
  the wallet file and in descriptor and xpub exports, and a quantum attacker
  who has it would compute the master private key and with it any secret
  derived from it. So `listdescriptors true`, the seed, and every wallet backup
  made before the first post-quantum key do **not** contain it. From the first
  P2MR address on, back up the wallet file again (`backupwallet`; the
  graphical wallet asks once), or write down `exportpqsecret`.
  An unencrypted (or unlocked) wallet creates the secret without asking, at
  the first call from PQHeight that needs a post-quantum address
  (`getnewaddress`, a payment with change such as `sendtoaddress`,
  `getauxblock`). Operators who use only RPC: the node log says so, from then
  on `getwalletinfo` carries `pq_backup_warning`, and the `getauxblock` job of
  the call that created it has a `warning` field saying to back up. Back up
  (or run `keypoolrefill`, which creates the keys, and back up) before PQHeight.
- `getwalletinfo` reports `pq_keys`, `pq_keypoolsize`, `pq_backup_warning`
  (for every wallet with post-quantum keys; `listdescriptors` and `dumpwallet`
  carry the same warning) and `pq_secret_from_master`. The latter is true only
  for wallets of the test builds of 4-5 December 2026, which derived the
  secret from the master key: they still load and work, but `pq_secret_warning`
  and a warning at load say that the secret is exposed to a quantum attacker.
  Move the coins of such a wallet to a new wallet.
- **Restoring.** Restore the wallet file (`restorewallet`), or import the
  secret into a new wallet: `importdescriptors` for the classical keys, then
  `importpqsecret`. The wallet derives 100 keys ahead for receiving and 100 for
  change (`-pqkeypool`), and a rescan derives further as it finds used ones.
  An unlocked rescan whose blocks had addresses in use beyond the known ones
  (so it derived more keys) scans the same blocks again, until a pass finds no
  new address in use (at most 20 passes; addresses handed out meanwhile do not
  count), so addresses paid out of order are found as long as each is within
  100 of one found before it;
  coins beyond a larger gap need `keypoolrefill` with a larger number and then
  `rescanblockchain`. A wallet loaded while the node is still below PQHeight
  (initial sync) has its stored keys and derives more before its rescan when it
  is unlocked.
- **Change addresses.** From PQHeight change goes to post-quantum addresses,
  numbered by `change_index`. A post-quantum change address is used up only by
  a transaction that pays change: a transaction without change gives it back,
  and the alternative the wallet builds to compare fees (avoid-partial-spends)
  reuses the change address of the first one (if the alternative is sent and
  has no change, that address stays used up). One address can also be skipped
  when a built transaction is then refused by the post-quantum output rules.
  `fundrawtransaction`, `walletcreatefundedpsbt`, `getrawchangeaddress` and a
  payment prepared in the graphical wallet keep their change address even if
  they are never sent, as a classical wallet does: after many prepared but
  unsent payments, a restored backup may need `keypoolrefill` with a larger
  number and a rescan to see later change. MWEB change (in the exit window) is
  not post-quantum and is handled as before.
- **`pq_rescan_needed`.** `getwalletinfo` shows `pq_rescan_needed: true` (with
  `pq_rescan_from`, which is PQHeight, and `pq_rescan_noticed_at`, the block
  where the locked wallet noticed it) when P2MR coins may be missing until a
  rescan: the wallet was locked while it processed blocks past PQHeight and found
  a used address at the end of its stored keys, or could not derive the keys it
  should keep ahead. Payments in earlier blocks to keys it could not derive were
  missed too, so the rescan must start at PQHeight. The flag is stored in the
  wallet, so it survives a restart and `loadwallet` warns. Unlock the wallet and
  run `rescanblockchain <pq_rescan_from>` (or an earlier start) without a stop
  height; only such a rescan that completes with the wallet still unlocked
  clears it (a shorter rescan leaves it set, also when the need was noticed
  but not yet recorded). Each rescan first tops up the post-quantum keys.
- **`exportpqsecret` / `importpqsecret`.** `exportpqsecret` returns the
  `secret` (hex), a `fingerprint` (first 4 bytes of the hash of the key at
  index 0, hex), and the counters `receive_index` and `change_index`. Write all
  four down. `importpqsecret "secret" receive_index change_index rescan
  "fingerprint"` refuses a secret whose fingerprint differs (a typo, another
  wallet). It restores the keys into a wallet that has none, at any time. It
  replaces a different secret only while the next block is below PQHeight (and
  the node is not in initial sync), and only if that secret handed out no
  address and none of its keys was seen on chain: after activation a zero
  counter does not prove that another copy of the wallet never handed out an
  address, so the import is refused (import into a new wallet instead) unless
  the sixth argument `replace_unused` is true: use it only if no copy of the
  wallet ever handed out a post-quantum address. A used secret is never
  replaced. Counters go up to 2^30 + 100,000 (issuance limit plus the largest
  `-pqkeypool`), but one import derives at most 1,000,000 keys per account:
  the counters may be at most that much above the wallet's current ones (0 in
  a wallet without post-quantum keys). Every key is derived during the call,
  so a mistyped counter is refused at once instead of stalling the node.
  Counters from an old export are a lower bound: if more addresses were handed
  out since, give larger numbers. Anyone who learns the secret can spend the
  wallet's P2MR coins: keep it offline, like a seed. Both commands are left out
  of the Qt console history.
- **Encrypted wallets.** `encryptwallet` replaces the master key but keeps the
  post-quantum secret (now encrypted), so existing P2MR addresses stay valid.
  An unencrypted copy of the wallet (or an exported secret) can therefore still
  spend every P2MR coin the wallet receives later; `encryptwallet` and the
  graphical wallet say so. Encrypt a wallet before using it, or create it with
  a passphrase (it then gets its post-quantum keys at creation). A locked
  encrypted wallet hands out addresses only if its stored public keys and its
  encrypted secret match the commitment written the last time it was unlocked;
  otherwise it asks to be unlocked once.
- A wallet transaction that a stage makes invalid (a payment to a classical
  address unconfirmed at Phase A, a classical spend unconfirmed at the
  switch-off) is marked abandoned automatically, so its inputs are available
  again where the rules still allow it.
- `getbalances` reports under `mine`, once the upgrade is active: `classical`
  (still to move), `classical_immature` (newly mined, movable once mature),
  `frozen` (after the switch-off), `mweb_exit`, `classical_switchoff_height`
  and `classical_blocks_left`. `watchonly.frozen` exists for legacy wallets.
- Post-quantum inputs are large: about 2,023 virtual bytes each. Consolidate
  when fees are low and avoid many small outputs. A P2MR output below 6,198
  satoshis is dust at the default relay fee.
- Wallets without private keys cannot create post-quantum keys, so from
  PQHeight they hand out no new address, also not for change. A payment
  prepared in such a wallet (for example a PSBT for an offline signer) needs a
  change address from the wallet that holds the keys (`changeAddress` in
  `walletcreatefundedpsbt`).
- A blank wallet (`createwallet` with `blank=true`) that imported a secret with
  `importpqsecret` hands out post-quantum receive and change addresses once the
  upgrade is active, and `keypoolrefill` derives its keys.
- The commitment a locked wallet checks covers its stored post-quantum public
  keys and its encrypted secret, not the address counters. A file whose
  counters were set back (by damage or by someone with access to it) hands out
  addresses again that were already given: a privacy loss, not a loss of coins.
- An unencrypted wallet file whose post-quantum secret does not match its keys
  (a damaged file) is not encrypted: `encryptwallet` and the GUI say why.
  Restore a backup or move the coins to a new wallet.
- Each post-quantum key takes tens of milliseconds to derive, for receive and
  change addresses alike, and the wallet (and the node's block processing,
  which waits for it) is busy meanwhile: `keypoolrefill 1000` takes about a
  minute. Ask for what you need rather than the maximum.

## Miners and pools

- **Upgrade before the guard window starts (PQHeight - 720), not before
  PQHeight.** v25.3.3 relays and mines payments to witness v2 outputs. From the
  first block of the guard window a block with such an output is invalid
  (`pq-output-premature`), so anyone can make a pool that still runs v25.3.3
  mine blocks that the upgraded network rejects, at the cost of one transaction
  per block. This release keeps such payments out of its mempool, so its own
  blocks never contain one.
- **Switch the payout to a P2MR address before Phase A.** From Phase A a block
  whose coinbase pays a classical script is invalid. Below PQHeight a P2MR
  payout is refused, and inside the guard window it makes the block invalid.
- `getblocktemplate` reports, once PQHeight is set: `pq_height`,
  `pq_phase_a_height`, `pq_ec_off_height`, `pq_p2mr_active` and
  `pq_coinbase_must_be_p2mr`.
- `getauxblock` and `createauxblock` follow the stage of the block being built.
  `createauxblock` refuses a P2MR payout below PQHeight and a classical one from
  Phase A, with error code -5 and a message that names the height.
- `getauxblock` and `createauxblock` return the same work until the tip
  changes or the work is 20 minutes old, then new work with a current
  timestamp. Where the ASERT half-life is shorter than 20 minutes (testnet:
  2 minutes) the work is renewed after one half-life, never more often than
  the block interval. Work handed out before can be submitted until the tip
  changes. Pools should not cache it longer: an old timestamp makes the next
  block harder than it should be.
- The AuxPoW chain ID is 2828 (0x0B0C) on mainnet and regtest and 2829
  (0x0B0D) on testnet. A pool can merge-mine mainnet and testnet from the same
  parent job: being odd, the testnet ID never takes the mainnet slot.
- A P2MR input is about 2,023 vB; a standard transaction holds at most 49.
  Nodes relay and, by default, mine from 1 sat/vB (`-minrelaytxfee` and
  `-blockmintxfee`, 0.00001 BTCO/kvB), which is 2,023 satoshis per input. A
  sweep that pays less than a pool's `-blockmintxfee` waits in the mempool.
- **Pools that mine to a locked wallet with `getauxblock`:** before PQHeight,
  unlock the wallet once and run `keypoolrefill`. This creates the post-quantum
  keys so that the wallet can pay to them while locked. From 2,016 blocks
  before PQHeight `getauxblock` returns a `warning` if this was not done.
  If it was not done, from PQHeight until Phase A `getauxblock` pays a new
  classical address of the same wallet instead (the classical fallback), and
  the node log says so. From Phase A a classical payout is invalid, so
  `getauxblock` fails with instructions until the wallet has post-quantum keys.
  The fallback is only for a locked wallet: an unencrypted or unlocked wallet
  without post-quantum keys gets them from the first `getauxblock` from
  PQHeight and pays P2MR addresses.
  A found block is always submitted, whatever address it pays. No wallet lock
  is held while a block is built or submitted.
- **A locked wallet has a limited supply of post-quantum addresses.** Post-quantum
  keys can only be derived from the secret, so a locked wallet hands out the
  addresses derived ahead the last time it was unlocked: `-pqkeypool` of them
  (default 100), where a classical descriptor wallet derives new addresses
  without limit while locked. `getauxblock` uses one for each block found.
  When fewer than 10 are left it returns a `warning` and logs it; when none is
  left it fails with error -12 (`no post-quantum addresses left`), and from
  Phase A, where there is no classical fallback, the pool mines no BitcoinOil
  block until the wallet is unlocked. Every `walletpassphrase` derives the
  missing keys again. Start the node with a `-pqkeypool` that covers the blocks
  you expect to find between two unlocks (each key takes about 56 ms to derive,
  for receiving and for change), watch `pq_keypoolsize` in `getwalletinfo`, or
  use `createauxblock` with a fixed P2MR address. A wallet that ran out while
  locked also reports `pq_rescan_needed` (see "Wallet users").
- **Payouts to miners.** From Phase A a payment with one classical output is
  refused as a whole: a `sendmany` batch with a single classical miner address
  fails for every miner in it. `validateaddress` still reports classical
  addresses as valid. Have miners register `btco1z...` addresses before Phase A,
  and leave balances owed to classical addresses out of the batch until their
  owners do.
  `getauxblock` keeps its payout address until the coinbase of a connected
  block pays it, also when its template is submitted with `submitauxblock`;
  an unrelated block does not use up the address.
- Block weight limits are unchanged. One post-quantum input takes 8,092
  weight units, so a block holds at most about 490. Verified signatures are
  cached between the mempool and the block.

## Exchanges and services

- Upgrade before the guard window starts.
- A wallet that stays locked hands out at most `-pqkeypool` (default 100) new
  post-quantum addresses between two unlocks; `getnewaddress` then fails with
  `no post-quantum addresses left` until the next `walletpassphrase`. A service
  that creates a deposit address per customer from a locked wallet must raise
  `-pqkeypool` or unlock the wallet regularly (see "Miners and pools").
- Accept withdrawals to bech32m witness v2 addresses after activation; from
  Phase A withdrawals can only go to them.
- **Replace every deposit address between PQHeight and Phase A.** From Phase A
  no transaction can pay a classical address, so a customer cannot deposit to
  an old one; a P2MR address can be created only from the block before
  PQHeight. That leaves the 2,016 blocks (about 8 days) between the two.
- Move hot and cold wallet balances before the switch-off; cold storage needs
  the most lead time. Back up wallet files again after post-quantum keys are
  created.
- After the switch-off, `walletprocesspsbt`, `finalizepsbt` and `analyzepsbt`
  do not report a PSBT complete while it spends a classical output, spends
  P2MR through a script leaf instead of a post-quantum signature, or has an
  input without UTXO information (then its validity is unknown), and
  `finalizepsbt` and `analyzepsbt` say why.
- `decodescript` and `decoderawtransaction` report the type
  `witness_v2_p2mr`.
- `signrawtransactionwithkey` cannot sign a post-quantum input (the key is in
  the wallet that holds the secret); it keeps the witness that wallet put there
  and reports an unsigned post-quantum input as an error.
  `combinerawtransaction` keeps the first post-quantum witness that verifies.
  Both judge completeness by the rules of the next block: after the switch-off
  a classical input is never complete, however well it is signed.

## RPC fields

| RPC | Fields |
|---|---|
| `getdeploymentinfo` | `deployments.pq`, `deployments.pq_phase_a`, `deployments.pq_ec_off` (type `buried`, `active`, `height`), only once PQHeight is set |
| `getblocktemplate` | `pq_height`, `pq_phase_a_height`, `pq_ec_off_height`, `pq_p2mr_active`, `pq_coinbase_must_be_p2mr` |
| `getwalletinfo` | `pq_keys`, `pq_keypoolsize`, `pq_secret_from_master`, `pq_secret_warning`, `pq_backup_warning`, `pq_rescan_needed`, `pq_rescan_from` |
| `getbalances` | `mine.classical`, `mine.classical_immature`, `mine.frozen`, `mine.mweb_exit`, `mine.classical_switchoff_height`, `mine.classical_blocks_left`, `watchonly.frozen` |
| `exportpqsecret` | `secret`, `fingerprint`, `receive_index`, `change_index` |
| `importpqsecret` | arguments `secret`, `receive_index`, `change_index`, `rescan`, `fingerprint`, `replace_unused` |
| `exitmweb` | arguments `address`, `fee_rate` |

## Notes for wallet and protocol developers

- To build and sign P2MR spends with your own code (key format, leaf, control
  block, witness, sighash, test vectors), see [p2mr-signing.md](p2mr-signing.md).
- A P2MR output commits to a Merkle tree of leaves. Never create a tree of
  depth 0 (a single leaf whose control block has no sibling): as in BIP 360
  such an output can be spent by anyone until the switch-off, and is frozen
  from it on. The wallet always pairs the post-quantum leaf with a padding
  leaf, so its trees have depth 1.
- Leaf versions other than the post-quantum one (`0xc2`) are left open until
  the switch-off, so that a soft fork can give one a meaning (for example
  another signature scheme). From the switch-off every other leaf version
  fails. A new scheme must therefore be defined, as a soft fork, before the
  switch-off; adding one later is a hard fork.
- The switch-off rule (`SCRIPT_VERIFY_NO_EC`) assumes the witness rules are
  enforced: the node only schedules it where segwit is active at PQHeight.
  Software that builds its own script flag sets must not use it without
  `SCRIPT_VERIFY_WITNESS`.
- The PSBT and wallet checks after the switch-off (`ClassifySpendAfterECOff`)
  judge a post-quantum leaf as consensus does: its key length and algorithm,
  one signature of the right size, and the Merkle path.
- `-assumevalid` skips the script checks, P2MR ones included, of the given
  block and its ancestors, as for any other script; the other post-quantum
  rules (output types, the guard window, the coinbase rule of Phase A) are
  always checked.

## Relay policy

A P2MR spend is not relayed if it has an annex, a tree of depth 0, or (for a
tapscript leaf) a stack item larger than 80 bytes. Unknown leaf versions are
not relayed.

## Known limitations

- **No post-quantum multisig or scripts.** After the switch-off only single-key
  P2MR outputs (the SLH-DSA leaf) can be spent. Multisig wallets, cold-storage
  scripts and other classical scripts must move their balance to a single-key
  `btco1z…` address before the switch-off, or the coins are frozen.

- **No recovery of frozen coins** (see above).
- **libbitcoinoilconsensus cannot check P2MR.** Its `verify_script` calls take
  one spent output, but a P2MR signature covers all of them (as with
  taproot). It treats witness v2 as an unknown program and does not know the
  switch-off. Verify P2MR spends with a full node.
- **Classical timelocked contracts that open after the switch-off cannot be
  migrated** (CLTV/CSV contracts, HTLC refunds, pre-signed transactions with a
  later `nLockTime`, payment-channel penalty or refund paths). Close them, or
  move the coins through a cooperative path, before the switch-off.
- **Relay policy differs from v25.3.3 while PQHeight is not reached, also when
  none is set (intentional).** Transactions paying to a witness v2 32-byte
  program are refused (`p2mr-not-active`): such an output is spendable by
  anyone until PQHeight, and keeping these payments out of mempools is what
  makes the guard window work. Blocks with such outputs stay valid outside the
  guard window.
- **Late-upgraded nodes** past PQHeight need `-reindex`. The record that the
  node checked the rules carries the schedule (PQHeight, Phase A, switch-off,
  guard window); under another schedule it counts as missing. A start that
  only warns (the check could not be done) does not write the record. A downgrade after
  the node recorded that it checked the rules is not detected.
- **Kernel features in the MWEB exit window** other than peg-in and peg-out
  are not restricted.
- **A backup made before the first post-quantum key cannot restore P2MR
  coins.** Back up again after it, or keep `exportpqsecret`.
- **A wallet with post-quantum keys does not open in v25.3.3 or older.** Those
  releases refuse it with `Wallet corrupted`. The file is not damaged: the
  wallet carries a flag that keeps software without the post-quantum records
  from using it. Open it with this release. The block database can be read by
  both.
- **The Qt PSBT dialog** does not judge PSBTs against the switch-off; the
  broadcast still fails with the consensus error.
- **Legacy (BDB) wallets** are not tested: this build has no BDB.
- `signmessage` with a post-quantum key is not supported.
- Spending from P2MR needs the BitcoinOil Core wallet until other wallets add
  SLH-DSA.

## Testing on testnet

Testnet is a private network for the pool and node rehearsal; it has no seeds
and restarts from genesis for each rehearsal. It rehearses the rules, not
mainnet's timing: 1-minute blocks and a 2-minute ASERT half-life, so that the
whole rehearsal, genesis to switch-off, takes about 2 hours 15 minutes. From
the ASERT height there are no minimum-difficulty blocks: if hashrate leaves,
the next block keeps its difficulty until it is found, and the difficulty then
halves for every 2 minutes it took. Its
schedule is fixed in the code, not by options: guard window from block 1,
PQHeight 180, Phase A 190, switch-off 295. Testnet requires only 5 blocks after
the last classical coinbase matures (block 189 matures at 289) instead of
mainnet's 1,440; no coinbase can still be immature at the switch-off on either
network. Rewards from PQHeight on mature only around the switch-off, so
payouts from P2MR coins are rehearsed with coins received by transaction. The
`testnet3` folder of a data directory from an earlier testnet chain must be
deleted. See `contrib/pq-testing/TESTNET-REHEARSAL.md`.

## Testing on regtest

Heights can be set only on regtest (testnet's are fixed, see above):

```
bitcoinoild -regtest -pqheight=110 -pqphaseadelay=5 -pqecoffdelay=10
```

`-pqphaseadelay` and `-pqecoffdelay` are counted from `-pqheight` and default to
2,016 and 13,440. Regtest accepts short schedules (with a warning) for testing.
The guard window (720 blocks) applies on regtest too. The values must be whole
numbers (anything else is refused at start-up). Regtest activates BIP65 and
CSV at height 1, so `-pqheight=0` only warns. A block rejected under one
schedule stays marked invalid when the schedule of an existing regtest chain is
changed: clear it with `reconsiderblock`, or start a new chain. The script
`contrib/pq-testing/pq-regtest-walkthrough.sh` runs all three stages in about
130 blocks, and the functional tests `feature_pq_*.py` cover the life cycle.
