// Copyright (c) 2026 The BitcoinOil developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
// BTCOIL-PQ-001 W3: the three height-activated stages on a regtest chain.
//   PQHeight       = 102  P2MR + SLH-DSA leaf validated, MWEB paused
//   PQPhaseAHeight = 104  new outputs must be P2MR
//   PQECOffHeight  = 106  secp256k1 signatures are invalid

#include <consensus/amount.h>
#include <crypto/slhdsa.h>
#include <key.h>
#include <primitives/transaction.h>
#include <script/interpreter.h>
#include <script/script.h>
#include <test/util/setup_common.h>
#include <validation.h>

#include <boost/test/unit_test.hpp>

namespace {

struct PQChainSetup : public TestChain100Setup {
    PQChainSetup() : TestChain100Setup(CBaseChainParams::REGTEST, {"-pqheight=102", "-pqphaseadelay=2", "-pqecoffdelay=4"}) {}

    slhdsa::SecretKey sk;
    slhdsa::PublicKey pk;
    std::vector<unsigned char> leaf;
    uint256 hleaf, hsib;
    CScript p2mr;
    CScript p2pk;

    void InitKeys()
    {
        std::vector<unsigned char> seed(48, 0x5a);
        BOOST_REQUIRE(slhdsa::KeyGen(Span{seed}.subspan(0, 16), Span{seed}.subspan(16, 16), Span{seed}.subspan(32, 16), sk, pk));
        leaf = {PQ_ALG_SLHDSA_SHA2_128S};
        leaf.insert(leaf.end(), pk.begin(), pk.end());
        hleaf = ComputeTapleafHash(P2MR_LEAF_PQ, leaf);
        // Second leaf: an unspendable tapscript (OP_RETURN) so the tree has depth 1.
        hsib = ComputeTapleafHash(TAPROOT_LEAF_TAPSCRIPT, std::vector<unsigned char>{OP_RETURN});
        const uint256 root = ComputeTapbranchHash(hleaf, hsib);
        p2mr = CScript() << OP_2 << std::vector<unsigned char>(root.begin(), root.end());
        p2pk = CScript() << ToByteVector(coinbaseKey.GetPubKey()) << OP_CHECKSIG;
    }

    int Height() { return WITH_LOCK(::cs_main, return m_node.chainman->ActiveChain().Height()); }

    /** Spend a P2PK output (the test coinbases) with an ECDSA signature. */
    CMutableTransaction SpendP2PK(const COutPoint& out, CAmount value, const CScript& dest)
    {
        CMutableTransaction tx;
        tx.nVersion = 2;
        tx.vin.emplace_back(out);
        tx.vout.emplace_back(value - 10000, dest);
        const uint256 hash = SignatureHash(p2pk, tx, 0, SIGHASH_ALL, value, SigVersion::BASE);
        std::vector<unsigned char> sig;
        BOOST_REQUIRE(coinbaseKey.Sign(hash, sig));
        sig.push_back(SIGHASH_ALL);
        tx.vin[0].scriptSig << sig;
        return tx;
    }

    /** Spend a P2MR output through the SLH-DSA leaf. */
    CMutableTransaction SpendP2MR(const COutPoint& out, CAmount value, const CScript& dest, bool corrupt = false)
    {
        CMutableTransaction tx;
        tx.nVersion = 2;
        tx.vin.emplace_back(out);
        tx.vout.emplace_back(value - 10000, dest);
        tx.vin[0].scriptWitness.stack = {std::vector<unsigned char>{0x00}};
        PrecomputedTransactionData txdata;
        txdata.Init(tx, {CTxOut{value, p2mr}});
        ScriptExecutionData execdata;
        execdata.m_annex_init = true;
        execdata.m_annex_present = false;
        execdata.m_tapleaf_hash_init = true;
        execdata.m_tapleaf_hash = hleaf;
        execdata.m_codeseparator_pos_init = true;
        execdata.m_codeseparator_pos = 0xFFFFFFFF;
        uint256 sighash;
        BOOST_REQUIRE(SignatureHashSchnorr(sighash, execdata, tx, 0, SIGHASH_DEFAULT, SigVersion::P2MR_PQ, txdata, MissingDataBehavior::FAIL));
        std::vector<unsigned char> sig;
        BOOST_REQUIRE(slhdsa::Sign(sk, sighash, sig));
        if (corrupt) sig[100] ^= 1;
        std::vector<unsigned char> control{static_cast<unsigned char>(P2MR_LEAF_PQ | 1)};
        control.insert(control.end(), hsib.begin(), hsib.end());
        tx.vin[0].scriptWitness.stack = {sig, leaf, control};
        return tx;
    }

    /** Try to connect a block with the given transactions; returns true if the tip advanced. */
    bool Mine(const std::vector<CMutableTransaction>& txns, const CScript& coinbase_script)
    {
        const int before = Height();
        CreateAndProcessBlock(txns, coinbase_script);
        return Height() == before + 1;
    }

    std::string MempoolReject(const CMutableTransaction& tx)
    {
        LOCK(::cs_main);
        const MempoolAcceptResult res = m_node.chainman->ProcessTransaction(MakeTransactionRef(tx));
        return res.m_result_type == MempoolAcceptResult::ResultType::VALID ? "" : res.m_state.GetRejectReason();
    }
};

} // namespace

