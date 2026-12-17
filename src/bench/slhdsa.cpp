// Copyright (c) 2026 The BitcoinOil developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <bench/bench.h>
#include <consensus/amount.h>
#include <crypto/slhdsa.h>
#include <primitives/transaction.h>
#include <script/interpreter.h>
#include <script/script.h>
#include <script/script_error.h>
#include <uint256.h>

#include <cassert>
#include <vector>

// SLH-DSA-SHA2-128s (FIPS 205) and P2MR post-quantum spends.

namespace {

struct BenchKey {
    slhdsa::SecretKey sk;
    slhdsa::PublicKey pk;
    explicit BenchKey(unsigned char first)
    {
        std::vector<unsigned char> seed(3 * slhdsa::SEED_SIZE);
        for (size_t i = 0; i < seed.size(); ++i) seed[i] = static_cast<unsigned char>(first + i);
        const bool ok{slhdsa::KeyGen(Span{seed}.subspan(0, 16), Span{seed}.subspan(16, 16), Span{seed}.subspan(32, 16), sk, pk)};
        assert(ok);
    }
};

/** A single-input transaction spending a P2MR output through its post-quantum leaf (sibling: a second PQ leaf). */
struct P2MRSpend {
    CScript spk;
    CTxOut prevout;
    CMutableTransaction tx;
    PrecomputedTransactionData txdata;

    P2MRSpend()
    {
        const BenchKey key{0x30};
        const BenchKey other{0x70};
        auto leaf_of = [](const BenchKey& k) {
            std::vector<unsigned char> leaf{PQ_ALG_SLHDSA_SHA2_128S};
            leaf.insert(leaf.end(), k.pk.begin(), k.pk.end());
            return leaf;
        };
        const std::vector<unsigned char> leaf{leaf_of(key)};
        const uint256 hleaf{ComputeTapleafHash(P2MR_LEAF_PQ, leaf)};
        const uint256 hsib{ComputeTapleafHash(P2MR_LEAF_PQ, leaf_of(other))};
        const uint256 root{ComputeTapbranchHash(hleaf, hsib)};
        spk = CScript() << OP_2 << std::vector<unsigned char>(root.begin(), root.end());
        prevout = CTxOut{50 * COIN, spk};

        tx.nVersion = 2;
        tx.vin.emplace_back(COutPoint{uint256::ONE, 0});
        tx.vout.emplace_back(49 * COIN, spk);
        tx.vin[0].scriptWitness.stack = {std::vector<unsigned char>{0x00}};

        PrecomputedTransactionData pre;
        pre.Init(tx, {prevout});
        ScriptExecutionData execdata;
        execdata.m_annex_init = true;
        execdata.m_annex_present = false;
        execdata.m_tapleaf_hash_init = true;
        execdata.m_tapleaf_hash = hleaf;
        execdata.m_codeseparator_pos_init = true;
        execdata.m_codeseparator_pos = 0xFFFFFFFF;
        uint256 sighash;
        bool ok{SignatureHashSchnorr(sighash, execdata, tx, 0, SIGHASH_DEFAULT, SigVersion::P2MR_PQ, pre, MissingDataBehavior::FAIL)};
        assert(ok);
        std::vector<unsigned char> sig;
        ok = slhdsa::Sign(key.sk, sighash, sig);
        assert(ok);

        std::vector<unsigned char> control{static_cast<unsigned char>(P2MR_LEAF_PQ | 1)};
        control.insert(control.end(), hsib.begin(), hsib.end());
        tx.vin[0].scriptWitness.stack = {sig, leaf, control};
        txdata.Init(tx, {prevout});
    }

    void Verify() const
    {
        constexpr unsigned int flags{SCRIPT_VERIFY_P2SH | SCRIPT_VERIFY_WITNESS | SCRIPT_VERIFY_TAPROOT | SCRIPT_VERIFY_P2MR};
        ScriptError err;
        const bool ok{VerifyScript(CScript(), spk, &tx.vin[0].scriptWitness, flags,
                                   MutableTransactionSignatureChecker(&tx, 0, prevout.nValue, txdata, MissingDataBehavior::ASSERT_FAIL), &err)};
        assert(ok && err == SCRIPT_ERR_OK);
    }
};

} // namespace

static void SLHDSAKeyGen(benchmark::Bench& bench)
{
    unsigned char first{0};
    bench.run([&] { BenchKey key{first++}; });
}

static void SLHDSASign(benchmark::Bench& bench)
{
    const BenchKey key{0x00};
    uint256 msg{uint256::ONE};
    std::vector<unsigned char> sig;
    bench.run([&] {
        const bool ok{slhdsa::Sign(key.sk, msg, sig)};
        assert(ok);
        ++*msg.begin();
    });
}

static void SLHDSAVerify(benchmark::Bench& bench)
{
    const BenchKey key{0x00};
    const uint256 msg{uint256::ONE};
    std::vector<unsigned char> sig;
    const bool signed_ok{slhdsa::Sign(key.sk, msg, sig)};
    assert(signed_ok);
    bench.run([&] {
        const bool ok{slhdsa::Verify(key.pk, msg, sig)};
        assert(ok);
    });
}

/** One P2MR post-quantum input through VerifyScript (Merkle path, sighash, SLH-DSA verify). */
static void P2MRVerifyInput(benchmark::Bench& bench)
{
    const P2MRSpend spend;
    bench.run([&] { spend.Verify(); });
}

/** Script validation of a block full of P2MR post-quantum inputs, on one thread.
 *  A 7856-byte signature makes each input about 8,150 weight units, so 4,000,000 WU hold about 490 inputs.
 *  The same input is verified 490 times: VerifyScript does not use the signature cache, so the cost is the same as
 *  490 different inputs. UTXO lookups and block deserialisation are not included. */
static void P2MRVerifyBlock490(benchmark::Bench& bench)
{
    const P2MRSpend spend;
    bench.run([&] {
        for (int i = 0; i < 490; ++i) spend.Verify();
    });
}

BENCHMARK(SLHDSAKeyGen, benchmark::PriorityLevel::HIGH);
BENCHMARK(SLHDSASign, benchmark::PriorityLevel::HIGH);
BENCHMARK(SLHDSAVerify, benchmark::PriorityLevel::HIGH);
BENCHMARK(P2MRVerifyInput, benchmark::PriorityLevel::HIGH);
BENCHMARK(P2MRVerifyBlock490, benchmark::PriorityLevel::HIGH);
