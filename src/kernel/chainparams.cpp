// Copyright (c) 2010 Satoshi Nakamoto
// Copyright (c) 2009-2020 The Bitcoin Core developers
// Copyright (c) 2024 The BitcoinOil Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <kernel/chainparams.h>

#include <chainparamsseeds.h>
#include <arith_uint256.h>
#include <consensus/amount.h>
#include <consensus/consensus.h>
#include <consensus/merkle.h>
#include <consensus/params.h>
#include <hash.h>
#include <chainparamsbase.h>
#include <logging.h>
#include <primitives/block.h>
#include <primitives/transaction.h>
#include <script/interpreter.h>
#include <script/script.h>
#include <uint256.h>
#include <util/strencodings.h>

#include <algorithm>
#include <cassert>
#include <cstdint>
#include <cstring>
#include <type_traits>

// BTCOIL-PQ-001: the default schedule must pass IsPQScheduleSane (Phase A + maturity + the migration gap before the switch-off).
static_assert(Consensus::Params::PQ_DEFAULT_EC_OFF_DELAY - Consensus::Params::PQ_DEFAULT_PHASE_A_DELAY >= COINBASE_MATURITY + Consensus::Params::PQ_MIN_BLOCKS_AFTER_MATURITY);

static CBlock CreateGenesisBlock(const char* pszTimestamp, const CScript& genesisOutputScript, uint32_t nTime, uint32_t nNonce, uint32_t nBits, int32_t nVersion, const CAmount& genesisReward)
{
    CMutableTransaction txNew;
    txNew.nVersion = 1;
    txNew.vin.resize(1);
    txNew.vout.resize(1);
    txNew.vin[0].scriptSig = CScript() << 486604799 << CScriptNum(4) << std::vector<unsigned char>((const unsigned char*)pszTimestamp, (const unsigned char*)pszTimestamp + strlen(pszTimestamp));
    txNew.vout[0].nValue = genesisReward;
    txNew.vout[0].scriptPubKey = genesisOutputScript;

    CBlock genesis;
    genesis.nTime    = nTime;
    genesis.nBits    = nBits;
    genesis.nNonce   = nNonce;
    genesis.nVersion = nVersion;
    genesis.vtx.push_back(MakeTransactionRef(std::move(txNew)));
    genesis.hashPrevBlock.SetNull();
    genesis.hashMerkleRoot = BlockMerkleRoot(genesis);
    return genesis;
}

/**
 * Build the genesis block. Note that the output of its generation
 * transaction cannot be spent since it did not originally exist in the
 * database.
 *
 * CBlock(hash=000000000019d6, ver=1, hashPrevBlock=00000000000000, hashMerkleRoot=4a5e1e, nTime=1729360335, nBits=1d00ffff, nNonce=45125248, vtx=1)
 *   CTransaction(hash=4a5e1e, ver=1, vin.size=1, vout.size=1, nLockTime=0)
 *     CTxIn(COutPoint(000000, -1), coinbase 04ffff001d0104455468652054696d65732030332f4a616e2f32303039204368616e63656c6c6f72206f6e206272696e6b206f66207365636f6e64206261696c6f757420666f722062616e6b73)
 *     CTxOut(nValue=50.00000000, scriptPubKey=0x5F1DF16B2B704C8A578D0B)
 *   vMerkleTree: 4a5e1e
 */
static CBlock CreateGenesisBlock(uint32_t nTime, uint32_t nNonce, uint32_t nBits, int32_t nVersion, const CAmount& genesisReward)
{
    const char* pszTimestamp = "The Times 10 19 2024 Three former DPPs back assisted dying law ";
    const CScript genesisOutputScript = CScript() << ParseHex("04f754638f21c34f6c384c9a555c7f4141005d80dfd6b01fb87a95216f347911a3eba3fe0e03002bb771a5fd67133573261a9752e9b381634ce7cce7ab92a9058d") << OP_CHECKSIG;
    return CreateGenesisBlock(pszTimestamp, genesisOutputScript, nTime, nNonce, nBits, nVersion, genesisReward);
}

/**
 * Main network on which people trade goods and services.
 */
