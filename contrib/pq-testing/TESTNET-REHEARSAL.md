# BTCO post-quantum upgrade: testnet rehearsal

For pool operators and node operators. The testnet is a private BTCO network for this rehearsal. Its post-quantum schedule is fixed in the code, so every stage of the upgrade happens with real, merge-mined blocks, under the same rules as mainnet. The whole rehearsal, from the genesis block to the classical switch-off, takes about **2 h 15 min**. Nothing here touches mainnet.

**Only the rules are rehearsed, not mainnet's timing.** Testnet has 1-minute blocks and a 2-minute ASERT half-life (mainnet: 6 minutes and 2 hours), and its switch-off comes 5 blocks after the last classical coinbase matures (mainnet: 1,440 blocks, about 6 days). Stages that take days on mainnet take minutes here.

For what each stage changes, see [POOL-TEST-GUIDE.md](POOL-TEST-GUIDE.md) (pools) and [NODE-EXPLORER-TEST-GUIDE.md](NODE-EXPLORER-TEST-GUIDE.md) (nodes, explorers). Try the regtest steps there first: on testnet some steps have only a few minutes.

## Build

Same as step 1 of [POOL-TEST-GUIDE.md](POOL-TEST-GUIDE.md): a separate folder, `./configure --disable-fuzz-binary --without-gui`, binaries in `src/`. Use the commit we announce for the rehearsal: every participant must run the same schedule.

## Connect

| | |
|---|---|
| Network | `-testnet` (data in `<datadir>/testnet3`) |
| P2P port | 29712 |
| RPC port | 29711 |
| Addresses | `tbtco1…` (old), `tbtco1z…` (post-quantum, P2MR, 64 characters) |
| Seed node | `<SEED-IP>:29712` (published before the start) |

The rehearsal starts from the genesis block. **Delete `<datadir>/testnet3` from any earlier testnet run** (keep the config file): the old chain is not valid under this schedule.

`bitcoinoil.conf`:
```ini
testnet=1
server=1
[test]
addnode=<SEED-IP>:29712
rpcport=29711
port=29712
rpcuser=...
rpcpassword=...
fallbackfee=0.0002
```

Check:
```bash
./src/bitcoinoil-cli -testnet getblockchaininfo        # "chain": "test"
./src/bitcoinoil-cli -testnet getdeploymentinfo        # pq 180, pq_phase_a 190, pq_ec_off 295
```
`getblocktemplate` reports `pq_height`, `pq_phase_a_height`, `pq_ec_off_height`, `pq_p2mr_active` and `pq_coinbase_must_be_p2mr`. Keep the clocks of pool servers and nodes synchronised (NTP): with a 2-minute half-life a few seconds matter.

## Timeline

Minutes after block 109, for pools merge-mining with about 5 PH/s in total (simulated in `pow_tests/testnet_asert_ramp`). With more hashrate everything up to 180 comes a few minutes earlier, with less a few minutes later; after that, blocks come every minute. **Watch the height, not the clock.**

| Height | ≈ Minute | Stage | What happens |
|---|---|---|---|
| 0–109 | before 0 | Bootstrap | Minimum difficulty: seconds. Old (`tbtco1…`) coinbase addresses. Rewards mature from block 100. |
| 1–179 | until 20 | Guard window | No block may create a `tbtco1z…` output (`pq-output-premature`). |
| 110 | 0 | ASERT + MWEB | Difficulty climbs from minimum to the pools' hashrate: blocks every second at first. |
| ~165 | 5 | | Difficulty has caught up: 1-minute blocks from here on. |
| 179 | 19 | | `getnewaddress "" p2mr` works from here (the next block is PQHeight). |
| **180** | **20** | **PQHeight** (`pq`) | P2MR validated, MWEB paused (no peg-ins; MWEB coins may only leave to `tbtco1z…`). `getauxblock` pays `tbtco1z…`. |
| **190** | **30** | **Phase A** (`pq_phase_a`) | Every new output, the coinbase included, must be `tbtco1z…`. |
| 240 | 80 | Reorg test | Planned, coordinated (see below). |
| 280 | 120 | | The first `tbtco1z…` rewards (block 180) mature. |
| 289 | 129 | | The last old-address reward (block 189) matures: 6 blocks left to move it. |
| **295** | **135** | **EC-off** (`pq_ec_off`) | Old signatures invalid. Unmigrated old coins and MWEB coins are frozen. The MWEB block must be empty. |
| 300 | 140 | End | Final checks, then report. |

## If blocks slow down

