// Copyright (c) 2026 The BitcoinOil developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
// BTCOIL-PQ-001 W3: the three height-activated stages on a regtest chain.
//   PQHeight       = 102  P2MR + SLH-DSA leaf validated, MWEB paused
//   PQPhaseAHeight = 104  new outputs must be P2MR
//   PQECOffHeight  = 106  secp256k1 signatures are invalid

#include <consensus/amount.h>
#include <kernel/chainparams.h>
#include <crypto/slhdsa.h>
#include <key.h>
#include <key_io.h>
#include <node/context.h>
#include <node/miner.h>
#include <pow.h>
#include <consensus/consensus.h>
#include <rpc/client.h>
#include <rpc/request.h>
#include <rpc/server.h>
#include <txmempool.h>
#include <univalue.h>
#include <util/string.h>
#include <primitives/transaction.h>
#include <script/interpreter.h>
#include <script/script.h>
#include <script/sigcache.h>
#include <test/util/setup_common.h>
#include <validation.h>

#include <boost/test/unit_test.hpp>

namespace {

// Like TestChain100Setup, but its block builder also works with MWEB active, where every block
// template already ends with a HogEx transaction.
struct PQChainSetup : public TestingSetup {
    explicit PQChainSetup(bool mweb = false)
        : TestingSetup(CBaseChainParams::REGTEST, mweb ? std::vector<const char*>{"-pqheight=102", "-pqphaseadelay=2", "-pqecoffdelay=4", "-mwebheight=1"}
                                                       : std::vector<const char*>{"-pqheight=102", "-pqphaseadelay=2", "-pqecoffdelay=4"}),
          m_mweb{mweb}
    {
        SetMockTime(1729400000); // after the regtest genesis time
        constexpr std::array<unsigned char, 32> key_bytes = {
            {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1}};
        coinbaseKey.Set(key_bytes.begin(), key_bytes.end(), true);
        const CScript script = CScript() << ToByteVector(coinbaseKey.GetPubKey()) << OP_CHECKSIG;
        for (int i = 0; i < COINBASE_MATURITY; ++i) {
            const CBlock block = CreateAndProcessBlock({}, script);
            SetMockTime(GetTime() + 1);
            m_coinbase_txns.push_back(block.vtx[0]);
        }
    }

    const bool m_mweb;
    CKey coinbaseKey;
    std::vector<CTransactionRef> m_coinbase_txns;

    CBlock CreateAndProcessBlock(const std::vector<CMutableTransaction>& txns, const CScript& coinbase_script)
    {
        Chainstate& chainstate = m_node.chainman->ActiveChainstate();
        CBlock block = node::BlockAssembler{chainstate, nullptr}.CreateNewBlock(coinbase_script)->block;
        // Template: coinbase, plus the HogEx as last transaction when MWEB is active.
        BOOST_REQUIRE_EQUAL(block.vtx.size(), m_mweb ? 2U : 1U);
        auto pos = m_mweb ? block.vtx.end() - 1 : block.vtx.end();
        for (const CMutableTransaction& tx : txns) pos = block.vtx.insert(pos, MakeTransactionRef(tx)) + 1;
        node::RegenerateCommitments(block, *m_node.chainman);
        while (!CheckProofOfWork(block.GetHash(), block.nBits, m_node.chainman->GetConsensus())) ++block.nNonce;
        m_node.chainman->ProcessNewBlock(std::make_shared<const CBlock>(block), true, true, nullptr);
        SetMockTime(GetTime() + 1);
        return block;
    }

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
        const CBlock block = CreateAndProcessBlock(txns, coinbase_script);
        const bool connected = Height() == before + 1;
        if (connected && m_mweb) {
            // With MWEB active every block carries an (empty) extension block and a rolling HogEx.
            BOOST_CHECK(!block.mweb_block.IsNull());
            BOOST_CHECK(block.mweb_block.m_block->GetKernels().empty());
            BOOST_CHECK(block.vtx.back()->IsHogEx());
            BOOST_CHECK(block.vtx.back()->vout.front().scriptPubKey.IsMWEBHogAddr(nullptr));
            BOOST_CHECK_EQUAL(block.vtx.back()->vout.front().nValue, 0);
        }
        return connected;
    }

