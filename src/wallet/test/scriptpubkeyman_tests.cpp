// Copyright (c) 2020-2021 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <key.h>
#include <key_io.h>
#include <script/descriptor.h>
#include <script/p2mr.h>
#include <script/standard.h>
#include <test/util/setup_common.h>
#include <util/strencodings.h>
#include <wallet/pqscriptpubkeyman.h>
#include <wallet/scriptpubkeyman.h>
#include <wallet/test/util.h>
#include <wallet/wallet.h>
#include <wallet/walletdb.h>

#include <boost/test/unit_test.hpp>

#include <array>

namespace wallet {
BOOST_FIXTURE_TEST_SUITE(scriptpubkeyman_tests, BasicTestingSetup)

// Test LegacyScriptPubKeyMan::CanProvide behavior, making sure it returns true
// for recognized scripts even when keys may not be available for signing.
BOOST_AUTO_TEST_CASE(CanProvide)
{
    // Set up wallet and keyman variables.
    CWallet wallet(m_node.chain.get(), "", CreateDummyWalletDatabase());
    LegacyScriptPubKeyMan& keyman = *wallet.GetOrCreateLegacyScriptPubKeyMan();

    // Make a 1 of 2 multisig script
    std::vector<CKey> keys(2);
    std::vector<CPubKey> pubkeys;
    for (CKey& key : keys) {
        key.MakeNewKey(true);
        pubkeys.emplace_back(key.GetPubKey());
    }
    CScript multisig_script = GetScriptForMultisig(1, pubkeys);
    CScript p2sh_script = GetScriptForDestination(ScriptHash(multisig_script));
    SignatureData data;

    // Verify the p2sh(multisig) script is not recognized until the multisig
    // script is added to the keystore to make it solvable
    BOOST_CHECK(!keyman.CanProvide(p2sh_script, data));
    keyman.AddCScript(multisig_script);
    BOOST_CHECK(keyman.CanProvide(p2sh_script, data));
}

// An exhausted descriptor must leave failed reservations unassigned so cleanup cannot return an already-issued address.
BOOST_AUTO_TEST_CASE(FailedDescriptorReservationDoesNotReturnUsedAddress)
{
    CWallet wallet(m_node.chain.get(), "", CreateDummyWalletDatabase());
    CExtKey master;
    master.SetSeed(std::array<std::byte, 32>{});
    FlatSigningProvider provider;
    std::string error;
    auto descriptor = Parse("wpkh(" + EncodeExtPubKey(master.Neuter()) + "/*')", provider, error, false);
    BOOST_REQUIRE_MESSAGE(descriptor, error);
    WalletDescriptor wallet_descriptor(std::move(descriptor), 0, 0, 1, 1);
    DescriptorScriptPubKeyMan keyman(wallet, wallet_descriptor, /*keypool_size=*/1000);

    int64_t index{-1};
    CKeyPool keypool;
    BOOST_CHECK(!keyman.GetReservedDestination(OutputType::BECH32, true, index, keypool));
    BOOST_CHECK_EQUAL(index, -1);

    // Apply the same cleanup as ReserveDestination's destructor.
    if (index != -1) {
        keyman.ReturnDestination(index, KeyPurpose::INTERNAL, CNoDestination{});
    }
    BOOST_CHECK_EQUAL(keyman.GetWalletDescriptor().next_index, 1);
}

// BTCOIL-PQ-001: the post-quantum secret is random, never derived from the master key. Two wallets with the same
// master key get different secrets (the master public key is not secret against a quantum attacker).
// A legacy wallet file can hold post-quantum records and no key or key pool record (a blank wallet with an
// imported secret and a watched script, for example). Its post-quantum records are then read first: the legacy
// manager must still be created for the records that follow.
BOOST_AUTO_TEST_CASE(PQManagerDoesNotBlockLegacyManager)
{
    CWallet wallet(m_node.chain.get(), "", CreateDummyWalletDatabase());
    LOCK(wallet.cs_wallet);
    wallet.LoadPQScriptPubKeyMan();
    BOOST_REQUIRE(wallet.GetPQScriptPubKeyMan());
    BOOST_CHECK(!wallet.GetLegacyScriptPubKeyMan());
    LegacyScriptPubKeyMan* legacy = wallet.GetOrCreateLegacyScriptPubKeyMan();
    BOOST_REQUIRE(legacy);
    BOOST_CHECK(wallet.IsLegacy());
    BOOST_CHECK(wallet.GetPQScriptPubKeyMan());
    BOOST_CHECK_EQUAL(wallet.GetAllScriptPubKeyMans().size(), 2U);
    // A second call returns the same manager.
    BOOST_CHECK(wallet.GetOrCreateLegacyScriptPubKeyMan() == legacy);
}

BOOST_AUTO_TEST_CASE(PQSecretIndependentOfMaster)
{
    CExtKey master;
    std::array<std::byte, 32> seed;
    for (size_t i = 0; i < seed.size(); ++i) seed[i] = std::byte(0x40 + i);
    master.SetSeed(seed);

    std::vector<std::string> fingerprints;
    for (int i = 0; i < 2; ++i) {
        CWallet wallet(m_node.chain.get(), "", CreateMockWalletDatabase());
        wallet.m_pq_lookahead = 1;
        LOCK(wallet.cs_wallet);
        wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
        wallet.SetupDescriptorScriptPubKeyMans(master, std::nullopt);
        auto pq = wallet.GetOrCreatePQScriptPubKeyMan();
        BOOST_REQUIRE(pq);
        BOOST_CHECK(!wallet.PQSecretFromMaster());
        CKeyingMaterial secret;
        slhdsa::PublicKey check;
        uint32_t next_receive, next_change;
        BOOST_REQUIRE((*pq)->ExportSecret(secret, check, next_receive, next_change));
        fingerprints.push_back(PQScriptPubKeyMan::FingerprintOfCheckKey(check));
    }
    BOOST_CHECK(fingerprints[0] != fingerprints[1]);

    // A wallet of an earlier test build, whose secret was derived from the master key (record "pqorigin"), still
    // loads and works, and reports the origin as a risk.
    CWallet wallet(m_node.chain.get(), "", CreateMockWalletDatabase());
    wallet.m_pq_lookahead = 1;
    LOCK(wallet.cs_wallet);
    auto pq = wallet.GetOrCreatePQScriptPubKeyMan();
    BOOST_REQUIRE(pq);
    BOOST_CHECK(!wallet.PQSecretFromMaster());
    BOOST_CHECK((*pq)->LoadOrigin(static_cast<uint8_t>(PQSecretOrigin::DESCRIPTOR_MASTER), master.key.GetPubKey().GetID()));
    BOOST_CHECK(wallet.PQSecretFromMaster());
    BOOST_CHECK(!(*pq)->LoadOrigin(3, CKeyID{}));
}

// A damaged unencrypted wallet whose post-quantum secret does not match its check key is not encrypted: the
// encrypted secret would refuse every unlock, and a failure half-way through encrypting stops the node. A file
// with post-quantum records but without the flag (salvage drops the flags) gets the flag back at load.
BOOST_AUTO_TEST_CASE(PQEncryptRefusesDamagedSecret)
{
    CWallet wallet(m_node.chain.get(), "", CreateMockWalletDatabase());
    wallet.m_pq_lookahead = 1;
    {
        LOCK(wallet.cs_wallet);
        BOOST_REQUIRE(wallet.GetOrCreatePQScriptPubKeyMan());
        BOOST_REQUIRE(WalletBatch(wallet.GetDatabase()).WritePQSecret(CKeyingMaterial(32, 0x42)));
        wallet.UnsetWalletFlag(WALLET_FLAG_PQ_KEYS); // also on disk
    }
    DatabaseOptions options;
    CWallet damaged(m_node.chain.get(), "", DuplicateMockDatabase(wallet.GetDatabase(), options));
    damaged.m_pq_lookahead = 1;
    BOOST_REQUIRE(damaged.LoadWallet() == DBErrors::LOAD_OK);
    BOOST_CHECK(damaged.IsWalletFlagSet(WALLET_FLAG_PQ_KEYS));
    std::string error;
    BOOST_CHECK(!damaged.CheckPQCanEncrypt(error));
    BOOST_CHECK(error.find("does not match its check key") != std::string::npos);
    BOOST_CHECK(!damaged.EncryptWallet(SecureString{"pass"}));
    BOOST_CHECK(!damaged.IsCrypted());

    // The intact wallet can be encrypted.
    error.clear();
    BOOST_CHECK(wallet.CheckPQCanEncrypt(error));
    BOOST_CHECK(error.empty());
}

// A change address reserved for a transaction is recorded as used only when it is kept; a returned one is
// handed out again. Otherwise every transaction built (fee quotes, sends without change, the alternative built
// for avoid-partial-spends) would use up a change index.
BOOST_AUTO_TEST_CASE(PQChangeReservation)
{
    CWallet wallet(m_node.chain.get(), "", CreateMockWalletDatabase());
    wallet.m_pq_lookahead = 3;
    LOCK(wallet.cs_wallet);
    auto created = wallet.GetOrCreatePQScriptPubKeyMan();
    BOOST_REQUIRE(created);
    PQScriptPubKeyMan* pq = *created;
    const auto next_change = [&] {
        CKeyingMaterial secret;
        slhdsa::PublicKey check;
        uint32_t next_receive, next_change;
        BOOST_REQUIRE(pq->ExportSecret(secret, check, next_receive, next_change));
        BOOST_CHECK_EQUAL(next_receive, 0U); // the receive account is not touched
        return next_change;
    };
    BOOST_CHECK_EQUAL(next_change(), 0U);

    int64_t ia, ib, ic, id;
    CKeyPool keypool;
    const auto a = pq->GetReservedDestination(OutputType::BECH32, true, ia, keypool);
    const auto b = pq->GetReservedDestination(OutputType::BECH32, true, ib, keypool);
    BOOST_REQUIRE(a && b);
    BOOST_CHECK(!(*a == *b)); // two transactions being built at once get different addresses
    BOOST_CHECK_EQUAL(next_change(), 0U);

    // Returned: nothing is recorded, and the address is handed out again.
    pq->ReturnDestination(ia, KeyPurpose::INTERNAL, *a);
    BOOST_CHECK_EQUAL(next_change(), 0U);
    const auto c = pq->GetReservedDestination(OutputType::BECH32, true, ic, keypool);
    BOOST_REQUIRE(c);
    BOOST_CHECK(*c == *a);

    // Kept: recorded as used (with every index below it), never handed out again.
    pq->KeepDestination(ib, OutputType::BECH32);
    BOOST_CHECK_EQUAL(next_change(), 2U);
    pq->ReturnDestination(ic, KeyPurpose::INTERNAL, *c); // below the next index now: nothing changes
    BOOST_CHECK_EQUAL(next_change(), 2U);
    const auto d = pq->GetReservedDestination(OutputType::BECH32, true, id, keypool);
    BOOST_REQUIRE(d);
    BOOST_CHECK(!(*d == *a) && !(*d == *b));
}

// A rescan passes over the same blocks again only if the blocks it scanned had post-quantum addresses in use beyond
// the counters. Addresses handed out meanwhile (getnewaddress, getauxblock, kept change) do not count: on a busy
// wallet they would make the rescan start over again and again.
BOOST_AUTO_TEST_CASE(PQUsedAddressesFoundCountsOnlyAddressesFoundInUse)
{
    CWallet wallet(m_node.chain.get(), "", CreateMockWalletDatabase());
    wallet.m_pq_lookahead = 3;
    LOCK(wallet.cs_wallet);
    auto created = wallet.GetOrCreatePQScriptPubKeyMan();
    BOOST_REQUIRE(created);
    PQScriptPubKeyMan* pq = *created;
    BOOST_CHECK_EQUAL(pq->GetUsedAddressesFound(), 0U);

    // Handed out: the counter moves, the count does not.
    const auto first = pq->GetNewDestination(OutputType::BECH32);
    BOOST_REQUIRE(first);
    int64_t index;
    CKeyPool keypool;
    const auto change = pq->GetReservedDestination(OutputType::BECH32, true, index, keypool);
    BOOST_REQUIRE(change);
    pq->KeepDestination(index, OutputType::BECH32);
    BOOST_CHECK_EQUAL(pq->GetNextIndex(PQScriptPubKeyMan::ACCOUNT_RECEIVE), 1U);
    BOOST_CHECK_EQUAL(pq->GetNextIndex(PQScriptPubKeyMan::ACCOUNT_CHANGE), 1U);
    BOOST_CHECK_EQUAL(pq->GetUsedAddressesFound(), 0U);

    // An address that was handed out already, found in use: nothing new.
    pq->MarkUnusedAddresses(GenericAddress{GetScriptForDestination(*first)});
    BOOST_CHECK_EQUAL(pq->GetUsedAddressesFound(), 0U);

    // An address derived ahead (index 2), found in use: the counter moves past it and the count goes up.
    CKeyingMaterial secret;
    slhdsa::PublicKey check;
    uint32_t next_receive, next_change;
    BOOST_REQUIRE(pq->ExportSecret(secret, check, next_receive, next_change));
    slhdsa::SecretKey sk;
    slhdsa::PublicKey pk;
    BOOST_REQUIRE(p2mr::DeriveKey(secret, PQScriptPubKeyMan::ACCOUNT_RECEIVE, 2, sk, pk));
    const CScript ahead{p2mr::BuildSingleKeyOutput(pk).script_pubkey};
    BOOST_CHECK(pq->MarkUnusedAddresses(GenericAddress{ahead}).size() == 1);
    BOOST_CHECK_EQUAL(pq->GetNextIndex(PQScriptPubKeyMan::ACCOUNT_RECEIVE), 3U);
    BOOST_CHECK_EQUAL(pq->GetUsedAddressesFound(), 1U);
    pq->MarkUnusedAddresses(GenericAddress{ahead}); // found again: nothing new
    BOOST_CHECK_EQUAL(pq->GetUsedAddressesFound(), 1U);
}

// Importing the wallet's own secret with larger counters checks the stored keys the counters move past (they count
// as handed out afterwards, and handed-out keys are never checked again): a damaged one is replaced, and the
// counters, keys and commitment are written together.
BOOST_AUTO_TEST_CASE(PQImportSameSecretChecksStoredKeys)
{
    CWallet wallet(m_node.chain.get(), "", CreateMockWalletDatabase());
    wallet.m_pq_lookahead = 3;
    LOCK(wallet.cs_wallet);
    auto created = wallet.GetOrCreatePQScriptPubKeyMan();
    BOOST_REQUIRE(created);
    PQScriptPubKeyMan* pq = *created;
    CKeyingMaterial secret;
    slhdsa::PublicKey check;
    uint32_t next_receive, next_change;
    BOOST_REQUIRE(pq->ExportSecret(secret, check, next_receive, next_change));
    const auto script_of = [&](uint32_t index) {
        slhdsa::SecretKey sk;
        slhdsa::PublicKey pk;
        BOOST_REQUIRE(p2mr::DeriveKey(secret, PQScriptPubKeyMan::ACCOUNT_RECEIVE, index, sk, pk));
        return p2mr::BuildSingleKeyOutput(pk).script_pubkey;
    };

    // A damaged record of receive key 1 (derived ahead, not handed out), as loaded from a damaged file.
    std::vector<unsigned char> bogus(slhdsa::PUBLIC_KEY_SIZE, 0x5a);
    BOOST_REQUIRE(WalletBatch(wallet.GetDatabase()).WritePQKey(PQScriptPubKeyMan::ACCOUNT_RECEIVE, 1, bogus));
    BOOST_REQUIRE(pq->LoadKey(PQScriptPubKeyMan::ACCOUNT_RECEIVE, 1, bogus));
    slhdsa::PublicKey bogus_pk;
    std::copy(bogus.begin(), bogus.end(), bogus_pk.begin());
    const CScript damaged{p2mr::BuildSingleKeyOutput(bogus_pk).script_pubkey};
    BOOST_CHECK(pq->IsMine(GenericAddress{damaged}) == ISMINE_SPENDABLE);

    // The export knew a later counter: 1 is now below it.
    BOOST_CHECK(!pq->ImportSecret(secret, 2, 0));
    BOOST_CHECK_EQUAL(pq->GetNextIndex(PQScriptPubKeyMan::ACCOUNT_RECEIVE), 2U);
    BOOST_CHECK(pq->IsMine(GenericAddress{damaged}) == ISMINE_NO);
    BOOST_CHECK(pq->IsMine(GenericAddress{script_of(1)}) == ISMINE_SPENDABLE);
    BOOST_CHECK(pq->IsHandedOut(script_of(1)));
    BOOST_CHECK(!pq->NeedsKeysHash()); // the commitment covers the keys as they are now

    // On disk too: a copy of the database loads the repaired key, the counter and a matching commitment.
    DatabaseOptions options;
    CWallet copy(m_node.chain.get(), "", DuplicateMockDatabase(wallet.GetDatabase(), options));
    copy.m_pq_lookahead = 3;
    BOOST_REQUIRE(copy.LoadWallet() == DBErrors::LOAD_OK);
    LOCK(copy.cs_wallet);
    const PQScriptPubKeyMan* loaded = copy.GetPQScriptPubKeyMan();
    BOOST_REQUIRE(loaded);
    BOOST_CHECK_EQUAL(loaded->GetNextIndex(PQScriptPubKeyMan::ACCOUNT_RECEIVE), 2U);
    BOOST_CHECK(loaded->IsMine(GenericAddress{script_of(1)}) == ISMINE_SPENDABLE);
    BOOST_CHECK(loaded->IsMine(GenericAddress{damaged}) == ISMINE_NO);
    BOOST_CHECK(!loaded->NeedsKeysHash());
}

// A need for a rescan that is pending (not recorded yet) survives a rescan that cannot resolve it (one with a stop
// height, or starting past PQHeight: FinishRescan is not called), and is cleared only by one that can.
BOOST_AUTO_TEST_CASE(PQPendingRescanSurvivesPartialRescan)
{
    CWallet wallet(m_node.chain.get(), "", CreateMockWalletDatabase());
    wallet.m_pq_lookahead = 1;
    LOCK(wallet.cs_wallet);
    auto created = wallet.GetOrCreatePQScriptPubKeyMan();
    BOOST_REQUIRE(created);
    PQScriptPubKeyMan* pq = *created;
    BOOST_CHECK(!pq->RescanNeeded());
    pq->MarkRescanPending("test.");
    BOOST_CHECK(pq->RescanNeeded());

    // A partial rescan: started, never finished.
    pq->StartRescan();
    BOOST_CHECK(pq->RescanNeeded());

    // Flagged again during a full rescan: still needed.
    uint64_t token{pq->StartRescan()};
    pq->MarkRescanPending("test again.");
    pq->FinishRescan(0, token);
    BOOST_CHECK(pq->RescanNeeded());

    // The pending need is recorded at the next block; a full rescan clears both.
    pq->RecordRescanIfPending(150);
    BOOST_CHECK(pq->RescanFrom() == 150);
    token = pq->StartRescan();
    pq->FinishRescan(0, token);
    BOOST_CHECK(!pq->RescanNeeded());
    BOOST_CHECK(!pq->RescanFrom());

    // Pending only (not recorded): a full rescan clears it too.
    pq->MarkRescanPending("test.");
    token = pq->StartRescan();
    pq->FinishRescan(0, token);
    BOOST_CHECK(!pq->RescanNeeded());
}

BOOST_AUTO_TEST_SUITE_END()
} // namespace wallet
