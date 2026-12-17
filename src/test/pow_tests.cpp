// Copyright (c) 2015-2022 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <chain.h>
#include <chainparams.h>
#include <pow.h>
#include <rpc/auxpow_miner.h>
#include <test/asert_vectors.h>
#include <test/util/random.h>
#include <test/util/setup_common.h>

#include <boost/test/unit_test.hpp>

#include <algorithm>
#include <cmath>
#include <memory>
#include <vector>

BOOST_FIXTURE_TEST_SUITE(pow_tests, BasicTestingSetup)

/* Test calculation of next difficulty target with no constraints applying */
BOOST_AUTO_TEST_CASE(get_next_work)
{
    const auto chainParams = CreateChainParams(*m_node.args, CBaseChainParams::MAIN);
    auto consensus = chainParams->GetConsensus();
    consensus.nPowTargetTimespan = 14 * 24 * 60 * 60;
    consensus.nPowTargetSpacing = 10 * 60;
    int64_t nLastRetargetTime = 1261130161; // Block #30240
    CBlockIndex pindexLast;
    pindexLast.nHeight = 32255;
    pindexLast.nTime = 1262152739;  // Block #32255
    pindexLast.nBits = 0x1d00ffff;

    // Here (and below): expected_nbits is calculated in
    // CalculateNextWorkRequired(); redoing the calculation here would be just
    // reimplementing the same code that is written in pow.cpp. Rather than
    // copy that code, we just hardcode the expected result.
    unsigned int expected_nbits = 0x1d00d86aU;
    BOOST_CHECK_EQUAL(CalculateNextWorkRequired(&pindexLast, nLastRetargetTime, consensus), expected_nbits);
    BOOST_CHECK(PermittedDifficultyTransition(consensus, pindexLast.nHeight+1, pindexLast.nBits, expected_nbits));
}

/* Test the constraint on the upper bound for next work */
BOOST_AUTO_TEST_CASE(get_next_work_pow_limit)
{
    const auto chainParams = CreateChainParams(*m_node.args, CBaseChainParams::MAIN);
    auto consensus = chainParams->GetConsensus();
    consensus.nPowTargetTimespan = 14 * 24 * 60 * 60;
    consensus.nPowTargetSpacing = 10 * 60;
    int64_t nLastRetargetTime = 1231006505; // Block #0
    CBlockIndex pindexLast;
    pindexLast.nHeight = 2015;
    pindexLast.nTime = 1233061996;  // Block #2015
    pindexLast.nBits = 0x1d00ffff;
    unsigned int expected_nbits = 0x1d00ffffU;
    BOOST_CHECK_EQUAL(CalculateNextWorkRequired(&pindexLast, nLastRetargetTime, consensus), expected_nbits);
    BOOST_CHECK(PermittedDifficultyTransition(consensus, pindexLast.nHeight+1, pindexLast.nBits, expected_nbits));
}

/* Test the constraint on the lower bound for actual time taken */
BOOST_AUTO_TEST_CASE(get_next_work_lower_limit_actual)
{
    const auto chainParams = CreateChainParams(*m_node.args, CBaseChainParams::MAIN);
    auto consensus = chainParams->GetConsensus();
    consensus.nPowTargetTimespan = 14 * 24 * 60 * 60;
    consensus.nPowTargetSpacing = 10 * 60;
    int64_t nLastRetargetTime = 1279008237; // Block #66528
    CBlockIndex pindexLast;
    pindexLast.nHeight = 68543;
    pindexLast.nTime = 1279297671;  // Block #68543
    pindexLast.nBits = 0x1c05a3f4;
    unsigned int expected_nbits = 0x1c0168fdU;
    BOOST_CHECK_EQUAL(CalculateNextWorkRequired(&pindexLast, nLastRetargetTime, consensus), expected_nbits);
    BOOST_CHECK(PermittedDifficultyTransition(consensus, pindexLast.nHeight+1, pindexLast.nBits, expected_nbits));
    // Test that reducing nbits further would not be a PermittedDifficultyTransition.
    unsigned int invalid_nbits = expected_nbits-1;
    BOOST_CHECK(!PermittedDifficultyTransition(consensus, pindexLast.nHeight+1, pindexLast.nBits, invalid_nbits));
}