- **Use a low share difficulty on the test port.** Each share that meets the testnet target gives at most one testnet block, so the share rate limits the block rate. With 1-minute blocks you need many shares per minute.
- **Keep the test apart from BTCO mainnet.** Testnet and mainnet both use chain ID 2828 (0x0B0C) and so the same slot in the merged-mining tree: a parent job can carry only one of them. Use a separate port or stratum instance.
- **Testnet has no minimum-difficulty blocks.** Under ASERT the difficulty of the next block is fixed by the tip. If hashrate leaves, the next block keeps its difficulty until someone finds it; after that the difficulty halves for every 2 minutes that block took, so one slow block is followed by fast ones. If the hashrate falls by a factor of 100, that one block takes about 100 minutes. Tell the coordinator before you take hashrate away.
- **Work is renewed every 2 minutes on testnet** while the tip does not change (mainnet: 20 minutes), so that a block found late carries a recent timestamp. Work handed out before stays valid until the tip changes. Do not cache `createauxblock`/`getauxblock` results longer on the pool side.

## What each pool does

**Before the start**
- Node built, synced to `<SEED-IP>`, YIIMP pointed at it, clocks on NTP.
- `getauxblock` with an encrypted wallet: unlock it once after the node created its post-quantum keys (`walletpassphrase`, then `keypoolrefill`).
- Have the YIIMP change of the coin's master wallet address ready: there are only 10 minutes for it.

**0–19 min (blocks 110–179): run-up**
- Mine to your current (old) address with `createauxblock`/`submitauxblock` or `getauxblock`. Watch the difficulty climb and settle.
- Optional: peg a few coins into MWEB (`tbtcomweb…`) before 180, to move them out later.

**19–30 min (blocks 179–189): switch payouts**
- From block 179: `getnewaddress "" p2mr` (`tbtco1z…`), `backupwallet`, `exportpqsecret` (store it).
- **Set the YIIMP master wallet address to the `tbtco1z…` address before block 190.** `createauxblock` with an old address is rejected from 190 on. `getauxblock` switches by itself at 180.
- Register one test miner with a `tbtco1z…` address (64 characters).
- Send the coordinator your `tbtco1z…` address.

**30–80 min (blocks 190–240): Phase A and payouts**
- Keep mining; check no aux block is rejected and found blocks pay `tbtco1z…`.
- Rewards from 180 on mature only at 280, so payouts use coins received by transaction: right after 180, move your mature old-address rewards to your `tbtco1z…` address, and the coordinator sends each pool test coins there. Wait one confirmation.
- Run YIIMP payouts (`sendmany`) from those `tbtco1z…` coins to several `tbtco1z…` miner addresses. Note the time per payout, the fee and the size. Minimum payout above 6,198 sat.
- Locked-wallet case (`getauxblock` pools), on a **spare node or wallet** only: a locked wallet that was never unlocked after its post-quantum keys were created pays an old address with a warning in blocks 180–189, and from 190 `getauxblock` fails with instructions. Check both reach your logs.

**Reorg test at height 240 (about minute 80)**
- When the chain reaches 237, the coordinator mines a private branch from 237 and releases it once it is longer than the public chain, replacing about 3 blocks. Keep your pool running.
- Check that YIIMP marks the replaced blocks as orphans, does not pay their rewards, keeps the stratum work current, and that `getauxblock`/`createauxblock` resume on the new tip.

**80–135 min (blocks 240–294): before EC-off**
- Move every remaining old-address coin of the pool wallet, and any MWEB coins, to `tbtco1z…`.
- The last old-address rewards (blocks up to 189) mature at 280–289: move them in blocks 289–294. This is the step that has about 6 days on mainnet and 6 minutes here.
- All pool funds must be on single-key `tbtco1z…` addresses (no multisig or time-locked wallets).

**From 135 min (block 295): EC-off**
- Mining continues unchanged; a payout from `tbtco1z…` coins still works; `getbalances` lists old coins as frozen.

## Node and explorer operators

Follow the chain through every stage. Check: P2MR addresses and large inputs (about 2,023 vB) display, the stage indicator switches at 180, 190 and 295, MWEB pages show the pause, ElectrumX indexes `tbtco1z…` scripthashes, and everything follows the reorg at 240.

## What to report

1. Pool name, node commit, YIIMP version, and whether you use `createauxblock` or `getauxblock`.
2. The height of the first block you found paying `tbtco1z…`, and any aux block rejected (with the error text).
3. Payouts: number of outputs, time to sign, fee, size.
4. The locked-wallet case: warning and failure messages as seen in your logs.
5. The reorg: orphans detected, payouts correct, time to resume work.
6. After EC-off: balances, frozen coins, any payout failure.
7. Anything unexpected: copy the full message, with the height and time.

Please report as comments on https://github.com/escapeneo/bitcoinoil/pull/27.
