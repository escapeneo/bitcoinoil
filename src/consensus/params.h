// Copyright (c) 2009-2010 Satoshi Nakamoto
// Copyright (c) 2009-2022 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOINOIL_CONSENSUS_PARAMS_H
#define BITCOINOIL_CONSENSUS_PARAMS_H

#include <uint256.h>

#include <chrono>
#include <limits>
#include <map>
#include <vector>

namespace Consensus {

/** Fixed mainnet hard-fork height. Not configurable by mainnet operators. */
static constexpr int MAINNET_AUXPOW_START_HEIGHT{155000};
static constexpr int32_t AUXPOW_CHAIN_ID{0x0B0C};
/** Fixed mainnet height of the second hard fork: ASERT and MWEB activate together. */
static constexpr int MAINNET_ASERT_MWEB_HEIGHT{157500};
/** ASERT has no activation height on this network. */
static constexpr int ASERT_DISABLED{std::numeric_limits<int>::max()};
/** Two hours. Chosen from simulation on mainnet data of November 2026:
 *  shorter values overshoot when a large miner leaves, longer ones recover
 *  slowly and hand out cheap blocks. */
static constexpr int64_t ASERT_HALF_LIFE{2 * 60 * 60};

/**
 * A buried deployment is one where the height of the activation has been hardcoded into
 * the client implementation long after the consensus change has activated. See BIP 90.
 */
enum BuriedDeployment : int16_t {
    // buried deployments get negative values to avoid overlap with DeploymentPos
    DEPLOYMENT_HEIGHTINCB = std::numeric_limits<int16_t>::min(),
    DEPLOYMENT_CLTV,
    DEPLOYMENT_DERSIG,
    DEPLOYMENT_CSV,
    DEPLOYMENT_SEGWIT,
    DEPLOYMENT_MWEB, // MWEB (LIPs 0002-0004). BitcoinOil activates it at a fixed height, not by version bits.
};
constexpr bool ValidDeployment(BuriedDeployment dep) { return dep <= DEPLOYMENT_MWEB; }

enum DeploymentPos : uint16_t {
    DEPLOYMENT_TESTDUMMY,
    DEPLOYMENT_TAPROOT, // Deployment of Schnorr/Taproot (BIPs 340-342)
    // NOTE: Also add new deployments to VersionBitsDeploymentInfo in deploymentinfo.cpp
    MAX_VERSION_BITS_DEPLOYMENTS
};
constexpr bool ValidDeployment(DeploymentPos dep) { return dep < MAX_VERSION_BITS_DEPLOYMENTS; }

/**
 * Struct for each individual consensus rule change using BIP9.
 */
struct BIP9Deployment {
    /** Bit position to select the particular bit in nVersion. */
    int bit{28};
    /** Start MedianTime for version bits miner confirmation. Can be a date in the past */
    int64_t nStartTime{NEVER_ACTIVE};
    /** Timeout/expiry MedianTime for the deployment attempt. */
    int64_t nTimeout{NEVER_ACTIVE};
    /** If lock in occurs, delay activation until at least this block
     *  height.  Note that activation will only occur on a retarget
     *  boundary.
     */
    int min_activation_height{0};

    /** Constant for nTimeout very far in the future. */
    static constexpr int64_t NO_TIMEOUT = std::numeric_limits<int64_t>::max();

    /** Special value for nStartTime indicating that the deployment is always active.
     *  This is useful for testing, as it means tests don't need to deal with the activation
     *  process (which takes at least 3 BIP9 intervals). Only tests that specifically test the
     *  behaviour during activation cannot use this. */
    static constexpr int64_t ALWAYS_ACTIVE = -1;

