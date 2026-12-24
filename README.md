# BitcoinOil Core

BitcoinOil (BTCO) is an open-source, decentralized proof-of-work cryptocurrency using SHA-256d, ASERT difficulty adjustment, AuxPoW merged mining, and post-quantum cryptography.

**Latest stable release: [v25.4.0 — source, binaries and checksums](https://github.com/escapeneo/bitcoinoil/releases/tag/v25.4.0).**

## Mandatory Post-Quantum Upgrade

BitcoinOil Core v25.4.0 introduces the post-quantum consensus upgrade (BTCOIL-PQ-001), transitioning BitcoinOil from classical elliptic curve signatures to hash-based post-quantum signatures.

**This is a mandatory hard fork. All nodes, wallets, miners, pools, exchanges and services must upgrade to v25.4.0.**

The upgrade introduces:

- Pay-to-Merkle-Root (P2MR), based on BIP 360.
- SLH-DSA-SHA2-128s signatures, standardized under NIST FIPS 205.
- Native witness version 2 addresses encoded using Bech32m.
- Post-quantum mainnet addresses beginning with `btco1z`.
- Independent, randomly generated post-quantum wallet secrets.
- A phased transition away from ECDSA and Schnorr signatures.

The SHA-256d mining algorithm, ASERT difficulty adjustment and AuxPoW merged mining remain unchanged.

### Mainnet Activation Schedule

| Block height | Estimated date | Consensus change |
| --- | --- | --- |
| 164,280 | 21 December 2026 | Guard window begins. Mandatory upgrade deadline. |
| 165,000 | 24 December 2026 | Post-quantum activation. P2MR addresses become usable and MWEB is paused. |
| 167,016 | 1–2 January 2027 | Phase A. All new spendable outputs, including mining rewards, must use P2MR. |
| 178,440 | 18 February 2027 | Classical signature switch-off. Unmigrated classical and MWEB funds become frozen. |

Dates are estimates based on a six-minute block interval. Consensus activation is determined exclusively by block height.

Nodes upgraded after post-quantum activation may require `-reindex`.

For complete technical details, see:

- [Post-quantum upgrade and migration guide](doc/post-quantum.md)
- [v25.4.0 release notes](doc/release-notes-pq.md)
- [P2MR signing specification and test vectors](doc/p2mr-signing.md)

## Wallet Users

All holders must migrate their existing funds to a post-quantum `btco1z` address before block **178,440**.

BitcoinOil Core provides native support for generating, receiving and spending post-quantum outputs.

- Upgrade to BitcoinOil Core v25.4.0.
- Generate a new post-quantum receiving address after activation.
- Transfer existing funds to the new address.
- Create a fresh wallet backup after the first post-quantum key is generated.
- Complete migration before the classical signature switch-off.

Post-quantum keys are derived from an independent, randomly generated 32-byte secret. Existing HD seeds, descriptor exports and wallet backups created before post-quantum key generation do not contain this secret.

Use `backupwallet` to create a new wallet backup or `exportpqsecret` to securely export the post-quantum secret and its associated recovery information.

Never disclose your wallet secrets to anyone.

### Electrum, Multisig and Time-Locked Funds

Electrum can send funds to post-quantum addresses but does not currently support holding or spending post-quantum funds.

Post-quantum multisig is not currently supported. Classical multisig wallets and time-locked contracts must migrate their funds before the classical signature switch-off, using cooperative settlement where necessary.

Funds remaining in classical addresses after block 178,440 will be frozen. No recovery mechanism currently exists or is promised.

### Transaction Fees and Size

Post-quantum signatures are larger than classical signatures.

| Parameter | Value |
| --- | --- |
| Signature algorithm | SLH-DSA-SHA2-128s |
| Signature size | 7,856 bytes |
| Post-quantum input size | Approximately 2,023 vB |
| Input weight | Approximately 8,092 WU |
| Default minimum relay fee | 1 sat/vB |
| Approximate minimum fee per PQ input | 2,023 satoshis |
| Maximum PQ inputs per standard transaction | 49 |
| Default P2MR dust threshold | 6,198 satoshis |

Users are encouraged to avoid creating unnecessarily small outputs and consolidate funds when network fees are low.

## Mining and Pool Operators

BitcoinOil uses SHA-256d proof-of-work and supports AuxPoW merged mining.

AuxPoW has been active since mainnet block 155,000. ASERT difficulty adjustment has been active since block 157,500.

The post-quantum upgrade does not change the mining algorithm or mainnet AuxPoW chain ID.

| Network | AuxPoW chain ID |
| --- | --- |
| Mainnet | `0x0B0C` |
| Testnet | `0x0B0D` |
| Regtest | `0x0B0C` |

All mining nodes and pool daemons must run v25.4.0.

### AuxPoW Integration

Pools using `getauxblock`, `createauxblock` and `submitauxblock` must follow the consensus rules applicable to the block being constructed.

- `getauxblock` automatically transitions to post-quantum mining rewards after activation, provided the wallet has available post-quantum keys.
- Pools using `createauxblock` must switch their payout address to a `btco1z` address between blocks 165,000 and 167,015.
- From block 167,016, classical payout addresses are rejected with RPC error `-5`.
- Pools using locked wallets should unlock them and run `keypoolrefill` to prepare post-quantum keys.
- Monitor `pq_keypoolsize` through `getwalletinfo` to prevent mining interruptions.
- The default post-quantum keypool size is 100 and can be configured using `-pqkeypool`.
- Pools may use `createauxblock` with a fixed post-quantum payout address.

AuxPoW work is refreshed when the chain tip changes or after 20 minutes on mainnet.

### Block Template Integration

Pools constructing blocks through `getblocktemplate` and `submitblock` must follow the upgraded daemon's consensus requirements.

The following fields are available through `getblocktemplate`:

- `pq_height`
- `pq_phase_a_height`
- `pq_ec_off_height`
- `pq_p2mr_active`
- `pq_coinbase_must_be_p2mr`

Custom block construction must preserve required witness commitments, transaction ordering, reward limits and consensus-required template data.

When constructing AuxPoW commitments, recompute the BitcoinOil Merkle root after modifying the child block's coinbase.

Pool operators must test their complete block construction, submission and payout paths before production deployment.

### Miner Payouts

From block 167,016, all new spendable outputs, including mining rewards and pool payouts, must use post-quantum addresses.

Pool operators should require miners to register valid `btco1z` payout addresses before Phase A.

A `sendmany` transaction containing any classical recipient will fail in its entirety after Phase A.

See the [post-quantum integration guide](doc/post-quantum.md) for complete pool requirements.

## Exchanges and Third-Party Services

Exchanges, custodians, payment processors and other services integrating BitcoinOil must:

- Upgrade their nodes and wallets to v25.4.0.
- Support Bech32m witness version 2 addresses.
- Accept withdrawals to `btco1z` addresses after activation.
- Replace classical deposit addresses before block 167,016.
- Migrate hot and cold wallet balances before block 178,440.
- Create new backups after generating post-quantum keys.
- Monitor post-quantum keypool availability when using locked wallets.
- Update transaction fee estimation to account for larger post-quantum signatures.

Services implementing external transaction signing should follow the [P2MR signing specification](doc/p2mr-signing.md) and its associated test vectors.

## MWEB

MimbleWimble Extension Blocks (MWEB) were activated alongside ASERT at mainnet block 157,500.

Under the post-quantum upgrade, MWEB is paused from block 165,000.

- New MWEB peg-ins and outputs are disabled.
- Existing MWEB funds may only exit to post-quantum addresses during the migration window.
- The `exitmweb` RPC provides a mechanism for migrating confirmed MWEB funds.
- From block 178,440, the MWEB block must be empty and any remaining MWEB funds become frozen.

MWEB had not held coins on mainnet at the time of the v25.4.0 release.

## Network Parameters and Features

| Feature | Specification |
| --- | --- |
| Cryptocurrency | BitcoinOil |
| Ticker | BTCO |
| Consensus | Proof of Work |
| Mining algorithm | SHA-256d |
| Target block interval | 6 minutes |
| Difficulty adjustment | ASERT |
| Merged mining | AuxPoW |
| Mainnet AuxPoW chain ID | `0x0B0C` |
| Coinbase maturity | 100 blocks |
| Post-quantum signature scheme | SLH-DSA-SHA2-128s |
| Post-quantum output type | P2MR (BIP 360) |
| Post-quantum address encoding | Bech32m |
| Mainnet PQ address prefix | `btco1z` |
| Testnet PQ address prefix | `tbtco1z` |
| Regtest PQ address prefix | `rbtco1z` |
| License | MIT |

## Downloads

The latest stable release is available for Windows, Linux and macOS.

| Platform | Architecture | Distribution |
| --- | --- | --- |
| Windows | x86-64 | Portable ZIP |
| Windows | x86-64 | Installer |
| Linux | x86-64 | TAR.GZ |
| macOS | Apple Silicon (ARM64) | DMG / TAR.GZ |
| macOS | Intel (x86-64) | DMG / TAR.GZ |

**[Download BitcoinOil Core v25.4.0](https://github.com/escapeneo/bitcoinoil/releases/tag/v25.4.0)**

Release binaries are built reproducibly using Guix. Verify downloaded files against the published `SHA256SUMS`.

Windows and macOS release binaries are not currently signed with platform developer certificates.

## Building from Source

For production deployments, use a published release tag rather than a moving development branch.

The following example builds the command-line daemon on Linux, assuming the required build dependencies are installed:

```sh
git clone --branch v25.4.0 https://github.com/escapeneo/bitcoinoil.git
cd bitcoinoil
contrib/mweb/build_libfmt.sh "$HOME/btco-fmt"
./autogen.sh
PKG_CONFIG_PATH="$HOME/btco-fmt/lib/pkgconfig" ./configure --without-gui --with-incompatible-bdb
make -j4
```

Verify the compiled version:

```sh
src/bitcoinoild --version
```

The reported version should be `v25.4.0`.

Additional build instructions and platform-specific dependencies are available in the [documentation](doc).

## What Is BitcoinOil Core?

BitcoinOil Core is the reference implementation of the BitcoinOil protocol.

It connects to the BitcoinOil peer-to-peer network to download, independently verify and relay blocks and transactions according to the network's consensus rules.

BitcoinOil Core includes:

- A fully validating peer-to-peer node.
- An integrated cryptocurrency wallet.
- Native post-quantum address generation and transaction signing.
- A graphical wallet interface (BitcoinOil-Qt).
- A command-line daemon (bitcoinoild).
- A command-line RPC client (bitcoinoil-cli).
- JSON-RPC interfaces for application and service integration.
- SHA-256d and AuxPoW mining interfaces.
- Mainnet, testnet and regtest environments.

The graphical user interface can optionally be disabled when building headless nodes.

Further information is available in the [documentation](doc).

## Testnet

BitcoinOil provides a dedicated testnet for developers, miners, pools, exchanges and other integrators.

Testnet uses a shorter post-quantum activation schedule to facilitate testing.

| Stage | Testnet block height |
| --- | --- |
| Post-quantum activation | 180 |
| Phase A | 190 |
| Classical signature switch-off | 295 |

Testnet uses a one-minute block interval and a separate AuxPoW chain ID (`0x0B0D`), allowing simultaneous merged mining of mainnet and testnet.

See the [testnet rehearsal documentation](contrib/pq-testing/TESTNET-REHEARSAL.md).

## Development Process

The `main` branch tracks published stable code and its documentation.

The `next` branch integrates changes intended for future releases. Changes in `next` are not considered stable releases until explicitly tagged and published.

Production deployments should always use a published [release tag](https://github.com/escapeneo/bitcoinoil/releases).

Stable code is promoted to `main` after release checks pass.

The contribution workflow is described in [CONTRIBUTING.md](CONTRIBUTING.md).

Additional development guidelines are available in [doc/developer-notes.md](doc/developer-notes.md).

## Testing

BitcoinOil Core is security-critical software. Changes to consensus, cryptography, wallet functionality and transaction validation require careful testing and review.

### Automated Testing

Developers are encouraged to write unit tests for new functionality and regression tests for existing functionality.

Unit tests can be compiled and executed using:

```sh
make check
```

Additional information is available in [src/test/README.md](src/test/README.md).

Functional and integration tests are written in Python and can be executed using:

```sh
test/functional/test_runner.py
```

Continuous integration workflows build and test BitcoinOil Core across Windows, Linux and macOS.

### Post-Quantum Testing

The v25.4.0 post-quantum upgrade underwent:

- Unit and functional testing.
- Regtest testing by mining pool operators.
- A complete testnet rehearsal with miners.science on 17 December 2026.
- Testing with independent pool software and an independent SLH-DSA signer.
- Verification of post-quantum transaction signing and mining payouts.
- Verification of classical signature rejection after the switch-off.
- Multiple rounds of AI-assisted adversarial code review.
- Reproducible Guix release builds.

The post-quantum consensus implementation has not yet undergone independent review by another developer.

Independent testing, cryptographic review and consensus code review are encouraged.

### Manual Quality Assurance

Changes should be tested by someone other than the developer who implemented them, particularly for consensus-critical, cryptographic or high-risk changes.

Contributors should include a test plan in pull requests whenever testing is not straightforward.

## Known Limitations

- Post-quantum multisig is not currently supported.
- Post-quantum message signing through `signmessage` is not supported.
- Electrum does not currently support holding or spending P2MR funds.
- Older BitcoinOil Core versions cannot open wallets containing post-quantum keys.
- Locked wallets have a limited supply of pre-generated post-quantum addresses.
- `libbitcoinoilconsensus` does not currently validate P2MR spends.
- Legacy BDB wallets have not been tested with this release.
- Post-quantum signatures require more transaction space than classical signatures.
- No recovery mechanism currently exists for funds frozen after the classical signature switch-off.

## Translations

Translations and translation updates can be submitted through [BitcoinOil Core's Transifex project](https://www.transifex.com/bitcoinoil/bitcoinoil/).

Translations are periodically imported into the repository.

See the [translation process](doc/translation_process.md) for additional information.

Translation changes should not be submitted directly through GitHub pull requests, as subsequent Transifex imports may overwrite them.

## Contributing

Contributions are welcome, including:

- Protocol development.
- Cryptographic research and review.
- Security auditing.
- Wallet development.
- Mining and pool integrations.
- Testing and bug reports.
- Documentation improvements.
- Translations.

Please review [CONTRIBUTING.md](CONTRIBUTING.md) before submitting a pull request.

## License

BitcoinOil Core is released under the terms of the MIT license.

See [COPYING](COPYING) or [opensource.org/licenses/MIT](https://opensource.org/licenses/MIT) for more information.