/* Test the constraint on the upper bound for actual time taken */
BOOST_AUTO_TEST_CASE(get_next_work_upper_limit_actual)
{
    const auto chainParams = CreateChainParams(*m_node.args, CBaseChainParams::MAIN);
    auto consensus = chainParams->GetConsensus();
    consensus.nPowTargetTimespan = 14 * 24 * 60 * 60;
    consensus.nPowTargetSpacing = 10 * 60;
    int64_t nLastRetargetTime = 1263163443; // NOTE: Not an actual block time
    CBlockIndex pindexLast;
    pindexLast.nHeight = 46367;
    pindexLast.nTime = 1269211443;  // Block #46367
    pindexLast.nBits = 0x1c387f6f;
    unsigned int expected_nbits = 0x1d00e1fdU;
    BOOST_CHECK_EQUAL(CalculateNextWorkRequired(&pindexLast, nLastRetargetTime, consensus), expected_nbits);
    BOOST_CHECK(PermittedDifficultyTransition(consensus, pindexLast.nHeight+1, pindexLast.nBits, expected_nbits));
    // Test that increasing nbits further would not be a PermittedDifficultyTransition.
    unsigned int invalid_nbits = expected_nbits+1;
    BOOST_CHECK(!PermittedDifficultyTransition(consensus, pindexLast.nHeight+1, pindexLast.nBits, invalid_nbits));
}

BOOST_AUTO_TEST_CASE(CheckProofOfWork_test_negative_target)
{
    const auto consensus = CreateChainParams(*m_node.args, CBaseChainParams::MAIN)->GetConsensus();
    uint256 hash;
    unsigned int nBits;
    nBits = UintToArith256(consensus.powLimit).GetCompact(true);
    hash.SetHex("0x1");
    BOOST_CHECK(!CheckProofOfWork(hash, nBits, consensus));
}

BOOST_AUTO_TEST_CASE(CheckProofOfWork_test_overflow_target)
{
    const auto consensus = CreateChainParams(*m_node.args, CBaseChainParams::MAIN)->GetConsensus();
    uint256 hash;
    unsigned int nBits{~0x00800000U};
    hash.SetHex("0x1");
    BOOST_CHECK(!CheckProofOfWork(hash, nBits, consensus));
}

BOOST_AUTO_TEST_CASE(CheckProofOfWork_test_too_easy_target)
{
    const auto consensus = CreateChainParams(*m_node.args, CBaseChainParams::MAIN)->GetConsensus();
    uint256 hash;
    unsigned int nBits;
    arith_uint256 nBits_arith = UintToArith256(consensus.powLimit);
    nBits_arith *= 2;
    nBits = nBits_arith.GetCompact();
    hash.SetHex("0x1");
    BOOST_CHECK(!CheckProofOfWork(hash, nBits, consensus));
}

BOOST_AUTO_TEST_CASE(CheckProofOfWork_test_biger_hash_than_target)
{
    const auto consensus = CreateChainParams(*m_node.args, CBaseChainParams::MAIN)->GetConsensus();
    uint256 hash;
    unsigned int nBits;
    arith_uint256 hash_arith = UintToArith256(consensus.powLimit);
    nBits = hash_arith.GetCompact();
    hash_arith *= 2; // hash > nBits
    hash = ArithToUint256(hash_arith);
    BOOST_CHECK(!CheckProofOfWork(hash, nBits, consensus));
}

BOOST_AUTO_TEST_CASE(CheckProofOfWork_test_zero_target)
{
    const auto consensus = CreateChainParams(*m_node.args, CBaseChainParams::MAIN)->GetConsensus();
    uint256 hash;
    unsigned int nBits;
    arith_uint256 hash_arith{0};
    nBits = hash_arith.GetCompact();
    hash = ArithToUint256(hash_arith);
    BOOST_CHECK(!CheckProofOfWork(hash, nBits, consensus));
}