    /** Special value for nStartTime indicating that the deployment is never active.
     *  This is useful for integrating the code changes for a new feature
     *  prior to deploying it on some or all networks. */
    static constexpr int64_t NEVER_ACTIVE = -2;
};

/**
 * Parameters that influence chain consensus.
 */
struct Params {
    uint256 hashGenesisBlock;
    int nSubsidyHalvingInterval;
    /**
     * Hashes of blocks that
     * - are known to be consensus valid, and
     * - buried in the chain, and
     * - fail if the default script verify flags are applied.
     */
    std::map<uint256, uint32_t> script_flag_exceptions;
    /** Block height and hash at which BIP34 becomes active */
    int BIP34Height;
    uint256 BIP34Hash;
    /** Block height at which BIP65 becomes active */
    int BIP65Height;
    /** Block height at which BIP66 becomes active */
    int BIP66Height;
    /** Block height at which CSV (BIP68, BIP112 and BIP113) becomes active */
    int CSVHeight;
    /** Block height at which Segwit (BIP141, BIP143 and BIP147) becomes active.
     * Note that segwit v0 script rules are enforced on all blocks except the
     * BIP 16 exception blocks. */
    int SegwitHeight;
    /** Don't warn about unknown BIP 9 activations below this height.
     * This prevents us from warning about the CSV and segwit activations. */
    int MinBIP9WarningHeight;
    /**
     * Minimum blocks including miner confirmation of the total of 2016 blocks in a retargeting period,
     * (nPowTargetTimespan / nPowTargetSpacing) which is also used for BIP9 deployments.
     * Examples: 1916 for 95%, 1512 for testchains.
     */
    uint32_t nRuleChangeActivationThreshold;
    uint32_t nMinerConfirmationWindow;
    uint32_t nRuleChangeActivationThresholdV2;
    uint32_t nMinerConfirmationWindowV2;
    uint32_t V2ForkHeight;
    BIP9Deployment vDeployments[MAX_VERSION_BITS_DEPLOYMENTS];
    /** Proof of work parameters */
    uint256 powLimit;
    bool fPowAllowMinDifficultyBlocks;
    bool fPowNoRetargeting;
    int64_t nPowTargetSpacing;
    int64_t nPowTargetTimespan;
    std::chrono::seconds PowTargetSpacing() const
    {
        return std::chrono::seconds{nPowTargetSpacing};
    }
    int64_t DifficultyAdjustmentInterval() const { return nPowTargetTimespan / nPowTargetSpacing; }
    /** The best chain should have at least this much work */
    uint256 nMinimumChainWork;
    /** By default assume that the signatures in ancestors of this block are valid */
    uint256 defaultAssumeValid;

    /**
     * If true, witness commitments contain a payload equal to a BitcoinOil Script solution
     * to the signet challenge. See BIP325.
     */
    bool signet_blocks{false};
    std::vector<uint8_t> signet_challenge;

    /** Optional one-block grandfather for the known MWEB input-metadata exploit. */
    uint256 mweb_input_metadata_grandfather_blockhash;

    /** MWEB kernels signaling pegouts must contain at least one pegout at and after this height. */
    int mweb_pegout_feature_activation_height{0};

    /** MWEB kernels signaling extra data must contain non-empty extra data at and after this height. */
    int mweb_extradata_feature_activation_height{0};

    /** Frozen MWEB output IDs that may not be spent. */
    std::vector<uint256> frozen_mweb_output_ids;

    int DeploymentHeight(BuriedDeployment dep) const
    {
        switch (dep) {
        case DEPLOYMENT_HEIGHTINCB:
            return BIP34Height;
        case DEPLOYMENT_CLTV:
            return BIP65Height;
        case DEPLOYMENT_DERSIG:
            return BIP66Height;
        case DEPLOYMENT_CSV:
            return CSVHeight;
        case DEPLOYMENT_SEGWIT:
            return SegwitHeight;
        case DEPLOYMENT_MWEB:
            return MWEBHeight;
        } // no default case, so the compiler can warn about missing cases
        return std::numeric_limits<int>::max();
    }

    /** Auxpow parameters */
    int32_t nAuxpowChainId;
    /** Block height at which MWEB becomes active. Disabled on every network until an activation height is chosen. */
    int MWEBHeight{std::numeric_limits<int>::max()};
    int nAuxpowStartHeight;
    bool fStrictChainId;
    int nLegacyBlocksBefore; // -1 for "always allow"

    /** The height is that of the candidate block, not its parent. */
    bool IsAuxpowEnabled(int height) const { return height >= nAuxpowStartHeight; }

    /** ASERT difficulty adjustment (aserti3). Blocks at nAsertHeight and
     *  above take their target from the block at nAsertHeight - 1, the
     *  anchor, instead of LWMA. ASERT_DISABLED means it is not scheduled. */
    int nAsertHeight;
    /** Seconds ahead of or behind schedule that double or halve the target. */
    int64_t nAsertHalfLife;

    /** The height is that of the candidate block, not its parent. */
    bool IsAsertEnabled(int height) const { return height >= nAsertHeight; }