class CMainParams : public CChainParams {
public:
    CMainParams() {
        strNetworkID = CBaseChainParams::MAIN;
        consensus.signet_blocks = false;
        consensus.signet_challenge.clear();
        consensus.nSubsidyHalvingInterval = 185900;
        consensus.BIP34Height = 0;
        consensus.BIP34Hash = uint256S("0x00000000baccc78f2852f3943bb19ff89df6d374252e72f6b487e68c0d839d54");
        consensus.BIP65Height = 0; 
        consensus.BIP66Height = 0; 
        consensus.CSVHeight = 0; 
        consensus.SegwitHeight = 0; 
        consensus.MinBIP9WarningHeight = 0;
        consensus.powLimit = uint256S("00000000ffffffffffffffffffffffffffffffffffffffffffffffffffffffff");
        consensus.nPowTargetTimespan =  24 * 60;
        consensus.nPowTargetSpacing = 6 * 60;
        consensus.fPowAllowMinDifficultyBlocks = false;
        consensus.fPowNoRetargeting = false;
        consensus.V2ForkHeight = 3690;
        consensus.nRuleChangeActivationThreshold = 4;
        consensus.nMinerConfirmationWindow = 4;
        consensus.nRuleChangeActivationThresholdV2 = 1800;
        consensus.nMinerConfirmationWindowV2 = 2400;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].bit = 28;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nStartTime = Consensus::BIP9Deployment::NEVER_ACTIVE;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].min_activation_height = 0;

        // Deployment of Taproot (BIPs 340-342)
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].bit = 2;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nStartTime = Consensus::BIP9Deployment::ALWAYS_ACTIVE;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].min_activation_height = 0; 

        consensus.nMinimumChainWork = uint256S("0x000000000000000000000000000000000000000000000089ebbdce68a3bd89df");
        consensus.defaultAssumeValid = uint256S("0x000000000000000a22d593f73bb24dee585ebfad4c9531b0c565da411c54a861"); // 2000

        // Merge mining (AuxPoW).  Regular blocks stay valid at all heights;
        // merge-mined blocks are accepted from nAuxpowStartHeight on.
        consensus.nAuxpowChainId = Consensus::AUXPOW_CHAIN_ID;
        consensus.nAuxpowStartHeight = Consensus::MAINNET_AUXPOW_START_HEIGHT;
        consensus.fStrictChainId = true;
        consensus.nLegacyBlocksBefore = -1;
        // Second hard fork: ASERT difficulty and MWEB activate in the same block.
        consensus.nAsertHeight = Consensus::MAINNET_ASERT_MWEB_HEIGHT;
        consensus.nAsertHalfLife = Consensus::ASERT_HALF_LIFE;
        consensus.MWEBHeight = Consensus::MAINNET_ASERT_MWEB_HEIGHT;
        // BTCOIL-PQ-001: the full migration gap after maturity (about 6 days).
        consensus.nPQMinBlocksAfterMaturity = Consensus::Params::PQ_MIN_BLOCKS_AFTER_MATURITY;
        // BTCOIL-PQ-001 (v25.4.0): post-quantum activation, Phase A 2,016 blocks (about 8 days) later, and the
        // classical switch-off 13,440 blocks (about 8 weeks) after activation. The guard window starts at 164,280.
        consensus.PQHeight = 165000;
        consensus.PQPhaseAHeight = consensus.PQHeight + Consensus::Params::PQ_DEFAULT_PHASE_A_DELAY;
        consensus.PQECOffHeight = consensus.PQHeight + Consensus::Params::PQ_DEFAULT_EC_OFF_DELAY;

        /**
         * The message start string is designed to be unlikely to occur in normal data.
         * The characters are rarely used upper ASCII, not valid as UTF-8, and produce
         * a large 32-bit integer with any alignment.
         */
        pchMessageStart[0] = 0x2d;
        pchMessageStart[1] = 0x20;
        pchMessageStart[2] = 0x9c;
        pchMessageStart[3] = 0x36;
        nDefaultPort = 19712;
        nPruneAfterHeight = 100000;
        m_assumed_blockchain_size = 0;
        m_assumed_chain_state_size = 0;

        genesis = CreateGenesisBlock(1729360335, 45125248, 0x1d00ffff, 1, 50 * COIN);
        consensus.hashGenesisBlock = genesis.GetHash();
        assert(consensus.hashGenesisBlock == uint256S("0x00000000baccc78f2852f3943bb19ff89df6d374252e72f6b487e68c0d839d54"));
        assert(genesis.hashMerkleRoot == uint256S("0xb801b2e8168a92d6cc7739832ad7b95bfbfbea44b17789fc8a65f60759fcdfed"));

        vSeeds.emplace_back("node.petrobtc.org");
        vSeeds.emplace_back("node2.petrobtc.org");
        // Public full node verified on 2026-11-01; also usable as an A-record seed.
        vSeeds.emplace_back("stratum.shears.co.uk");
        vSeeds.emplace_back("btco-seed.rodb2008.com"); // rodb, DNS seed (github.com/Pan0ramix/btco-seeder)

        base58Prefixes[PUBKEY_ADDRESS] = std::vector<unsigned char>(1,26);
        base58Prefixes[SCRIPT_ADDRESS] = std::vector<unsigned char>(1,25);
        base58Prefixes[SECRET_KEY] =     std::vector<unsigned char>(1,153);
        base58Prefixes[EXT_PUBLIC_KEY] = {0x04, 0x88, 0xB2, 0x1E};
        base58Prefixes[EXT_SECRET_KEY] = {0x04, 0x88, 0xAD, 0xE4};

        bech32_hrp = "btco";
        mweb_hrp = "btcomweb";

        vFixedSeeds = std::vector<uint8_t>(std::begin(chainparams_seed_main), std::end(chainparams_seed_main));

        fDefaultConsistencyChecks = false;
        fRequireStandard = true;
        m_is_test_chain = false;
        m_is_mockable_chain = false;

        checkpointData = {
            {
                { 0, uint256S("0x00000000baccc78f2852f3943bb19ff89df6d374252e72f6b487e68c0d839d54")},
                { 1, uint256S("0x0000000087fac752558df4ea1f610da12333d2a5cc07c145ad1ca546a0e084ed")},
                { 16, uint256S("0x0000000040265ff43fe4ad4b64bd511e18e804e3b82cc854c9f2949a35ca2d4d")},
                { 101, uint256S("0x00000000000002b0c389b6265f0c7d915c9620fcb4c0283ae8c2de3fbd4355b1")},
                { 147, uint256S("0x000000000000039dc63ff3597a900b8aff2f8878b9258f6a13250116c6671c49")},
                { 1999, uint256S("0x0000000000000021017bcd7ff907af83d6426db557ac0f614a4588ea2f3e2643")},
                { 2000, uint256S("0x000000000000000a22d593f73bb24dee585ebfad4c9531b0c565da411c54a861")},
                { 3170, uint256S("0x00000000000000071a309ee60b4ecc607f199214bbb32f86c26f15ff9cce084a")},
                { 3541, uint256S("0x000000000000000c101df07f52b0f47cab15478911479081633d7cb4c7b50a2d")},
                { 3689, uint256S("0x000000000000001817097f68a623bb27c90ab6395a008125cda4a0a7ee3bc361")},
                { 3690, uint256S("0x0000000000000024cf45b402b4aa1a7bb977fbfa674065e80a68a168b700338a")}, // V2ForkHeight
            }
        };

        m_assumeutxo_data = MapAssumeutxo{
         // TODO to be specified in a future patch.
        };

        chainTxData = ChainTxData{
            // Data from RPC: getchaintxstats 3690
            .nTime    = 1731953524,
            .nTxCount = 4791,
            .dTxRate  = 0.00203054592,
        };
        // BTCOIL-PQ-001: no mined coin may be frozen by the classical switch-off while it is still immature.
        assert(consensus.IsPQScheduleSane(COINBASE_MATURITY));
    }
};