    std::string MempoolReject(const CMutableTransaction& tx)
    {
        LOCK(::cs_main);
        const MempoolAcceptResult res = m_node.chainman->ProcessTransaction(MakeTransactionRef(tx));
        return res.m_result_type == MempoolAcceptResult::ResultType::VALID ? "" : res.m_state.GetRejectReason();
    }
    TxValidationResult MempoolResult(const CMutableTransaction& tx)
    {
        LOCK(::cs_main);
        return m_node.chainman->ProcessTransaction(MakeTransactionRef(tx)).m_state.GetResult();
    }
    UniValue CallRPC(const std::string& args)
    {
        std::vector<std::string> v{SplitString(args, ' ')};
        JSONRPCRequest request;
        request.context = &m_node;
        request.strMethod = v[0];
        v.erase(v.begin());
        request.params = RPCConvertValues(request.strMethod, v);
        if (RPCIsInWarmup(nullptr)) SetRPCWarmupFinished();
        try {
            return tableRPC.execute(request);
        } catch (const UniValue& e) {
            throw std::runtime_error(find_value(e, "message").get_str());
        }
    }

    void RunStages();
};

struct PQMWEBChainSetup : public PQChainSetup {
    PQMWEBChainSetup() : PQChainSetup(/*mweb=*/true) {}
};

void PQChainSetup::RunStages()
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
    // Guard window (the blocks just below PQHeight): no block may create a P2MR output, neither in a
    // transaction nor in the coinbase, or a miner reorganising below PQHeight could take it.
    BOOST_CHECK(params.IsPQPreActivationGuard(101));
    BOOST_CHECK(!Mine({to_p2mr_0}, p2pk));
    BOOST_CHECK_THROW(CreateAndProcessBlock({}, p2mr), std::runtime_error);
    BOOST_CHECK_EQUAL(Height(), 100);
    {
        CBlock block;
        block.vtx.push_back(MakeTransactionRef(to_p2mr_0));
        BlockValidationState state;
        BOOST_CHECK(!CheckPQBlockRules(block, 101, params, state));
        BOOST_CHECK_EQUAL(state.GetRejectReason(), "pq-output-premature");
        BOOST_CHECK(CheckPQBlockRules(block, 102, params, state));
    }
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
    // A peer relaying it has not caught up with the switch-off: it is not penalised (RECENT_CONSENSUS_CHANGE).
    BOOST_CHECK(MempoolResult(late) == TxValidationResult::TX_RECENT_CONSENSUS_CHANGE);
    // Any other script failure keeps its usual result. A bad post-quantum signature is reported as for any
    // witness program (non-mandatory, as in Bitcoin Core); it is not turned into RECENT_CONSENSUS_CHANGE.
    BOOST_CHECK_EQUAL(MempoolReject(SpendP2MR(p2mr_out_1, p2mr_val_1, p2mr, /*corrupt=*/true)), "non-mandatory-script-verify-flag (Invalid post-quantum signature)");
    BOOST_CHECK(MempoolResult(SpendP2MR(p2mr_out_1, p2mr_val_1, p2mr, /*corrupt=*/true)) == TxValidationResult::TX_NOT_STANDARD);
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
    // The signature cache gives the same results as plain verification for SLH-DSA, before and after an
    // entry is stored, and never accepts a corrupted signature.
    {
        const CTxOut spent{pq_spend.vout[0]};
        const unsigned int flags{SCRIPT_VERIFY_P2SH | SCRIPT_VERIFY_WITNESS | SCRIPT_VERIFY_TAPROOT | SCRIPT_VERIFY_P2MR | SCRIPT_VERIFY_NO_EC};
        for (const bool corrupt : {false, true}) {
            const CTransaction tx{SpendP2MR(p2mr_out_1, p2mr_val_1, p2mr, corrupt)};
            PrecomputedTransactionData txdata;
            txdata.Init(tx, {spent});
            for (const bool store : {false, true, false, true}) {
                CachingTransactionSignatureChecker checker(&tx, 0, spent.nValue, store, txdata);
                ScriptError err;
                BOOST_CHECK_EQUAL(VerifyScript(tx.vin[0].scriptSig, spent.scriptPubKey, &tx.vin[0].scriptWitness, flags, checker, &err), !corrupt);
                BOOST_CHECK_EQUAL(err, corrupt ? SCRIPT_ERR_PQ_SIG : SCRIPT_ERR_OK);
            }
            const TransactionSignatureChecker plain(&tx, 0, spent.nValue, txdata, MissingDataBehavior::ASSERT_FAIL);
            BOOST_CHECK_EQUAL(VerifyScript(tx.vin[0].scriptSig, spent.scriptPubKey, &tx.vin[0].scriptWitness, flags, plain), !corrupt);
        }
    }
    BOOST_REQUIRE(Mine({pq_spend_2}, p2mr)); // 106
    BOOST_REQUIRE(Mine({SpendP2MR(COutPoint{migrate.GetHash(), 0}, migrate.vout[0].nValue, p2mr)}, p2mr)); // 107
    BOOST_CHECK_EQUAL(Height(), 107);
}

} // namespace

