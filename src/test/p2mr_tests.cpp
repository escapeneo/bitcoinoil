// Copyright (c) 2026 The BitcoinOil developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.
//
// BTCOIL-PQ-001 W1: BIP 360 Pay-to-Merkle-Root (P2MR) validation.

#include <key.h>
#include <primitives/transaction.h>
#include <pubkey.h>
#include <script/interpreter.h>
#include <script/script.h>
#include <script/script_error.h>
#include <test/util/setup_common.h>
#include <uint256.h>
#include <util/strencodings.h>

#include <boost/test/unit_test.hpp>

namespace {

constexpr unsigned int P2MR_FLAGS = SCRIPT_VERIFY_P2SH | SCRIPT_VERIFY_WITNESS | SCRIPT_VERIFY_TAPROOT | SCRIPT_VERIFY_P2MR;

CScript P2MRScriptPubKey(const uint256& root)
{
    return CScript() << OP_2 << std::vector<unsigned char>(root.begin(), root.end());
}

std::vector<unsigned char> Bytes(std::initializer_list<unsigned char> b) { return std::vector<unsigned char>(b); }

std::vector<unsigned char> Control(uint8_t leaf_version, const std::vector<uint256>& path)
{
    std::vector<unsigned char> c{static_cast<unsigned char>(leaf_version | 1)};
    for (const auto& n : path) c.insert(c.end(), n.begin(), n.end());
    return c;
}

bool Verify(const CScript& spk, const CScriptWitness& wit, unsigned int flags, ScriptError& err)
{
    return VerifyScript(CScript(), spk, &wit, flags, BaseSignatureChecker(), &err);
}

} // namespace

BOOST_FIXTURE_TEST_SUITE(p2mr_tests, BasicTestingSetup)

// Official vector bitcoin/bips bip-0360/ref-impl/common/tests/data/p2mr_construction.json "p2mr_different_version_leaves".
BOOST_AUTO_TEST_CASE(p2mr_bip360_vector_root)
{
    const auto s0 = ParseHex("20387671353e273264c495656e27e39ba899ea8fee3bb69fb2a680e22093447d48ac");
    const auto s1 = ParseHex("06424950333431");
    const uint256 l0 = ComputeTapleafHash(0xc0, s0);
    const uint256 l1 = ComputeTapleafHash(0xfa, s1);
    BOOST_CHECK_EQUAL(HexStr(l0), "8ad69ec7cf41c2a4001fd1f738bf1e505ce2277acdcaa63fe4765192497f47a7");
    BOOST_CHECK_EQUAL(HexStr(l1), "f224a923cd0021ab202ab139cc56802ddb92dcfc172b9212261a539df79a112a");
    const uint256 root = ComputeTapbranchHash(l0, l1);
    BOOST_CHECK_EQUAL(HexStr(root), "6c2dc106ab816b73f9d07e3cd1ef2c8c1256f519748e0813e4edd2405d277bef");
    // Control blocks from the vector: leaf 0 -> c1 || l1, leaf 1 -> fb || l0.
    BOOST_CHECK(ComputeP2MRMerkleRoot(Control(0xc0, {l1}), l0) == root);
    BOOST_CHECK(ComputeP2MRMerkleRoot(Control(0xfa, {l0}), l1) == root);
    BOOST_CHECK_EQUAL(HexStr(P2MRScriptPubKey(root)), "52206c2dc106ab816b73f9d07e3cd1ef2c8c1256f519748e0813e4edd2405d277bef");
}