    /** BTCOIL-PQ-001 post-quantum upgrade. All three are heights of the candidate block.
     *  Disabled on mainnet until an activation height is chosen; testnet has a fixed rehearsal schedule.
     *  PQHeight - PQ_PRE_ACTIVATION_GUARD .. PQHeight - 1: no P2MR output may be created.
     *  PQHeight:       P2MR (witness v2) and the SLH-DSA leaf are validated; MWEB is paused
     *                  (no peg-ins, no new MWEB outputs).
     *  PQPhaseAHeight: new outputs must be P2MR (or unspendable, or the MWEB HogAddr).
     *  PQECOffHeight:  every secp256k1 signature check fails; the MWEB block must be empty. */
    int PQHeight{std::numeric_limits<int>::max()};
    int PQPhaseAHeight{std::numeric_limits<int>::max()};
    int PQECOffHeight{std::numeric_limits<int>::max()};
    bool IsPQActive(int height) const { return height >= PQHeight; }
    bool IsPQPhaseA(int height) const { return height >= PQPhaseAHeight; }
    bool IsPQECOff(int height) const { return height >= PQECOffHeight; }
    /** Blocks the classical switch-off must leave after Phase A, on top of the coinbase maturity.
     *  From Phase A every coinbase output is P2MR, so the last classical coinbase is in block
     *  PQPhaseAHeight - 1. With this gap it matures and its owner still has about 6 days of blocks to
     *  migrate it: no mined coin can be frozen while immature. Mainnet's value (and the default). */
    static constexpr int PQ_MIN_BLOCKS_AFTER_MATURITY{1440};
    /** This network's minimum of those blocks, used by IsPQScheduleSane. PQ_MIN_BLOCKS_AFTER_MATURITY
     *  except on testnet, a short rehearsal network, where only a few blocks are kept. Never below 1: the
     *  last classical coinbase must have matured before the switch-off freezes it. */
    int nPQMinBlocksAfterMaturity{PQ_MIN_BLOCKS_AFTER_MATURITY};
    /** Default distance of Phase A from PQHeight: about 8 days (2,016 blocks at 6 minutes). */
    static constexpr int PQ_DEFAULT_PHASE_A_DELAY{2016};
    /** Default distance of the classical switch-off from PQHeight: about 8 weeks (13,440 blocks, 56 days of
     *  240 blocks). It must leave the maturity gap after Phase A (checked in kernel/chainparams.cpp). */
    static constexpr int PQ_DEFAULT_EC_OFF_DELAY{13440};
    /** Whether the three heights are ordered and leave the network's gap (nPQMinBlocksAfterMaturity), and segwit, BIP65 and CSV are active by
     *  PQHeight. A disabled upgrade is sane. Checked at
     *  start-up for mainnet and testnet; regtest may use shorter schedules for tests. */
    bool IsPQScheduleSane(int coinbase_maturity) const
    {
        const int never{std::numeric_limits<int>::max()};
        // Disabled means all three: a later stage must not be scheduled without the first.
        if (PQHeight == never) return PQPhaseAHeight == never && PQECOffHeight == never;
        // P2MR is a witness program: before segwit an output to it could be spent by anyone.
        if (PQHeight < SegwitHeight) return false;
        // A P2MR script leaf runs under the block's script flags: its timelocks must be enforced from activation.
        if (PQHeight < BIP65Height || PQHeight < CSVHeight) return false;
        if (PQPhaseAHeight < 1) return false; // the genesis block pays a classical script
        if (PQHeight > PQPhaseAHeight || PQPhaseAHeight > PQECOffHeight) return false;
        if (nPQMinBlocksAfterMaturity < 1) return false;
        return int64_t{PQECOffHeight} - PQPhaseAHeight >= int64_t{coinbase_maturity} + nPQMinBlocksAfterMaturity;
    }
    /** Blocks just below PQHeight in which no P2MR output may be created (`pq-output-premature`). Below
     *  PQHeight a witness v2 output is spendable by anyone. Wallets start paying to P2MR when the next
     *  block is PQHeight; without this rule a miner who reorganises the chain back below PQHeight could
     *  confirm such a payment in a block below PQHeight and take the output in the same block. With it,
     *  the attacker must replace more than this many blocks (720 blocks, about 3 days at 6 minutes). Same
     *  value on every network. */
    static constexpr int PQ_PRE_ACTIVATION_GUARD{720};
    bool IsPQPreActivationGuard(int height) const
    {
        return PQHeight != std::numeric_limits<int>::max() && height < PQHeight &&
               int64_t{height} >= int64_t{PQHeight} - PQ_PRE_ACTIVATION_GUARD;
    }
    /** First height at which any post-quantum consensus rule applies (the guard window; never the genesis
     *  block, which is not validated), or numeric_limits<int>::max() if the upgrade is not scheduled. */
    int PQFirstRuleHeight() const
    {
        if (PQHeight == std::numeric_limits<int>::max()) return PQHeight;
        return std::max(1, PQHeight - PQ_PRE_ACTIVATION_GUARD);
    }
    /** True when height is the first block of any PQ stage. */
    bool IsPQBoundary(int height) const { return height == PQHeight || height == PQPhaseAHeight || height == PQECOffHeight; }

    /**
     * Check whether or not to allow legacy blocks at the given height.
     * @param nHeight Height of the block to check.
     * @return True if it is allowed to have a legacy version.
     */
    bool AllowLegacyBlocks(unsigned nHeight) const
    {
        if (nLegacyBlocksBefore < 0)
            return true;
        return static_cast<int> (nHeight) < nLegacyBlocksBefore;
    }

};

} // namespace Consensus

#endif // BITCOINOIL_CONSENSUS_PARAMS_H