BOOST_AUTO_TEST_CASE(GetBlockProofEquivalentTime_test)
{
    const auto chainParams = CreateChainParams(*m_node.args, CBaseChainParams::MAIN);
    std::vector<CBlockIndex> blocks(10000);
    for (int i = 0; i < 10000; i++) {
        blocks[i].pprev = i ? &blocks[i - 1] : nullptr;
        blocks[i].nHeight = i;
        blocks[i].nTime = 1269211443 + i * chainParams->GetConsensus().nPowTargetSpacing;
        blocks[i].nBits = 0x207fffff; /* target 0x7fffff000... */
        blocks[i].nChainWork = i ? blocks[i - 1].nChainWork + GetBlockProof(blocks[i - 1]) : arith_uint256(0);
    }

    for (int j = 0; j < 1000; j++) {
        CBlockIndex *p1 = &blocks[InsecureRandRange(10000)];
        CBlockIndex *p2 = &blocks[InsecureRandRange(10000)];
        CBlockIndex *p3 = &blocks[InsecureRandRange(10000)];

        int64_t tdiff = GetBlockProofEquivalentTime(*p1, *p2, *p3, chainParams->GetConsensus());
        BOOST_CHECK_EQUAL(tdiff, p1->GetBlockTime() - p2->GetBlockTime());
    }
}

void sanity_check_chainparams(const ArgsManager& args, std::string chainName)
{
    const auto chainParams = CreateChainParams(args, chainName);
    const auto consensus = chainParams->GetConsensus();

    // hash genesis is correct
    BOOST_CHECK_EQUAL(consensus.hashGenesisBlock, chainParams->GenesisBlock().GetHash());

    // target timespan is an even multiple of spacing
    BOOST_CHECK_EQUAL(consensus.nPowTargetTimespan % consensus.nPowTargetSpacing, 0);

    // genesis nBits is positive, doesn't overflow and is lower than powLimit
    arith_uint256 pow_compact;
    bool neg, over;
    pow_compact.SetCompact(chainParams->GenesisBlock().nBits, &neg, &over);
    BOOST_CHECK(!neg && pow_compact != 0);
    BOOST_CHECK(!over);
    BOOST_CHECK(UintToArith256(consensus.powLimit) >= pow_compact);

    // check max target * 4*nPowTargetTimespan doesn't overflow -- see pow.cpp:CalculateNextWorkRequired()
    if (!consensus.fPowNoRetargeting) {
        arith_uint256 targ_max("0xFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFFF");
        targ_max /= consensus.nPowTargetTimespan*4;
        BOOST_CHECK(UintToArith256(consensus.powLimit) < targ_max);
    }
}

/** A chain of block indexes with chosen times, for ASERT tests. */
struct AsertChain {
    std::vector<std::unique_ptr<CBlockIndex>> blocks;

    CBlockIndex* Add(int64_t time, uint32_t bits, CBlockIndex* prev = nullptr)
    {
        if (!prev && !blocks.empty()) prev = blocks.back().get();
        auto index = std::make_unique<CBlockIndex>();
        index->pprev = prev;
        index->nHeight = prev ? prev->nHeight + 1 : 0;
        index->nTime = time;
        index->nBits = bits;
        index->BuildSkip();
        blocks.push_back(std::move(index));
        return blocks.back().get();
    }
};

BOOST_AUTO_TEST_CASE(asert_official_vectors)
{
    arith_uint256 pow_limit;
    pow_limit.SetCompact(0x1d00ffff);
    size_t rows{0};
    for (const AsertVector& v : ASERT_VECTORS) {
        arith_uint256 anchor;
        anchor.SetCompact(v.anchor_bits);
        const uint32_t got{CalculateASERT(anchor, 600, v.time_diff, v.height_diff, pow_limit, 2 * 24 * 60 * 60).GetCompact()};
        BOOST_REQUIRE_MESSAGE(got == v.expected_bits, strprintf("row %u: got %08x, expected %08x", rows, got, v.expected_bits));
        ++rows;
    }
    BOOST_CHECK_EQUAL(rows, 14000U);
}