BOOST_AUTO_TEST_CASE(p2mr_script_path_rules)
{
    const std::vector<unsigned char> leaf_true = Bytes({OP_TRUE});
    const std::vector<unsigned char> leaf_false = Bytes({OP_FALSE});
    const uint256 h_true = ComputeTapleafHash(0xc0, leaf_true);
    const uint256 h_false = ComputeTapleafHash(0xc0, leaf_false);
    const uint256 root = ComputeTapbranchHash(h_true, h_false);
    const CScript spk = P2MRScriptPubKey(root);
    ScriptError err;

    // Valid depth-1 spend of the OP_TRUE leaf.
    CScriptWitness ok;
    ok.stack = {leaf_true, Control(0xc0, {h_false})};
    BOOST_CHECK(Verify(spk, ok, P2MR_FLAGS, err));

    // The OP_FALSE leaf is committed but evaluates to false.
    CScriptWitness f;
    f.stack = {leaf_false, Control(0xc0, {h_true})};
    BOOST_CHECK(!Verify(spk, f, P2MR_FLAGS, err));
    BOOST_CHECK_EQUAL(err, SCRIPT_ERR_EVAL_FALSE);

    // Wrong sibling: root mismatch.
    CScriptWitness bad_path;
    bad_path.stack = {leaf_true, Control(0xc0, {h_true})};
    BOOST_CHECK(!Verify(spk, bad_path, P2MR_FLAGS, err));
    BOOST_CHECK_EQUAL(err, SCRIPT_ERR_WITNESS_PROGRAM_MISMATCH);

    // Low bit of the control byte must be 1.
    CScriptWitness low_bit = ok;
    low_bit.stack.back()[0] = 0xc0;
    BOOST_CHECK(!Verify(spk, low_bit, P2MR_FLAGS, err));
    BOOST_CHECK_EQUAL(err, SCRIPT_ERR_P2MR_BAD_CONTROL_BYTE);

    // Control size must be 1 + 32*m.
    CScriptWitness bad_size = ok;
    bad_size.stack.back().push_back(0x00);
    BOOST_CHECK(!Verify(spk, bad_size, P2MR_FLAGS, err));
    BOOST_CHECK_EQUAL(err, SCRIPT_ERR_P2MR_WRONG_CONTROL_SIZE);

    // A Taproot-style control block (control byte + 32-byte internal key + path) is parsed as a P2MR path:
    // 33 bytes is a valid depth-1 size, so a Taproot internal key in it just fails the root check.
    CScriptWitness taproot_style;
    std::vector<unsigned char> c33(33, 0x01);
    c33[0] = 0xc1;
    taproot_style.stack = {leaf_true, c33};
    BOOST_CHECK(!Verify(spk, taproot_style, P2MR_FLAGS, err));
    BOOST_CHECK_EQUAL(err, SCRIPT_ERR_WITNESS_PROGRAM_MISMATCH);

    // Fewer than two witness elements.
    CScriptWitness one;
    one.stack = {leaf_true};
    BOOST_CHECK(!Verify(spk, one, P2MR_FLAGS, err));

    // Exactly two elements with an annex-tagged last element is invalid.
    CScriptWitness annex2;
    annex2.stack = {leaf_true, Bytes({ANNEX_TAG, 0x00})};
    BOOST_CHECK(!Verify(spk, annex2, P2MR_FLAGS, err));
    BOOST_CHECK_EQUAL(err, SCRIPT_ERR_WITNESS_PROGRAM_MISMATCH);

    // With an annex as a third element the spend is valid.
    CScriptWitness annex3 = ok;
    annex3.stack.push_back(Bytes({ANNEX_TAG, 0x01}));
    BOOST_CHECK(Verify(spk, annex3, P2MR_FLAGS, err));

    // Before activation (no P2MR flag) witness v2 is an upgradable program.
    BOOST_CHECK(Verify(spk, bad_path, P2MR_FLAGS & ~SCRIPT_VERIFY_P2MR, err));
    BOOST_CHECK(!Verify(spk, ok, (P2MR_FLAGS & ~SCRIPT_VERIFY_P2MR) | SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM, err));
    BOOST_CHECK_EQUAL(err, SCRIPT_ERR_DISCOURAGE_UPGRADABLE_WITNESS_PROGRAM);
}