BOOST_AUTO_TEST_SUITE(validation_pq_tests)

BOOST_FIXTURE_TEST_CASE(pq_stages, PQChainSetup)
{
    RunStages();
}

// The same chain with MWEB active from block 1: every block has an empty extension block and a HogEx that
// spends the previous HogAddr. These must stay valid in all stages, including after the EC switch-off.
BOOST_FIXTURE_TEST_CASE(pq_stages_with_mweb_active, PQMWEBChainSetup)
{
    RunStages();
    // A peg-in output is refused by the mempool while MWEB is paused.
    CMutableTransaction pegin;
    pegin.nVersion = 2;
    pegin.vin.emplace_back(COutPoint{m_coinbase_txns[4]->GetHash(), 0});
    pegin.vout.emplace_back(m_coinbase_txns[4]->vout[0].nValue - 10000, CScript() << OP_9 << std::vector<unsigned char>(32, 0x09));
    // (A bare peg-in output without its MWEB kernel is already refused by the MWEB admission checks,
    // which run first; a complete peg-in is refused by the pause rule, see mweb_node_tests.)
    const std::string reject = MempoolReject(pegin);
    BOOST_CHECK_MESSAGE(reject == "pq-mweb-paused" || reject == "pegin-count-mismatch", reject);
    BOOST_CHECK(!Mine({pegin}, p2mr));
}

// Mining RPCs at the first Phase A height: the template must be buildable, and pools must be able to
// request work that pays to a P2MR address.
BOOST_FIXTURE_TEST_CASE(pq_mining_rpcs_at_phase_a, PQChainSetup)
{
    InitKeys();
    BOOST_REQUIRE(Mine({}, p2pk)); // 101
    BOOST_REQUIRE(Mine({}, p2pk)); // 102
    BOOST_REQUIRE(Mine({}, p2pk)); // 103, next block is the first of Phase A
    BOOST_REQUIRE_EQUAL(Height(), 103);

    const UniValue gbt = CallRPC(R"(getblocktemplate {"rules":["segwit","mweb"]})");
    BOOST_CHECK_EQUAL(gbt["height"].getInt<int>(), 104);

    CTxDestination dest;
    BOOST_REQUIRE(ExtractDestination(p2mr, dest));
    const std::string address = EncodeDestination(dest);
    BOOST_CHECK_EQUAL(address.substr(0, 7), "rbtco1z"); // regtest hrp + witness v2
    const UniValue aux = CallRPC("createauxblock " + address);
    BOOST_CHECK_EQUAL(aux["height"].getInt<int>(), 104);
    // A legacy payout address cannot produce a valid Phase A block.
    BOOST_REQUIRE(ExtractDestination(CScript() << OP_DUP << OP_HASH160 << ToByteVector(coinbaseKey.GetPubKey().GetID()) << OP_EQUALVERIFY << OP_CHECKSIG, dest));
    BOOST_CHECK_THROW(CallRPC("createauxblock " + EncodeDestination(dest)), std::runtime_error);
}