/**
 * Testnet (v3): public test network which is reset from time to time.
 */
class CTestNetParams : public CChainParams {
public:
    CTestNetParams() {
        strNetworkID = CBaseChainParams::TESTNET;
        consensus.signet_blocks = false;
        consensus.signet_challenge.clear();
        consensus.nSubsidyHalvingInterval = 185900;
        // As on mainnet, the soft forks inherited from Bitcoin are active from the
        // start. The heights of Bitcoin's testnet3 were left here before, which kept
        // SegWit off for the first 834624 blocks: blocks with a witness commitment
        // were rejected and MWEB, which builds on SegWit, could not work.
        consensus.BIP34Height = 1;
        consensus.BIP34Hash = uint256();
        consensus.BIP65Height = 1;
        consensus.BIP66Height = 1;
        consensus.CSVHeight = 1;
        consensus.SegwitHeight = 0;
        consensus.MinBIP9WarningHeight = 0;
        consensus.powLimit = uint256S("00000000ffffffffffffffffffffffffffffffffffffffffffffffffffffffff");
        // One-minute blocks, so that a rehearsal of every stage fits in a couple of hours. Mainnet's
        // 6-minute timing is not rehearsed, only its rules. Four blocks per interval, as before.
        consensus.nPowTargetTimespan = 4 * 60;
        consensus.nPowTargetSpacing = 60;
        consensus.fPowAllowMinDifficultyBlocks = true;
        consensus.fPowNoRetargeting = false;
        consensus.nRuleChangeActivationThreshold = 1512; // 75% for testchains
        consensus.nMinerConfirmationWindow = 4; // nPowTargetTimespan / nPowTargetSpacing
        // The V2 rules (LWMA, V2 signalling window) apply from genesis, with mainnet's V2 window.
        consensus.V2ForkHeight = 0;
        consensus.nRuleChangeActivationThresholdV2 = 1800;
        consensus.nMinerConfirmationWindowV2 = 2400;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].bit = 28;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nStartTime = Consensus::BIP9Deployment::NEVER_ACTIVE;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].min_activation_height = 0; // No activation delay

        // Deployment of Taproot (BIPs 340-342)
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].bit = 2;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nStartTime = Consensus::BIP9Deployment::ALWAYS_ACTIVE;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].min_activation_height = 0; // No activation delay

        consensus.nMinimumChainWork = uint256S("0x0000000000000000000000000000000000000000000000000000000000100010");
        consensus.defaultAssumeValid = uint256S("0x00000000f130184486dad044d14fff1d39665f09551dfafccd5a8f938c05df57"); 

        // Not mainnet's 0x0B0C: a pool that merge-mines BTCO mainnet can carry testnet in the same parent job.
        // Odd, so it never takes mainnet's slot in a merged-mining tree of any size.
        consensus.nAuxpowChainId = 0x0B0D;
        consensus.nAuxpowStartHeight = 0;
        consensus.fStrictChainId = true;
        consensus.nLegacyBlocksBefore = -1;
        // Testnet rehearses the mainnet hard fork: ASERT and MWEB activate together.
        // Height 110 is past coinbase maturity (100 blocks), so peg-ins work at once, and
        // below the LWMA window (116 blocks), so every block before it is at minimum
        // difficulty and the rehearsal needs very little hashrate to get there.
        consensus.nAsertHeight = 110;
        // The anchor (block 109) is at minimum difficulty. With a 2-minute half-life, merge-mining pools far
        // above it raise the difficulty one doubling per about 2 fast blocks, so it reaches their hashrate
        // within about 55 blocks (pow_tests/testnet_asert_ramp). A timestamp ASERT_MAX_FUTURE_BLOCK_TIME
        // ahead eases the next target by 2^7.5: acceptable on a private rehearsal network only.
        consensus.nAsertHalfLife = 2 * 60;
        consensus.MWEBHeight = 110;
        // BTCOIL-PQ-001 rehearsal (contrib/pq-testing/TESTNET-REHEARSAL.md). Fixed here, not by option: -pqheight
        // and the delays stay regtest-only. PQHeight 180 is past the difficulty ramp; the guard window
        // (PQHeight - 720, clipped to 1) covers the whole run-up. Phase A comes 10 blocks later. The switch-off
        // is the earliest IsPQScheduleSane allows with testnet's 5-block gap after maturity: the last classical
        // coinbase (block 189) matures at 289, and can be moved in blocks 289 to 294.
        consensus.nPQMinBlocksAfterMaturity = 5;
        consensus.PQHeight = 180;
        consensus.PQPhaseAHeight = 190;
        consensus.PQECOffHeight = 190 + COINBASE_MATURITY + 5;

        pchMessageStart[0] = 0x27;
        pchMessageStart[1] = 0x7b;
        pchMessageStart[2] = 0x18;
        pchMessageStart[3] = 0x26;
        nDefaultPort = 29712;
        nPruneAfterHeight = 1000;
        m_assumed_blockchain_size = 42;
        m_assumed_chain_state_size = 3;

        genesis = CreateGenesisBlock(1729360338, 1532203892, 0x1d00ffff, 1, 50 * COIN);
        consensus.hashGenesisBlock = genesis.GetHash();
        // calculate testnet genesis block
        //consensus.hashGenesisBlock = uint256S("0x00");
        if (true && (genesis.GetHash() != consensus.hashGenesisBlock)) {
		std::cout << std::string("Calculating testnet genesis block...\n");
            arith_uint256 hashTarget = arith_uint256().SetCompact(genesis.nBits);
            uint256 hash;
            genesis.nNonce = 0;
            while (UintToArith256(genesis.GetHash()) > hashTarget)
            {
                ++genesis.nNonce;
                if (genesis.nNonce == 0)
                {
                    ++genesis.nTime;
                }
            }
            std::cout << "Genesis block found!\n";
            std::cout << "nonce: " << genesis.nNonce << "\n";
            std::cout << "time: " << genesis.nTime << "\n";
            std::cout << "blockhash: " << genesis.GetHash().ToString().c_str() << "\n";
            std::cout << "merklehash: " << genesis.hashMerkleRoot.ToString().c_str() << "\n";
        }
        assert(consensus.hashGenesisBlock == uint256S("0x00000000f130184486dad044d14fff1d39665f09551dfafccd5a8f938c05df57"));
        assert(genesis.hashMerkleRoot == uint256S("0xb801b2e8168a92d6cc7739832ad7b95bfbfbea44b17789fc8a65f60759fcdfed"));

        vFixedSeeds.clear();
        vSeeds.clear();

        base58Prefixes[PUBKEY_ADDRESS] = std::vector<unsigned char>(1,51);
        base58Prefixes[SCRIPT_ADDRESS] = std::vector<unsigned char>(1,50);
        base58Prefixes[SECRET_KEY] =     std::vector<unsigned char>(1,178);
        base58Prefixes[EXT_PUBLIC_KEY] = {0x04, 0x35, 0x87, 0xCF};
        base58Prefixes[EXT_SECRET_KEY] = {0x04, 0x35, 0x83, 0x94};

        bech32_hrp = "tbtco";
        mweb_hrp = "tbtcomweb";


        fDefaultConsistencyChecks = false;
        fRequireStandard = false;
        m_is_test_chain = true;
        m_is_mockable_chain = false;

        checkpointData = {
            {
                {0, uint256S("00000000f130184486dad044d14fff1d39665f09551dfafccd5a8f938c05df57")},
            }
        };

        m_assumeutxo_data = MapAssumeutxo{
            // TODO to be specified in a future patch.
        };

        chainTxData = ChainTxData{
            // Data from RPC: getchaintxstats 4096 00000000f130184486dad044d14fff1d39665f09551dfafccd5a8f938c05df57
            .nTime    = 1729360338,
            .nTxCount = 0,
            .dTxRate  = 0,
        };
        // BTCOIL-PQ-001: no mined coin may be frozen by the classical switch-off while it is still immature.
        assert(consensus.IsPQScheduleSane(COINBASE_MATURITY));
    }
};