BOOST_AUTO_TEST_CASE(p2mr_depth_zero_and_leaf_versions)
{
    ScriptError err;
    // Depth 0: root == leaf hash, control block is the single control byte.
    // BIP 360 makes these anyone-can-spend: the leaf is NOT executed (OP_FALSE still passes).
    const std::vector<unsigned char> leaf_false = Bytes({OP_FALSE});
    const uint256 h0 = ComputeTapleafHash(0xc0, leaf_false);
    CScriptWitness w0;
    w0.stack = {leaf_false, Control(0xc0, {})};
    BOOST_CHECK(Verify(P2MRScriptPubKey(h0), w0, P2MR_FLAGS, err));
    // ...but the root must still match (red team PQ-03).
    CScriptWitness w0_bad;
    w0_bad.stack = {Bytes({OP_TRUE}), Control(0xc0, {})};
    BOOST_CHECK(!Verify(P2MRScriptPubKey(h0), w0_bad, P2MR_FLAGS, err));
    BOOST_CHECK_EQUAL(err, SCRIPT_ERR_WITNESS_PROGRAM_MISMATCH);

    // Unknown leaf version: upgradable (0xc2 is the PQ leaf, see below).
    const std::vector<unsigned char> leaf_pq = Bytes({0x01, 0x02});
    const uint256 hpq = ComputeTapleafHash(0xc4, leaf_pq);
    const uint256 hsib = ComputeTapleafHash(0xc0, Bytes({OP_TRUE}));
    const CScript spk = P2MRScriptPubKey(ComputeTapbranchHash(hpq, hsib));
    CScriptWitness wpq;
    wpq.stack = {leaf_pq, Control(0xc4, {hsib})};
    BOOST_CHECK(Verify(spk, wpq, P2MR_FLAGS, err));
    BOOST_CHECK(!Verify(spk, wpq, P2MR_FLAGS | SCRIPT_VERIFY_DISCOURAGE_UPGRADABLE_TAPROOT_VERSION, err));
    BOOST_CHECK_EQUAL(err, SCRIPT_ERR_DISCOURAGE_UPGRADABLE_TAPROOT_VERSION);
}

// A signed tapscript leaf inside P2MR, in a transaction whose only spent output is P2MR.
// Exercises the precomputation fix (red team PQ-02): without it this aborts in SignatureHashSchnorr.
BOOST_AUTO_TEST_CASE(p2mr_signed_tapscript_leaf_precompute)
{
    CKey key;
    key.MakeNewKey(true);
    const XOnlyPubKey xpk{key.GetPubKey()};
    const std::vector<unsigned char> leaf = [&] {
        CScript s = CScript() << std::vector<unsigned char>(xpk.begin(), xpk.end()) << OP_CHECKSIG;
        return std::vector<unsigned char>(s.begin(), s.end());
    }();
    const uint256 hleaf = ComputeTapleafHash(0xc0, leaf);
    const uint256 hsib = ComputeTapleafHash(0xc0, Bytes({OP_FALSE}));
    const uint256 root = ComputeTapbranchHash(hleaf, hsib);
    const CScript spk = P2MRScriptPubKey(root);
    const CTxOut prevout{50 * COIN, spk};

    CMutableTransaction tx;
    tx.nVersion = 2;
    tx.vin.emplace_back(COutPoint{uint256::ONE, 0});
    tx.vout.emplace_back(49 * COIN, CScript() << OP_TRUE);
    // Precomputation only considers witness-bearing inputs (as during real validation).
    tx.vin[0].scriptWitness.stack = {Bytes({0x00})};

    PrecomputedTransactionData txdata;
    txdata.Init(tx, {prevout});
    BOOST_CHECK(txdata.m_bip341_taproot_ready);

    ScriptExecutionData execdata;
    execdata.m_annex_init = true;
    execdata.m_annex_present = false;
    execdata.m_tapleaf_hash_init = true;
    execdata.m_tapleaf_hash = hleaf;
    execdata.m_codeseparator_pos_init = true;
    execdata.m_codeseparator_pos = 0xFFFFFFFF;
    uint256 sighash;
    BOOST_REQUIRE(SignatureHashSchnorr(sighash, execdata, tx, 0, SIGHASH_DEFAULT, SigVersion::TAPSCRIPT, txdata, MissingDataBehavior::FAIL));
    std::vector<unsigned char> sig(64);
    BOOST_REQUIRE(key.SignSchnorr(sighash, sig, nullptr, uint256::ZERO));

    CScriptWitness wit;
    wit.stack = {sig, leaf, Control(0xc0, {hsib})};
    tx.vin[0].scriptWitness = wit;
    PrecomputedTransactionData txdata2;
    txdata2.Init(tx, {prevout});
    MutableTransactionSignatureChecker checker(&tx, 0, prevout.nValue, txdata2, MissingDataBehavior::FAIL);
    ScriptError err;
    BOOST_CHECK(VerifyScript(CScript(), spk, &tx.vin[0].scriptWitness, P2MR_FLAGS, checker, &err));
    BOOST_CHECK_EQUAL(err, SCRIPT_ERR_OK);

    // Tampered signature fails.
    tx.vin[0].scriptWitness.stack[0][5] ^= 1;
    MutableTransactionSignatureChecker checker_bad(&tx, 0, prevout.nValue, txdata2, MissingDataBehavior::FAIL);
    BOOST_CHECK(!VerifyScript(CScript(), spk, &tx.vin[0].scriptWitness, P2MR_FLAGS, checker_bad, &err));
}