BOOST_AUTO_TEST_CASE(asert_schedule_and_bounds)
{
    const auto chainParams = CreateChainParams(*m_node.args, CBaseChainParams::MAIN);
    const auto& consensus = chainParams->GetConsensus();
    // Mainnet: ASERT and MWEB share one fixed height.
    BOOST_CHECK_EQUAL(consensus.nAsertHeight, 157500);
    BOOST_CHECK_EQUAL(consensus.MWEBHeight, 157500);
    BOOST_CHECK(!consensus.IsAsertEnabled(157499));
    BOOST_CHECK(consensus.IsAsertEnabled(157500));

    const arith_uint256 pow_limit{UintToArith256(consensus.powLimit)};
    const int64_t T{consensus.nPowTargetSpacing};
    const int64_t half_life{3600};
    arith_uint256 anchor;
    anchor.SetCompact(0x1802aee8);

    // On schedule: unchanged. One half-life late or early: double or half.
    BOOST_CHECK(CalculateASERT(anchor, T, T, 0, pow_limit, half_life) == anchor);
    BOOST_CHECK(CalculateASERT(anchor, T, 100 * T, 99, pow_limit, half_life) == anchor);
    BOOST_CHECK(CalculateASERT(anchor, T, T + half_life, 0, pow_limit, half_life) == anchor * 2);
    BOOST_CHECK(CalculateASERT(anchor, T, T - half_life, 0, pow_limit, half_life) == anchor / 2);

    // Later time never gives a harder target.
    arith_uint256 previous{CalculateASERT(anchor, T, -5000, 10, pow_limit, half_life)};
    for (int64_t t = -4990; t < 20000; t += 37) {
        const arith_uint256 next{CalculateASERT(anchor, T, t, 10, pow_limit, half_life)};
        BOOST_REQUIRE(next >= previous);
        previous = next;
    }

    // Clamped at both ends instead of overflowing.
    BOOST_CHECK(CalculateASERT(anchor, T, int64_t{4000000000}, 0, pow_limit, half_life) == pow_limit);
    BOOST_CHECK(CalculateASERT(anchor, T, -int64_t{4000000000}, 0, pow_limit, half_life) == arith_uint256{1});

    // Regtest's limit has only one leading zero bit.
    const auto regtest = CreateChainParams(*m_node.args, CBaseChainParams::REGTEST);
    const arith_uint256 regtest_limit{UintToArith256(regtest->GetConsensus().powLimit)};
    BOOST_CHECK(CalculateASERT(regtest_limit, T, T, 0, regtest_limit, half_life).GetCompact() == regtest_limit.GetCompact());
    BOOST_CHECK(CalculateASERT(regtest_limit, T, T + half_life, 0, regtest_limit, half_life).GetCompact() == regtest_limit.GetCompact());
    BOOST_CHECK(CalculateASERT(regtest_limit, T, T - half_life, 0, regtest_limit, half_life).GetCompact() == arith_uint256{regtest_limit / 2}.GetCompact());
}