BOOST_AUTO_TEST_SUITE(validation_pq_tests)

BOOST_FIXTURE_TEST_CASE(pq_stages, PQChainSetup)
{
    InitKeys();
    const Consensus::Params& params = m_node.chainman->GetParams().GetConsensus();
    BOOST_CHECK_EQUAL(params.PQHeight, 102);
    BOOST_CHECK_EQUAL(params.PQPhaseAHeight, 104);
    BOOST_CHECK_EQUAL(params.PQECOffHeight, 106);
    BOOST_REQUIRE_EQUAL(Height(), 100);

    auto cb = [&](int i) { return COutPoint{m_coinbase_txns[i]->GetHash(), 0}; };
    auto cbv = [&](int i) { return m_coinbase_txns[i]->vout[0].nValue; };

    // --- Before activation (next block 101): paying to witness v2 is not relayed.
    const CMutableTransaction to_p2mr_0 = SpendP2PK(cb(0), cbv(0), p2mr);
    BOOST_CHECK_EQUAL(MempoolReject(to_p2mr_0), "p2mr-not-active");
    BOOST_REQUIRE(Mine({}, p2pk)); // 101

    // --- PQHeight = 102: P2MR outputs are relayed and mined.
    BOOST_CHECK_EQUAL(MempoolReject(to_p2mr_0), "");
    BOOST_REQUIRE(Mine({to_p2mr_0}, p2pk)); // 102
    const COutPoint p2mr_out_0{to_p2mr_0.GetHash(), 0};
    const CAmount p2mr_val_0 = to_p2mr_0.vout[0].nValue;

    // 103: a bad SLH-DSA signature makes the block invalid; a good one is accepted.
    BOOST_CHECK(!Mine({SpendP2MR(p2mr_out_0, p2mr_val_0, p2mr, /*corrupt=*/true)}, p2pk));
    const CMutableTransaction pq_spend = SpendP2MR(p2mr_out_0, p2mr_val_0, p2mr);
    // Also create an output that needs no signature at all (allowed before Phase A).
    const CMutableTransaction to_true = SpendP2PK(cb(2), cbv(2), CScript() << OP_TRUE);
    BOOST_REQUIRE(Mine({pq_spend, to_true}, p2pk)); // 103
    const COutPoint p2mr_out_1{pq_spend.GetHash(), 0};
    const CAmount p2mr_val_1 = pq_spend.vout[0].nValue;

    // --- Phase A = 104: every new output must be P2MR.
    // Mempool applies the next block's rule.
    const CMutableTransaction to_p2pk = SpendP2PK(cb(1), cbv(1), p2pk);
    BOOST_CHECK_EQUAL(MempoolReject(to_p2pk), "pq-output-not-p2mr");
    // A coinbase paying to a legacy script cannot even be templated.
    BOOST_CHECK_THROW(CreateAndProcessBlock({}, p2pk), std::runtime_error);
    BOOST_CHECK_EQUAL(Height(), 103);
    // A block containing a transaction with a legacy output is rejected.
    BOOST_CHECK(!Mine({to_p2pk}, p2mr));
    // Legacy coins can still be moved INTO P2MR with an ECDSA signature (this is the migration).
    const CMutableTransaction migrate = SpendP2PK(cb(1), cbv(1), p2mr);
    BOOST_REQUIRE(Mine({migrate}, p2mr)); // 104
    BOOST_REQUIRE(Mine({}, p2mr));        // 105

    // --- EC off = 106: ECDSA spends are invalid, frozen coins stay in the UTXO set.
    const CMutableTransaction late = SpendP2PK(cb(3), cbv(3), p2mr);
    BOOST_CHECK_EQUAL(MempoolReject(late), "mandatory-script-verify-flag-failed (secp256k1 signatures are disabled (post-quantum upgrade); output is frozen)");
    BOOST_CHECK(!Mine({late}, p2mr));
    BOOST_CHECK_EQUAL(Height(), 105);
    {
        LOCK(::cs_main);
        BOOST_CHECK(m_node.chainman->ActiveChainstate().CoinsTip().HaveCoin(cb(3))); // frozen, not burned
    }
    // Outputs that need no signature are frozen as well, so nobody can sweep them.
    {
        CMutableTransaction sweep;
        sweep.nVersion = 2;
        sweep.vin.emplace_back(COutPoint{to_true.GetHash(), 0});
        sweep.vout.emplace_back(to_true.vout[0].nValue - 10000, p2mr);
        BOOST_CHECK(!Mine({sweep}, p2mr));
        BOOST_CHECK_EQUAL(Height(), 105);
    }
    // Post-quantum spends keep working.
    const CMutableTransaction pq_spend_2 = SpendP2MR(p2mr_out_1, p2mr_val_1, p2mr);
    BOOST_CHECK_EQUAL(MempoolReject(pq_spend_2), "");
    BOOST_REQUIRE(Mine({pq_spend_2}, p2mr)); // 106
    BOOST_REQUIRE(Mine({SpendP2MR(COutPoint{migrate.GetHash(), 0}, migrate.vout[0].nValue, p2mr)}, p2mr)); // 107
    BOOST_CHECK_EQUAL(Height(), 107);
}

BOOST_AUTO_TEST_SUITE_END()