/**
 * Signet: test network with an additional consensus parameter (see BIP325).
 */
class SigNetParams : public CChainParams {
public:
    explicit SigNetParams(const SigNetOptions& options)
    {
        std::vector<uint8_t> bin;
        vSeeds.clear();

        if (!options.challenge) {
            bin = ParseHex("512103ad5e0edad18cb1f0fc0d28a3d4f1f3e445640337489abb10404f2d1e086be430210359ef5021964fe22d6f8e05b2463c9540ce96883fe3b278760f048f5189f2e6c452ae");

            // Hardcoded nodes can be removed once there are more DNS seeds

            consensus.nMinimumChainWork = uint256S("0x0000000000000000000000000000000000000000000000000000000000100010");
            consensus.defaultAssumeValid = uint256S("0x0000025b96e9bac3745aefdab1536efd54da85e65cd5b2df3ae3603baa4ec6c8"); 
            m_assumed_blockchain_size = 1;
            m_assumed_chain_state_size = 0;
            chainTxData = ChainTxData{
                // Data from RPC: getchaintxstats 4096 0000025b96e9bac3745aefdab1536efd54da85e65cd5b2df3ae3603baa4ec6c8
                .nTime    = 1729360343,
                .nTxCount = 0,
                .dTxRate  = 0,
            };
        } else {
            bin = *options.challenge;
            consensus.nMinimumChainWork = uint256{};
            consensus.defaultAssumeValid = uint256{};
            m_assumed_blockchain_size = 0;
            m_assumed_chain_state_size = 0;
            chainTxData = ChainTxData{
                0,
                0,
                0,
            };
            LogPrintf("Signet with challenge %s\n", HexStr(bin));
        }

        if (options.seeds) {
            vSeeds = *options.seeds;
        }

        strNetworkID = CBaseChainParams::SIGNET;
        consensus.signet_blocks = true;
        consensus.signet_challenge.assign(bin.begin(), bin.end());
        consensus.nAuxpowChainId = 0x0B0C;
        consensus.nAuxpowStartHeight = 0;
        consensus.fStrictChainId = true;
        consensus.nLegacyBlocksBefore = -1;
        consensus.nAsertHeight = Consensus::ASERT_DISABLED;
        consensus.nAsertHalfLife = Consensus::ASERT_HALF_LIFE;
        consensus.nSubsidyHalvingInterval = 185900;
        consensus.BIP34Height = 1;
        consensus.BIP34Hash = uint256{};
        consensus.BIP65Height = 1;
        consensus.BIP66Height = 1;
        consensus.CSVHeight = 1;
        consensus.SegwitHeight = 1;
        consensus.nPowTargetTimespan =  24 * 60;
        consensus.nPowTargetSpacing = 6 * 60;
        consensus.fPowAllowMinDifficultyBlocks = false;
        consensus.fPowNoRetargeting = false;
        consensus.nRuleChangeActivationThreshold = 4; // 90% of 4
        consensus.nMinerConfirmationWindow = 4; // nPowTargetTimespan / nPowTargetSpacing
        // The V2 rules (LWMA, V2 signalling window) apply from genesis, with mainnet's V2 window.
        consensus.V2ForkHeight = 0;
        consensus.nRuleChangeActivationThresholdV2 = 1800;
        consensus.nMinerConfirmationWindowV2 = 2400;
        consensus.MinBIP9WarningHeight = 0;
        consensus.powLimit = uint256S("00000377ae000000000000000000000000000000000000000000000000000000");
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].bit = 28;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nStartTime = Consensus::BIP9Deployment::NEVER_ACTIVE;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].min_activation_height = 0; // No activation delay

        // Activation of Taproot (BIPs 340-342)
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].bit = 2;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nStartTime = Consensus::BIP9Deployment::ALWAYS_ACTIVE;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].min_activation_height = 0; // No activation delay

        // message start is defined as the first 4 bytes of the sha256d of the block script
        HashWriter h{};
        h << consensus.signet_challenge;
        uint256 hash = h.GetHash();
        memcpy(pchMessageStart, hash.begin(), 4);

        nDefaultPort = 39712;
        nPruneAfterHeight = 1000;

        genesis = CreateGenesisBlock(1729360343, 5680563, 0x1e0377ae, 1, 50 * COIN);
        consensus.hashGenesisBlock = genesis.GetHash();
        // calculate signet genesis block
        //consensus.hashGenesisBlock = uint256S("0x00");
        if (true && (genesis.GetHash() != consensus.hashGenesisBlock)) {
		std::cout << std::string("Calculating signet block...\n");
            arith_uint256 hashTarget = arith_uint256().SetCompact(genesis.nBits);
            uint256 hash;
            genesis.nNonce = 0;
            while (UintToArith256(genesis.GetHash()) > hashTarget)
            {
                ++genesis.nNonce;
                if (genesis.nNonce == 0)
                {
                    ++genesis.nTime;
                }
            }
            std::cout << "Genesis block found!\n";
            std::cout << "nonce: " << genesis.nNonce << "\n";
            std::cout << "time: " << genesis.nTime << "\n";
            std::cout << "blockhash: " << genesis.GetHash().ToString().c_str() << "\n";
            std::cout << "merklehash: "  << genesis.hashMerkleRoot.ToString().c_str() << "\n";
        }
        assert(consensus.hashGenesisBlock == uint256S("0x0000025b96e9bac3745aefdab1536efd54da85e65cd5b2df3ae3603baa4ec6c8"));
        assert(genesis.hashMerkleRoot == uint256S("0xb801b2e8168a92d6cc7739832ad7b95bfbfbea44b17789fc8a65f60759fcdfed"));

        vFixedSeeds.clear();

        base58Prefixes[PUBKEY_ADDRESS] = std::vector<unsigned char>(1,51);
        base58Prefixes[SCRIPT_ADDRESS] = std::vector<unsigned char>(1,50);
        base58Prefixes[SECRET_KEY] =     std::vector<unsigned char>(1,178);
        base58Prefixes[EXT_PUBLIC_KEY] = {0x04, 0x35, 0x87, 0xCF};
        base58Prefixes[EXT_SECRET_KEY] = {0x04, 0x35, 0x83, 0x94};

        bech32_hrp = "tbtco";
        mweb_hrp = "sbtcomweb";

        fDefaultConsistencyChecks = false;
        fRequireStandard = true;
        m_is_test_chain = true;
        m_is_mockable_chain = false;
    }
};

