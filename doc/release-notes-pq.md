BitcoinOil Core post-quantum upgrade: release notes (draft)
===========================================================

This is a draft for a release that has not been made. It describes the
post-quantum upgrade (BTCOIL-PQ-001) on top of v25.3.3. The full description,
with what node operators, miners, pools, exchanges and wallet users have to
do, is in [post-quantum.md](post-quantum.md).

No activation heights are set
-----------------------------

**No activation height is set on mainnet.** None of the consensus rules below
is in force there, and the node validates blocks as v25.3.3 does. Testnet, a
private rehearsal network, has a fixed short schedule (PQHeight 180, Phase A
190, switch-off 295), 1-minute blocks and a 2-minute ASERT half-life, so that
the whole rehearsal takes about 2 hours 15 minutes; it rehearses the rules,
not mainnet's timing (see `contrib/pq-testing/TESTNET-REHEARSAL.md`).
The one difference is a relay policy (see "Relay policy"). The upgrade can be
tried on regtest with `-pqheight`, `-pqphaseadelay` and `-pqecoffdelay`, or
with `contrib/pq-testing/pq-regtest-walkthrough.sh`. A later release will set
the heights. The heights chosen for mainnet:

| Stage | Mainnet height | Expected (UTC, at 6-minute blocks) |
|---|---|---|
| Guard window starts | 164,280 | about 21 December 2026 |
| Activation (PQHeight) | 165,000 | about 24 December 2026 |
| Phase A | 167,016 | about 2 January 2027 |
| Classical switch-off | 178,440 | about 18 February 2027 |

The dates are estimates from block 163,321 on 17 December 2026; only the
heights count. Miners, pools and exchanges must upgrade before block
164,280, where the guard window starts.

New output type
---------------

- Pay-to-Merkle-Root (P2MR, BIP 360): witness version 2, 32-byte program,
  native only. Addresses are bech32m and start with `btco1z` (mainnet),
  `tbtco1z` (testnet) and `rbtco1z` (regtest).
- The post-quantum leaf (leaf version `0xc2`) holds an SLH-DSA-SHA2-128s
  (FIPS 205) public key; the signature (7,856 bytes) is in the witness and
  signs the BIP 341/342 tapscript sighash (`SIGHASH_DEFAULT` only). Wallet
  outputs are a two-leaf tree with an `OP_RETURN` padding leaf, never
  anyone-can-spend.
- P2MR requires segwit, which is active on BitcoinOil.

Stages
------

All by block height, once a height is set:

| Stage | Height | Rule |
|---|---|---|
| Guard window | PQHeight - 720 to PQHeight - 1 | No P2MR output may be created (coinbase and HogEx included) |
| Activation | PQHeight | P2MR is validated; wallets hand out P2MR addresses. MWEB is paused |
| Phase A | PQHeight + 2,016 | Every new output, the block reward included, must be P2MR |
| Switch-off | PQHeight + 13,440 (about 8 weeks) | secp256k1 (ECDSA and Schnorr) signatures stop being valid; coins left in classical addresses and in MWEB are frozen |

Frozen coins stay in the UTXO set. No recovery mechanism exists or is
promised. Move coins before the switch-off.

At each stage boundary the node removes from its mempool only the
transactions that the next block would not accept (and their descendants).
Wallet transactions that a stage makes invalid are marked abandoned
automatically.

MWEB
----

From PQHeight MWEB is paused: no peg-ins and no new MWEB outputs. Between
PQHeight and the switch-off (the exit window) MWEB coins can only leave MWEB,
pegged out in full to a P2MR address: the new RPC `exitmweb` does this for
every confirmed MWEB coin of a wallet, and `getbalances` reports them as
`mweb_exit`. From the switch-off the MWEB block must be empty and MWEB coins
that were not moved out are frozen.

Wallet
------

- **Keys and backups.** Post-quantum keys come from a 32-byte **random**
  secret stored with the wallet's other private keys (encrypted when the wallet
  is). It is not derived from the seed, the master key or the descriptors, so
  `listdescriptors true`, the seed and every wallet backup made before the
  first post-quantum key do **not** contain it. Back up the wallet file again
  once `getwalletinfo` reports `pq_keys: true`, or write down the output of the
  new RPC `exportpqsecret`; restore with `restorewallet`, or with
  `importpqsecret` into a new wallet. `-pqkeypool` (default 100) sets how many
  post-quantum addresses are looked ahead on restore and rescan.
- **Encryption.** `encryptwallet` keeps the post-quantum secret (encrypted), so
  an unencrypted copy made after the keys were created can still spend every
  P2MR coin of the wallet; the RPC and the GUI say so. Encrypt a wallet before
  using it, or create it with a passphrase.