// A reorg that takes the next height back below PQHeight must not leave payments to P2MR in the mempool:
// below PQHeight a witness v2 output is spendable by anyone.
BOOST_FIXTURE_TEST_CASE(pq_reorg_purges_mempool, PQChainSetup)
{
    InitKeys();
    BOOST_REQUIRE(Mine({}, p2pk)); // 101, next block is PQHeight
    const CMutableTransaction to_p2mr = SpendP2PK(COutPoint{m_coinbase_txns[0]->GetHash(), 0}, m_coinbase_txns[0]->vout[0].nValue, p2mr);
    BOOST_CHECK_EQUAL(MempoolReject(to_p2mr), "");
    BOOST_CHECK_EQUAL(WITH_LOCK(m_node.mempool->cs, return m_node.mempool->size()), 1U);

    CBlockIndex* tip = WITH_LOCK(::cs_main, return m_node.chainman->ActiveChain().Tip());
    BlockValidationState state;
    BOOST_REQUIRE(m_node.chainman->ActiveChainstate().InvalidateBlock(state, tip));
    BOOST_CHECK_EQUAL(Height(), 100);
    BOOST_CHECK_EQUAL(WITH_LOCK(m_node.mempool->cs, return m_node.mempool->size()), 0U);
    // It is not accepted again while the next block is below PQHeight.
    BOOST_CHECK_EQUAL(MempoolReject(to_p2mr), "p2mr-not-active");

    // Forward direction: a legacy payment accepted under the old rules is removed when the next block
    // starts Phase A (blocks here are built without the mempool, so it would otherwise stay).
    {
        LOCK(::cs_main);
        m_node.chainman->ActiveChainstate().ResetBlockFailureFlags(tip);
    }
    BOOST_REQUIRE(m_node.chainman->ActiveChainstate().ActivateBestChain(state));
    BOOST_REQUIRE_EQUAL(Height(), 101);
    BOOST_REQUIRE(Mine({}, p2pk)); // 102
    const CMutableTransaction legacy = SpendP2PK(COutPoint{m_coinbase_txns[1]->GetHash(), 0}, m_coinbase_txns[1]->vout[0].nValue, p2pk);
    BOOST_CHECK_EQUAL(MempoolReject(legacy), "");
    BOOST_CHECK_EQUAL(WITH_LOCK(m_node.mempool->cs, return m_node.mempool->size()), 1U);
    BOOST_REQUIRE(Mine({}, p2pk)); // 103, next block is the first of Phase A
    BOOST_CHECK_EQUAL(WITH_LOCK(m_node.mempool->cs, return m_node.mempool->size()), 0U);
}