BOOST_AUTO_TEST_CASE(asert_activation_and_anchor)
{
    const auto chainParams = CreateChainParams(*m_node.args, CBaseChainParams::MAIN);
    auto consensus = chainParams->GetConsensus();
    const int64_t T{consensus.nPowTargetSpacing};
    const uint32_t bits{0x1802aee8};
    consensus.nAsertHeight = 200;
    consensus.V2ForkHeight = 0; // LWMA from the start, as after block 3690 on mainnet
    consensus.nAsertHalfLife = 3600;

    AsertChain chain;
    int64_t time{1700000000};
    for (int h = 0; h < 199; ++h) chain.Add(time += T, bits);
    // Height 198 is the tip; the block at 199 still follows LWMA.
    CBlockHeader header;
    BOOST_CHECK_EQUAL(GetNextWorkRequired(chain.blocks.back().get(), &header, consensus),
                      LwmaCalculateNextWorkRequired(chain.blocks.back().get(), consensus));

    // Anchor at height 199, mined on schedule: block 200 keeps its target.
    CBlockIndex* anchor{chain.Add(time += T, bits)};
    BOOST_CHECK_EQUAL(anchor->nHeight, 199);
    BOOST_CHECK_EQUAL(GetNextWorkRequired(anchor, &header, consensus), bits);
    BOOST_CHECK(PermittedDifficultyTransition(consensus, 200, bits, 0x1d00ffff));
    BOOST_CHECK(!PermittedDifficultyTransition(consensus, 199, bits, 0x1d00ffff));

    // Fast blocks raise the difficulty, a long gap lowers it again, and the
    // result depends only on total time and height, not on the path.
    CBlockIndex* fork_point{anchor};
    arith_uint256 anchor_target, target;
    anchor_target.SetCompact(bits);
    for (int i = 0; i < 20; ++i) chain.Add(time += 10, bits);
    target.SetCompact(GetNextWorkRequired(chain.blocks.back().get(), &header, consensus));
    BOOST_CHECK(target < anchor_target / 2);
    CBlockIndex* slow{chain.Add(time += 20 * (T - 10) + T, bits)};
    BOOST_CHECK_EQUAL(GetNextWorkRequired(slow, &header, consensus), bits);

    // Another branch from the anchor has its own history but the same anchor.
    CBlockIndex* branch{chain.Add(fork_point->GetBlockTime() + T + 3600, bits, fork_point)};
    target.SetCompact(GetNextWorkRequired(branch, &header, consensus));
    BOOST_CHECK(target == anchor_target * 2);
    // The first branch is unaffected.
    BOOST_CHECK_EQUAL(GetNextWorkRequired(slow, &header, consensus), bits);

    // A timestamp before the previous block is handled.
    CBlockIndex* backwards{chain.Add(branch->GetBlockTime() - 600, bits, branch)};
    target.SetCompact(GetNextWorkRequired(backwards, &header, consensus));
    BOOST_CHECK(target < anchor_target * 2 && target > anchor_target);

    // With no-retargeting set, as on regtest, ASERT still applies once enabled.
    consensus.fPowNoRetargeting = true;
    BOOST_CHECK(GetNextWorkRequired(branch, &header, consensus) != bits);
    consensus.nAsertHeight = Consensus::ASERT_DISABLED;
    BOOST_CHECK_EQUAL(GetNextWorkRequired(branch, &header, consensus), bits);
}

/** Testnet rehearsal: blocks 1 to 109 at minimum difficulty, then merge-mining pools with 2^log2_hashrate times
 *  the hashrate that finds a minimum-difficulty block every 60 s. Each block takes its expected solve time, at
 *  least 1 s (pool latency). Returns the block intervals by height and the time of each block. */
static void SimulateTestnetRamp(const Consensus::Params& consensus, int log2_hashrate, int last_height,
                                std::vector<int64_t>& interval, std::vector<int64_t>& time)
{
    const arith_uint256 pow_limit{UintToArith256(consensus.powLimit)};
    const uint32_t limit_bits{pow_limit.GetCompact()};
    AsertChain chain;
    int64_t t{1765000000};
    interval.assign(last_height + 1, 0);
    time.assign(last_height + 1, 0);
    chain.Add(t, limit_bits); // genesis
    time[0] = t;
    CBlockHeader header;
    for (int h = 1; h <= last_height; ++h) {
        const CBlockIndex* tip{chain.blocks.back().get()};
        header.nTime = tip->GetBlockTime() + 1;
        const uint32_t bits{GetNextWorkRequired(tip, &header, consensus)};
        arith_uint256 target;
        target.SetCompact(bits);
        const double difficulty{pow_limit.getdouble() / target.getdouble()};
        const double solve{consensus.nPowTargetSpacing * difficulty / std::ldexp(1.0, log2_hashrate)};
        interval[h] = std::max<int64_t>(1, std::llround(solve));
        t += interval[h];
        time[h] = t;
        chain.Add(t, bits);
    }
}