- **Locked wallets.** A wallet that was locked while it processed blocks past
  PQHeight may miss coins: `getwalletinfo` reports `pq_rescan_needed`, stored
  in the wallet until a complete rescan from PQHeight with the wallet unlocked.
- **Balances.** `getbalances` reports `classical`, `classical_immature`,
  `frozen`, `mweb_exit`, `classical_switchoff_height` and
  `classical_blocks_left`. The GUI shows classical and frozen amounts and
  offers "Migrate now".
- **Change.** From PQHeight change goes to P2MR addresses; a post-quantum change
  address is used up only by a transaction that pays change.
  `getrawchangeaddress` accepts `p2mr`.
- **Fees and dust.** A post-quantum input takes about 2,023 virtual bytes. A
  P2MR output below 6,198 satoshis is dust at the default relay fee.
  Consolidate when fees are low and avoid many small outputs.
- Wallets without private keys cannot create post-quantum keys.
- A wallet with post-quantum keys does not open in v25.3.3 or older: those
  releases report `Wallet corrupted`. The file is not damaged; open it with
  this release.

Multisig, scripts and timelocks
-------------------------------

There is no post-quantum multisig. After the switch-off only single-key P2MR
outputs can be spent. Multisig wallets, cold-storage scripts and other
classical scripts must move their balance to a single-key `btco1z...` address
before the switch-off. Classical time-locked contracts that open only after
the switch-off (CLTV/CSV contracts, HTLC refunds, pre-signed transactions with
a later `nLockTime`, payment-channel refund and penalty paths) cannot be
migrated then: close them, or move the coins through a cooperative path,
before the switch-off.

Mining and pools
----------------

- Miners and pools must upgrade before the guard window starts (PQHeight -
  720), not before PQHeight: v25.3.3 relays and mines payments to witness v2
  outputs, and from the first block of the guard window a block with one is
  invalid.
- `getblocktemplate`, `getauxblock` and `createauxblock` follow the stage of
  the block being built. `createauxblock` refuses a P2MR payout below
  PQHeight and a classical one from Phase A. `getblocktemplate` reports the
  stage heights, `pq_p2mr_active` and `pq_coinbase_must_be_p2mr`.
- Pools that mine to a locked wallet with `getauxblock` must unlock it once and
  run `keypoolrefill` before PQHeight, so that the post-quantum keys exist; from
  2,016 blocks before PQHeight `getauxblock` returns a `warning` if this was
  not done. Without post-quantum keys it pays a classical address of the same
  wallet from PQHeight until Phase A, and from Phase A it fails with
  instructions, because a classical payout is then invalid.
- A locked wallet hands out only the post-quantum addresses derived ahead when
  it was last unlocked (`-pqkeypool`, default 100); a classical descriptor
  wallet has no such limit. `getauxblock` uses one per block found, warns when
  fewer than 10 are left and fails when none is left. Unlock the wallet in
  time, raise `-pqkeypool`, or use `createauxblock` with a fixed P2MR address.
  The same limit applies to `getnewaddress` in a locked wallet.
- `getauxblock` and `createauxblock` renew their work after one ASERT
  half-life where that is shorter than 20 minutes (testnet: 2 minutes).
  Mainnet keeps 20 minutes. Work handed out before can still be submitted
  until the tip changes.

Raw transactions and PSBT
-------------------------

`signrawtransactionwithwallet`, `signrawtransactionwithkey`,
`combinerawtransaction` and the PSBT RPCs keep and check post-quantum
witnesses under the rules of the next block. After the switch-off no
transaction or PSBT that spends a classical output is reported complete.

Node
----

- The node records in its block database that it enforced the post-quantum
  rules, with the schedule. A node first started past PQHeight without that
  record refuses to start and asks for `-reindex`. Upgrade before the guard
  window starts.
- `getdeploymentinfo` lists `pq`, `pq_phase_a` and `pq_ec_off` once PQHeight
  is set.

Relay policy
------------

Until PQHeight, also while no height is set, transactions paying to a
witness v2 32-byte program are not relayed (`p2mr-not-active`): such an
output is spendable by anyone until PQHeight. A P2MR spend with an annex, a
tree of depth 0 or a tapscript stack item larger than 80 bytes is not relayed,
nor is an unknown leaf version.

Known limitations
-----------------

- `libbitcoinoilconsensus` cannot check P2MR spends.
- Legacy (BDB) wallets are not tested; this build has no BDB.
- `signmessage` with a post-quantum key is not supported.
- Spending from P2MR needs the BitcoinOil Core wallet until other wallets add
  SLH-DSA.