/**
 * Regression test: intended for private networks only. Has minimal difficulty to ensure that
 * blocks can be found instantly.
 */
class CRegTestParams : public CChainParams
{
public:
    explicit CRegTestParams(const RegTestOptions& opts)
    {
        strNetworkID =  CBaseChainParams::REGTEST;
        consensus.signet_blocks = false;
        consensus.signet_challenge.clear();
        consensus.nSubsidyHalvingInterval = 150;
        // Regtest only: one frozen MWEB output ID so the freeze logic stays under test.
        // BitcoinOil freezes nothing on the other networks.
        consensus.frozen_mweb_output_ids = {uint256(ParseHex("2f3a08d9f5ef5f388386c11efe935394b14b524220cff4ec5c81942b82e694f7"))};
        consensus.BIP34Height = 1; // Always active unless overridden
        consensus.BIP34Hash = uint256();
        consensus.BIP65Height = 1;  // Always active unless overridden
        consensus.BIP66Height = 1;  // Always active unless overridden
        consensus.CSVHeight = 1;    // Always active unless overridden
        consensus.SegwitHeight = 0; // Always active unless overridden
        consensus.MinBIP9WarningHeight = 0;
        consensus.powLimit = uint256S("7fffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff");
        consensus.nPowTargetTimespan =  24 * 60;
        consensus.nPowTargetSpacing = 6 * 60;
        consensus.fPowAllowMinDifficultyBlocks = true;
        consensus.fPowNoRetargeting = true;
        consensus.nRuleChangeActivationThreshold = 108; // 75% for testchains
        consensus.nMinerConfirmationWindow = 144; // Faster than normal for regtest (144 instead of 2016)
        // The V2 rules apply from genesis, keeping regtest's short signalling window.
        consensus.V2ForkHeight = 0;
        consensus.nRuleChangeActivationThresholdV2 = 108;
        consensus.nMinerConfirmationWindowV2 = 144;

        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].bit = 28;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nStartTime = 0;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_TESTDUMMY].min_activation_height = 0; // No activation delay

        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].bit = 2;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nStartTime = Consensus::BIP9Deployment::ALWAYS_ACTIVE;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].nTimeout = Consensus::BIP9Deployment::NO_TIMEOUT;
        consensus.vDeployments[Consensus::DEPLOYMENT_TAPROOT].min_activation_height = 0; // No activation delay

        consensus.nMinimumChainWork = uint256{};
        consensus.defaultAssumeValid = uint256{};

        consensus.nAuxpowChainId = 0x0B0C;
        consensus.nAuxpowStartHeight = opts.auxpow_start_height.value_or(0);
        consensus.fStrictChainId = true;
        consensus.nLegacyBlocksBefore = -1;
        consensus.nAsertHeight = opts.asert_height.value_or(Consensus::ASERT_DISABLED);
        consensus.MWEBHeight = opts.mweb_height.value_or(std::numeric_limits<int>::max());
        if (opts.pq_height) {
            // Mainnet plan: Phase A about 8 days (2,016 blocks) and EC switch-off about 8 weeks (13,440 blocks, 6-minute blocks) after PQHeight.
            consensus.PQHeight = *opts.pq_height;
            consensus.PQPhaseAHeight = *opts.pq_height + opts.pq_phase_a_delay.value_or(Consensus::Params::PQ_DEFAULT_PHASE_A_DELAY);
            consensus.PQECOffHeight = *opts.pq_height + opts.pq_ec_off_delay.value_or(Consensus::Params::PQ_DEFAULT_EC_OFF_DELAY);
        }
        consensus.nAsertHalfLife = opts.asert_half_life.value_or(Consensus::ASERT_HALF_LIFE);

        pchMessageStart[0] = 0xfe;
        pchMessageStart[1] = 0xdc;
        pchMessageStart[2] = 0x9a;
        pchMessageStart[3] = 0xa7;
        nDefaultPort = 18444;
        nPruneAfterHeight = opts.fastprune ? 100 : 1000;
        m_assumed_blockchain_size = 0;
        m_assumed_chain_state_size = 0;

        for (const auto& [dep, height] : opts.activation_heights) {
            switch (dep) {
            case Consensus::BuriedDeployment::DEPLOYMENT_SEGWIT:
                consensus.SegwitHeight = int{height};
                break;
            case Consensus::BuriedDeployment::DEPLOYMENT_HEIGHTINCB:
                consensus.BIP34Height = int{height};
                break;
            case Consensus::BuriedDeployment::DEPLOYMENT_DERSIG:
                consensus.BIP66Height = int{height};
                break;
            case Consensus::BuriedDeployment::DEPLOYMENT_CLTV:
                consensus.BIP65Height = int{height};
                break;
            case Consensus::BuriedDeployment::DEPLOYMENT_CSV:
                consensus.CSVHeight = int{height};
                break;
            }
        }

        for (const auto& [deployment_pos, version_bits_params] : opts.version_bits_parameters) {
            consensus.vDeployments[deployment_pos].nStartTime = version_bits_params.start_time;
            consensus.vDeployments[deployment_pos].nTimeout = version_bits_params.timeout;
            consensus.vDeployments[deployment_pos].min_activation_height = version_bits_params.min_activation_height;
        }
        if (!consensus.IsPQScheduleSane(COINBASE_MATURITY)) {
            // BTCOIL-PQ-001: allowed on regtest so that tests run through the stages in a few blocks. Mainnet
            // and testnet refuse such a schedule.
            LogPrintf("Warning: this regtest post-quantum schedule (%d, %d, %d) would not be accepted on mainnet: the stages must be ordered, start at or after segwit, BIP65 (CHECKLOCKTIMEVERIFY) and CSV (or their opcodes do nothing in P2MR script leaves at first), and leave at least %d blocks between Phase A and the classical switch-off.\n",
                      consensus.PQHeight, consensus.PQPhaseAHeight, consensus.PQECOffHeight, COINBASE_MATURITY + consensus.nPQMinBlocksAfterMaturity);
        }

        genesis = CreateGenesisBlock(1729360338, 0, 0x207fffff, 1, 50 * COIN);
        consensus.hashGenesisBlock = genesis.GetHash();
        // calculate regression genesis block
        //consensus.hashGenesisBlock = uint256S("0x00");
        if (true && (genesis.GetHash() != consensus.hashGenesisBlock)) {
		std::cout << std::string("Calculating regression block...\n");
            arith_uint256 hashTarget = arith_uint256().SetCompact(genesis.nBits);
            uint256 hash;
            genesis.nNonce = 0;
            while (UintToArith256(genesis.GetHash()) > hashTarget)
            {
                ++genesis.nNonce;
                if (genesis.nNonce == 0)
                {
                    ++genesis.nTime;
                }
            }
            std::cout << "Genesis block found!\n";
            std::cout << "nonce: " << genesis.nNonce << "\n";
            std::cout << "time: " << genesis.nTime << "\n";
            std::cout << "blockhash: " << genesis.GetHash().ToString().c_str() << "\n";
            std::cout << "merklehash: "  << genesis.hashMerkleRoot.ToString().c_str() << "\n";
        }
        assert(consensus.hashGenesisBlock == uint256S("0x1d58cac6acc090fa7089c03657b2368f6eb16dfc588f577de01394ae9ce75ab3"));
        assert(genesis.hashMerkleRoot == uint256S("0xb801b2e8168a92d6cc7739832ad7b95bfbfbea44b17789fc8a65f60759fcdfed"));

        vFixedSeeds.clear(); //!< Regtest mode doesn't have any fixed seeds.
        vSeeds.clear();
        vSeeds.emplace_back("dummySeed.invalid.");

        fDefaultConsistencyChecks = true;
        fRequireStandard = true;
        m_is_test_chain = true;
        m_is_mockable_chain = true;

        checkpointData = {
            {
                {0, uint256S("1d58cac6acc090fa7089c03657b2368f6eb16dfc588f577de01394ae9ce75ab3")},
            }
        };

        // Deterministic TestChain100Setup fixture, extended to height 110.
        // Regtest only: no production snapshot trust is introduced.
        m_assumeutxo_data = MapAssumeutxo{
            {110, {AssumeutxoHash{uint256S("ba5d4bc634522f09f690e352ee3759c493b35aad047f0e8f6ac2f463434f4266")}, 111}},
        };

        chainTxData = ChainTxData{
            0,
            0,
            0
        };

        base58Prefixes[PUBKEY_ADDRESS] = std::vector<unsigned char>(1,51);
        base58Prefixes[SCRIPT_ADDRESS] = std::vector<unsigned char>(1,50);
        base58Prefixes[SECRET_KEY] =     std::vector<unsigned char>(1,178);
        base58Prefixes[EXT_PUBLIC_KEY] = {0x04, 0x35, 0x87, 0xCF};
        base58Prefixes[EXT_SECRET_KEY] = {0x04, 0x35, 0x83, 0x94};

        bech32_hrp = "rbtco";
        mweb_hrp = "rbtcomweb";
    }
};

std::unique_ptr<const CChainParams> CChainParams::SigNet(const SigNetOptions& options)
{
    return std::make_unique<const SigNetParams>(options);
}

std::unique_ptr<const CChainParams> CChainParams::RegTest(const RegTestOptions& options)
{
    return std::make_unique<const CRegTestParams>(options);
}

std::unique_ptr<const CChainParams> CChainParams::Main()
{
    return std::make_unique<const CMainParams>();
}

std::unique_ptr<const CChainParams> CChainParams::TestNet()
{
    return std::make_unique<const CTestNetParams>();
}