BOOST_AUTO_TEST_CASE(testnet_asert_ramp)
{
    const auto chainParams = CreateChainParams(*m_node.args, CBaseChainParams::TESTNET);
    const Consensus::Params& consensus{chainParams->GetConsensus()};
    BOOST_CHECK_EQUAL(consensus.nPowTargetSpacing, 60);
    BOOST_CHECK_EQUAL(consensus.nAsertHalfLife, 120);
    BOOST_CHECK_EQUAL(consensus.nAsertHeight, 110);
    const int last{consensus.PQECOffHeight};
    for (const int log2_hashrate : {20, 24, 26, 30}) {
        std::vector<int64_t> interval, time;
        SimulateTestnetRamp(consensus, log2_hashrate, last, interval, time);
        // Settled: from this height on, every interval is within 45 to 75 s.
        int settled{last + 1};
        for (int h = last; h > consensus.nAsertHeight; --h) {
            if (interval[h] < 45 || interval[h] > 75) break;
            settled = h;
        }
        BOOST_TEST_MESSAGE(strprintf("testnet ramp 2^%d: settled at height %d (%d s after block 109); block 180 at +%d min, 190 at +%d min, %d at +%d min after block 109; interval at 180: %d s",
                                     log2_hashrate, settled, time[settled] - time[109],
                                     (time[180] - time[109]) / 60, (time[190] - time[109]) / 60, last, (time[last] - time[109]) / 60, interval[180]));
        // Settled before PQHeight even at 2^30 (about 75 PH/s); at 2^26 (about 5 PH/s) with 15 blocks to spare.
        BOOST_CHECK_LT(settled, log2_hashrate <= 26 ? consensus.PQHeight - 10 : consensus.PQHeight);
        BOOST_CHECK_GE(interval[consensus.PQHeight], 45);
        BOOST_CHECK_LE(interval[consensus.PQHeight], 75);
    }
}

/** Testnet after a drop in hashrate. The classical testnet rule (a block more than two intervals late may have the
 *  minimum difficulty) is not part of ASERT: the target of the next block follows from the tip alone, whatever
 *  the time of the new block. So the first block after the drop keeps its difficulty for as long as it takes to
 *  find; every 2 minutes it took double the target of the block after it. */
BOOST_AUTO_TEST_CASE(testnet_asert_after_hashrate_drop)
{
    const auto chainParams = CreateChainParams(*m_node.args, CBaseChainParams::TESTNET);
    const Consensus::Params& consensus{chainParams->GetConsensus()};
    BOOST_CHECK(consensus.fPowAllowMinDifficultyBlocks);
    const arith_uint256 pow_limit{UintToArith256(consensus.powLimit)};
    const uint32_t limit_bits{pow_limit.GetCompact()};
    const int64_t T{consensus.nPowTargetSpacing};

    // Blocks 0 to 109 at minimum difficulty, then 2^24 times the minimum hashrate until the difficulty has settled.
    AsertChain chain;
    int64_t t{1765000000};
    chain.Add(t, limit_bits);
    CBlockHeader header;
    for (int h = 1; h <= 200; ++h) {
        const CBlockIndex* tip{chain.blocks.back().get()};
        header.nTime = tip->GetBlockTime() + 1;
        const uint32_t bits{GetNextWorkRequired(tip, &header, consensus)};
        arith_uint256 target;
        target.SetCompact(bits);
        const double solve{T * (pow_limit.getdouble() / target.getdouble()) / std::ldexp(1.0, 24)};
        chain.Add(t += std::max<int64_t>(1, std::llround(solve)), bits);
    }
    const CBlockIndex* tip{chain.blocks.back().get()};
    arith_uint256 settled;
    settled.SetCompact(GetNextWorkRequired(tip, &header, consensus));
    BOOST_CHECK(settled < (pow_limit >> 20));

    // No minimum-difficulty block, however late the new block is.
    for (const int64_t late : {T, 2 * T + 1, 20 * T, 24 * 60 * T}) {
        header.nTime = tip->GetBlockTime() + late;
        BOOST_CHECK_EQUAL(GetNextWorkRequired(tip, &header, consensus), settled.GetCompact());
        BOOST_CHECK_EQUAL(GetNextWorkRequired(tip, &header, consensus), GetNextASERTWorkRequired(tip, consensus));
    }

    // The block after a late one: one doubling of the target per half-life (2 minutes) of delay.
    const auto after_delay = [&](int64_t delay) {
        CBlockIndex late;
        late.pprev = const_cast<CBlockIndex*>(tip);
        late.nHeight = tip->nHeight + 1;
        late.nTime = tip->GetBlockTime() + delay;
        late.nBits = settled.GetCompact();
        late.BuildSkip();
        arith_uint256 target;
        target.SetCompact(GetNextWorkRequired(&late, &header, consensus));
        return target;
    };
    const arith_uint256 on_time{after_delay(T)};
    // 10 minutes late: 5 doublings. 20 minutes late: 10 doublings.
    BOOST_CHECK(after_delay(T + 600) > on_time * 31 && after_delay(T + 600) < on_time * 33);
    BOOST_CHECK(after_delay(T + 1200) > on_time * 1023 && after_delay(T + 1200) < on_time * 1025);
    // Two hours late: back at the minimum difficulty.
    BOOST_CHECK_EQUAL(after_delay(T + 7200).GetCompact(), limit_bits);
    // Work of the age that the merge-mining RPCs allow at most (one half-life here) costs one doubling;
    // 20 minutes, as on mainnet, would cost ten.
    BOOST_CHECK_EQUAL(AuxWorkMaxAge(consensus, tip->nHeight + 1), consensus.nAsertHalfLife);
}