// The switch-off must come late enough after Phase A for the last classical coinbase to mature and
// be migrated: mainnet and testnet refuse to start with a schedule that could freeze immature coins.
BOOST_AUTO_TEST_CASE(pq_schedule_sanity)
{
    Consensus::Params p;
    p.SegwitHeight = 0;
    p.BIP65Height = 0;
    p.CSVHeight = 0;
    BOOST_CHECK(p.IsPQScheduleSane(COINBASE_MATURITY)); // disabled
    // Disabled means all three heights: a later stage without PQHeight is not sane.
    p.PQPhaseAHeight = 2000;
    BOOST_CHECK(!p.IsPQScheduleSane(COINBASE_MATURITY));
    p.PQPhaseAHeight = std::numeric_limits<int>::max();
    p.PQECOffHeight = 5000;
    BOOST_CHECK(!p.IsPQScheduleSane(COINBASE_MATURITY));
    p.PQECOffHeight = std::numeric_limits<int>::max();
    BOOST_CHECK(!p.IsPQPreActivationGuard(0));
    BOOST_CHECK_EQUAL(p.PQFirstRuleHeight(), std::numeric_limits<int>::max());
    // Phase A cannot start at the genesis block (it pays a classical script).
    p.PQHeight = 0;
    p.PQPhaseAHeight = 0;
    p.PQECOffHeight = 100000;
    BOOST_CHECK(!p.IsPQScheduleSane(COINBASE_MATURITY));
    p.PQPhaseAHeight = 1;
    BOOST_CHECK(p.IsPQScheduleSane(COINBASE_MATURITY));
    // P2MR must not activate before segwit.
    p.SegwitHeight = 10;
    BOOST_CHECK(!p.IsPQScheduleSane(COINBASE_MATURITY));
    p.SegwitHeight = 0;
    // Nor before BIP65 or CSV: OP_CHECKLOCKTIMEVERIFY and OP_CHECKSEQUENCEVERIFY would be NOPs in P2MR
    // script leaves at first.
    p.BIP65Height = 1;
    BOOST_CHECK(!p.IsPQScheduleSane(COINBASE_MATURITY));
    p.BIP65Height = 0;
    p.CSVHeight = 1;
    BOOST_CHECK(!p.IsPQScheduleSane(COINBASE_MATURITY));
    p.CSVHeight = 0;
    BOOST_CHECK(p.IsPQScheduleSane(COINBASE_MATURITY));
    // The guard window: the PQ_PRE_ACTIVATION_GUARD blocks below PQHeight, clipped at the genesis block.
    p.PQHeight = 5000;
    p.PQPhaseAHeight = 7016;
    p.PQECOffHeight = 26000;
    BOOST_CHECK_EQUAL(p.PQFirstRuleHeight(), 5000 - Consensus::Params::PQ_PRE_ACTIVATION_GUARD);
    BOOST_CHECK(!p.IsPQPreActivationGuard(5000 - Consensus::Params::PQ_PRE_ACTIVATION_GUARD - 1));
    BOOST_CHECK(p.IsPQPreActivationGuard(5000 - Consensus::Params::PQ_PRE_ACTIVATION_GUARD));
    BOOST_CHECK(p.IsPQPreActivationGuard(4999));
    BOOST_CHECK(!p.IsPQPreActivationGuard(5000));
    p.PQHeight = 100;
    BOOST_CHECK_EQUAL(p.PQFirstRuleHeight(), 1);
    BOOST_CHECK(p.IsPQPreActivationGuard(0));
    p = Consensus::Params{};
    p.SegwitHeight = 0;
    p.PQHeight = 1000;
    p.PQPhaseAHeight = 2000;
    const int min_gap = COINBASE_MATURITY + int{Consensus::Params::PQ_MIN_BLOCKS_AFTER_MATURITY};
    p.PQECOffHeight = 2000 + min_gap;
    BOOST_CHECK(p.IsPQScheduleSane(COINBASE_MATURITY));
    // Segwit must be active at PQHeight (P2MR is a witness program): the same height is enough, one block
    // later or never is not.
    p.SegwitHeight = 1000;
    BOOST_CHECK(p.IsPQScheduleSane(COINBASE_MATURITY));
    p.SegwitHeight = 1001;
    BOOST_CHECK(!p.IsPQScheduleSane(COINBASE_MATURITY));
    p.SegwitHeight = std::numeric_limits<int>::max();
    BOOST_CHECK(!p.IsPQScheduleSane(COINBASE_MATURITY));
    p.SegwitHeight = 0;
    p.PQECOffHeight = 2000 + min_gap - 1;
    BOOST_CHECK(!p.IsPQScheduleSane(COINBASE_MATURITY));
    p.PQECOffHeight = 2000 + COINBASE_MATURITY; // matures in the very block that freezes it
    BOOST_CHECK(!p.IsPQScheduleSane(COINBASE_MATURITY));
    p.PQPhaseAHeight = 900; // before activation
    p.PQECOffHeight = 100000;
    BOOST_CHECK(!p.IsPQScheduleSane(COINBASE_MATURITY));
    p.PQPhaseAHeight = 2000;
    p.PQECOffHeight = std::numeric_limits<int>::max(); // no switch-off scheduled
    BOOST_CHECK(p.IsPQScheduleSane(COINBASE_MATURITY));
    // The mainnet plan: Phase A 2,016 and the switch-off 13,440 blocks after PQHeight.
    p.PQHeight = 500000;
    p.PQPhaseAHeight = 500000 + 2016;
    p.PQECOffHeight = 500000 + 13440;
    BOOST_CHECK(p.IsPQScheduleSane(COINBASE_MATURITY));
    BOOST_CHECK_EQUAL(Consensus::Params::PQ_DEFAULT_PHASE_A_DELAY, 2016);
    BOOST_CHECK_EQUAL(Consensus::Params::PQ_DEFAULT_EC_OFF_DELAY, 13440);
    BOOST_CHECK_EQUAL(Consensus::Params::PQ_PRE_ACTIVATION_GUARD, 720);
    // The default delays from any PQHeight at or past segwit give a sane schedule, with room to spare.
    p.PQPhaseAHeight = p.PQHeight + Consensus::Params::PQ_DEFAULT_PHASE_A_DELAY;
    p.PQECOffHeight = p.PQHeight + Consensus::Params::PQ_DEFAULT_EC_OFF_DELAY;
    BOOST_CHECK(p.IsPQScheduleSane(COINBASE_MATURITY));
    BOOST_CHECK_GE(p.PQECOffHeight - p.PQPhaseAHeight, min_gap);
    // The live networks pass the check (it is also asserted when their parameters are built).
    BOOST_CHECK(CChainParams::Main()->GetConsensus().IsPQScheduleSane(COINBASE_MATURITY));
    BOOST_CHECK(CChainParams::TestNet()->GetConsensus().IsPQScheduleSane(COINBASE_MATURITY));
    // Mainnet keeps the full migration gap. Until the release that sets its height, no stage is scheduled.
    // That release changes only CMainParams, so this test must hold before and after: once PQHeight is
    // set, the other two stages follow it by the announced delays, the height is a round one, and the
    // guard window starts after the ASERT/MWEB and AuxPoW forks.
    // Testnet carries the rehearsal schedule: past ASERT and MWEB, the guard window over the whole run-up,
    // and the switch-off as early as its 5-block gap after maturity allows.
    const auto main_params{CChainParams::Main()};
    const Consensus::Params& main{main_params->GetConsensus()};
    BOOST_CHECK_EQUAL(main.nPQMinBlocksAfterMaturity, Consensus::Params::PQ_MIN_BLOCKS_AFTER_MATURITY);
    if (main.PQHeight == std::numeric_limits<int>::max()) {
        BOOST_CHECK_EQUAL(main.PQPhaseAHeight, std::numeric_limits<int>::max());
        BOOST_CHECK_EQUAL(main.PQECOffHeight, std::numeric_limits<int>::max());
        BOOST_CHECK_EQUAL(main.PQFirstRuleHeight(), std::numeric_limits<int>::max());
    } else {
        BOOST_CHECK_EQUAL(main.PQPhaseAHeight, main.PQHeight + Consensus::Params::PQ_DEFAULT_PHASE_A_DELAY);
        BOOST_CHECK_EQUAL(main.PQECOffHeight, main.PQHeight + Consensus::Params::PQ_DEFAULT_EC_OFF_DELAY);
        BOOST_CHECK_EQUAL(main.PQHeight % 100, 0);
        BOOST_CHECK_EQUAL(main.PQFirstRuleHeight(), main.PQHeight - Consensus::Params::PQ_PRE_ACTIVATION_GUARD);
        BOOST_CHECK_GT(main.PQFirstRuleHeight(), main.MWEBHeight);
        BOOST_CHECK_GT(main.PQFirstRuleHeight(), main.nAsertHeight);
        BOOST_CHECK_GT(main.PQFirstRuleHeight(), main.nAuxpowStartHeight);
    }
    const auto test_params{CChainParams::TestNet()};
    const Consensus::Params& test{test_params->GetConsensus()};
    BOOST_CHECK_EQUAL(test.PQHeight, 180);
    BOOST_CHECK_EQUAL(test.PQPhaseAHeight, 190);
    BOOST_CHECK_EQUAL(test.PQECOffHeight, 295);
    BOOST_CHECK_EQUAL(test.nPQMinBlocksAfterMaturity, 5);
    BOOST_CHECK_GT(test.PQHeight, test.MWEBHeight);
    BOOST_CHECK_GT(test.PQHeight, test.nAsertHeight);
    BOOST_CHECK_EQUAL(test.PQFirstRuleHeight(), 1);
    BOOST_CHECK_EQUAL(test.PQECOffHeight - test.PQPhaseAHeight, COINBASE_MATURITY + test.nPQMinBlocksAfterMaturity);
    // Testnet's schedule is sane only under its own gap: mainnet's would refuse it.
    Consensus::Params t{test};
    t.nPQMinBlocksAfterMaturity = Consensus::Params::PQ_MIN_BLOCKS_AFTER_MATURITY;
    BOOST_CHECK(!t.IsPQScheduleSane(COINBASE_MATURITY));
    // One block less than the gap is refused; so is a gap of 0, which would let the switch-off freeze the
    // last classical coinbase in the block where it matures.
    t = test;
    --t.PQECOffHeight;
    BOOST_CHECK(!t.IsPQScheduleSane(COINBASE_MATURITY));
    t = test;
    t.nPQMinBlocksAfterMaturity = 0;
    t.PQECOffHeight = t.PQPhaseAHeight + COINBASE_MATURITY;
    BOOST_CHECK(!t.IsPQScheduleSane(COINBASE_MATURITY));
    t.nPQMinBlocksAfterMaturity = 1;
    BOOST_CHECK(!t.IsPQScheduleSane(COINBASE_MATURITY));
    ++t.PQECOffHeight;
    BOOST_CHECK(t.IsPQScheduleSane(COINBASE_MATURITY));
}

BOOST_AUTO_TEST_SUITE_END()