// SCRIPT_VERIFY_NO_EC: executing any secp256k1 signature opcode fails, even with an empty signature.
BOOST_AUTO_TEST_CASE(no_ec_flag)
{
    ScriptError err;
    const unsigned int flags = P2MR_FLAGS | SCRIPT_VERIFY_NO_EC;
    const std::vector<unsigned char> key32(32, 0x02);
    const uint256 hsib = ComputeTapleafHash(0xc0, Bytes({OP_RETURN}));
    auto spend_leaf = [&](const CScript& leaf_script, std::vector<std::vector<unsigned char>> args, unsigned int f) {
        const std::vector<unsigned char> leaf(leaf_script.begin(), leaf_script.end());
        const uint256 root = ComputeTapbranchHash(ComputeTapleafHash(0xc0, leaf), hsib);
        CScriptWitness w;
        w.stack = std::move(args);
        w.stack.push_back(leaf);
        w.stack.push_back(Control(0xc0, {hsib}));
        return Verify(P2MRScriptPubKey(root), w, f, err);
    };
    // A leaf without signature opcodes is unaffected.
    BOOST_CHECK(spend_leaf(CScript() << OP_TRUE, {}, flags));
    // A signature opcode in a branch that is not executed is unaffected.
    BOOST_CHECK(spend_leaf(CScript() << OP_0 << OP_IF << key32 << OP_CHECKSIG << OP_ELSE << OP_1 << OP_ENDIF, {}, flags));
    // Executed CHECKSIG with an empty signature: "false" without the flag, hard failure with it.
    const CScript checksig_not = CScript() << key32 << OP_CHECKSIG << OP_NOT;
    BOOST_CHECK(spend_leaf(checksig_not, {{}}, P2MR_FLAGS));
    BOOST_CHECK(!spend_leaf(checksig_not, {{}}, flags));
    BOOST_CHECK_EQUAL(err, SCRIPT_ERR_EC_DISABLED);
    BOOST_CHECK(!spend_leaf(CScript() << OP_0 << key32 << OP_CHECKSIGADD << OP_NOT, {{}}, flags));
    BOOST_CHECK_EQUAL(err, SCRIPT_ERR_EC_DISABLED);

    // Taproot key path.
    CScriptWitness keypath;
    keypath.stack = {std::vector<unsigned char>(64, 0x01)};
    const CScript p2tr = CScript() << OP_1 << key32;
    BOOST_CHECK(!Verify(p2tr, keypath, flags, err));
    BOOST_CHECK_EQUAL(err, SCRIPT_ERR_EC_DISABLED);

    // Legacy and witness v0: bare CHECKSIG / CHECKMULTISIG.
    const std::vector<unsigned char> key33(33, 0x02);
    CScriptWitness none;
    BOOST_CHECK(!VerifyScript(CScript() << OP_0, CScript() << key33 << OP_CHECKSIG << OP_NOT, &none, flags, BaseSignatureChecker(), &err));
    BOOST_CHECK_EQUAL(err, SCRIPT_ERR_EC_DISABLED);
    BOOST_CHECK(!VerifyScript(CScript() << OP_0 << OP_0, CScript() << OP_1 << key33 << OP_1 << OP_CHECKMULTISIG << OP_NOT, &none, flags, BaseSignatureChecker(), &err));
    BOOST_CHECK_EQUAL(err, SCRIPT_ERR_EC_DISABLED);
}

BOOST_AUTO_TEST_SUITE_END()