/** The age after which createauxblock and getauxblock renew their work. */
BOOST_AUTO_TEST_CASE(aux_work_max_age)
{
    // Mainnet: 20 minutes before and after ASERT (half-life 2 hours).
    const auto main = CreateChainParams(*m_node.args, CBaseChainParams::MAIN);
    BOOST_CHECK_EQUAL(AuxWorkMaxAge(main->GetConsensus(), main->GetConsensus().nAsertHeight - 1), 20 * 60);
    BOOST_CHECK_EQUAL(AuxWorkMaxAge(main->GetConsensus(), main->GetConsensus().nAsertHeight), 20 * 60);
    BOOST_CHECK_EQUAL(AuxWorkMaxAge(main->GetConsensus(), 10000000), 20 * 60);

    // Testnet: one half-life (2 minutes) from ASERT on.
    const auto test = CreateChainParams(*m_node.args, CBaseChainParams::TESTNET);
    BOOST_CHECK_EQUAL(AuxWorkMaxAge(test->GetConsensus(), 109), 20 * 60);
    BOOST_CHECK_EQUAL(AuxWorkMaxAge(test->GetConsensus(), 110), 2 * 60);

    // Never more than 20 minutes, never less than the block interval.
    Consensus::Params params{main->GetConsensus()};
    params.nAsertHeight = 1;
    params.nPowTargetSpacing = 360;
    for (const auto& [half_life, expected] : {std::pair{1, 360}, std::pair{360, 360}, std::pair{361, 361}, std::pair{1199, 1199},
                                              std::pair{1200, 1200}, std::pair{7200, 1200}, std::pair{172800, 1200}}) {
        params.nAsertHalfLife = half_life;
        BOOST_CHECK_EQUAL(AuxWorkMaxAge(params, 1), expected);
    }
    params.nPowTargetSpacing = 3600; // a block interval above 20 minutes does not raise the limit
    params.nAsertHalfLife = 60;
    BOOST_CHECK_EQUAL(AuxWorkMaxAge(params, 1), 20 * 60);
}

BOOST_AUTO_TEST_CASE(ChainParams_MAIN_sanity)
{
    sanity_check_chainparams(*m_node.args, CBaseChainParams::MAIN);
}

BOOST_AUTO_TEST_CASE(ChainParams_REGTEST_sanity)
{
    sanity_check_chainparams(*m_node.args, CBaseChainParams::REGTEST);
}

BOOST_AUTO_TEST_CASE(ChainParams_TESTNET_sanity)
{
    sanity_check_chainparams(*m_node.args, CBaseChainParams::TESTNET);
}

BOOST_AUTO_TEST_CASE(ChainParams_SIGNET_sanity)
{
    sanity_check_chainparams(*m_node.args, CBaseChainParams::SIGNET);
}

BOOST_AUTO_TEST_SUITE_END()
