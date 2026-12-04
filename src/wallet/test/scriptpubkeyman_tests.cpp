// Copyright (c) 2020-2021 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <key.h>
#include <key_io.h>
#include <script/descriptor.h>
#include <script/standard.h>
#include <test/util/setup_common.h>
#include <util/strencodings.h>
#include <wallet/pqscriptpubkeyman.h>
#include <wallet/scriptpubkeyman.h>
#include <wallet/wallet.h>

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

// BTCOIL-PQ-001: the post-quantum secret is derived from the master private key material of the wallet.
BOOST_AUTO_TEST_CASE(PQSecretFromMaster)
{
    // Vectors computed independently (Python hmac/hashlib):
    //   HMAC-SHA512("BTCO-PQ-SLHDSA-v1", "wallet secret" || origin || material)[0:32]
    std::vector<unsigned char> material(64);
    for (size_t i = 0; i < material.size(); ++i) material[i] = i;
    BOOST_CHECK_EQUAL(HexStr(PQScriptPubKeyMan::DeriveSecretFromMaster(PQSecretOrigin::DESCRIPTOR_MASTER, material)),
                      "7c4c19049dc39b91fc4b16cc8e6c03d724e90809d37fd8c137cf542b5007b168");
    material.resize(32);
    BOOST_CHECK_EQUAL(HexStr(PQScriptPubKeyMan::DeriveSecretFromMaster(PQSecretOrigin::HD_SEED, material)),
                      "720603a8152fbb6abf1a16cd2e7e126e0edd9b75ab376de3d9159fde54187769");

    CExtKey master;
    std::array<std::byte, 32> seed;
    for (size_t i = 0; i < seed.size(); ++i) seed[i] = std::byte(0x40 + i);
    master.SetSeed(seed);

    // Descriptor wallet: the root xprv of the active receive descriptor (m/84h/...), chain code || key.
    {
        CWallet wallet(m_node.chain.get(), "", CreateMockWalletDatabase());
        LOCK(wallet.cs_wallet);
        wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
        wallet.SetupDescriptorScriptPubKeyMans(master, std::nullopt);
        const auto with_material = wallet.GetPQMasterKey(/*material=*/true);
        BOOST_REQUIRE(with_material);
        BOOST_CHECK(with_material->origin == PQSecretOrigin::DESCRIPTOR_MASTER);
        BOOST_CHECK(with_material->id == master.key.GetPubKey().GetID());
        std::vector<unsigned char> expected(master.chaincode.begin(), master.chaincode.end());
        expected.insert(expected.end(), master.key.begin(), master.key.end());
        BOOST_CHECK(std::equal(with_material->material.begin(), with_material->material.end(), expected.begin(), expected.end()));
        // Without the private key material (as for a locked wallet), the same master is identified.
        const auto public_only = wallet.GetPQMasterKey(/*material=*/false);
        BOOST_REQUIRE(public_only);
        BOOST_CHECK(public_only->id == with_material->id);
        BOOST_CHECK(public_only->material.empty());
    }
    // A root whose first step is not hardened does not qualify: an exposed child key and the chain code would
    // lead back to it.
    {
        CWallet wallet(m_node.chain.get(), "", CreateMockWalletDatabase());
        LOCK(wallet.cs_wallet);
        wallet.SetWalletFlag(WALLET_FLAG_DESCRIPTORS);
        FlatSigningProvider keys;
        std::string error;
        auto desc = Parse("wpkh(" + EncodeExtKey(master) + "/0/*)", keys, error, /*require_checksum=*/false);
        BOOST_REQUIRE_MESSAGE(desc, error);
        WalletDescriptor w_desc(std::move(desc), 0, 0, 10, 0);
        ScriptPubKeyMan* spkm = wallet.AddWalletDescriptor(w_desc, keys, "", false);
        BOOST_REQUIRE(spkm);
        wallet.AddActiveScriptPubKeyMan(spkm->GetID(), OutputType::BECH32, /*internal=*/false);
        BOOST_CHECK(!wallet.GetPQMasterKey(/*material=*/true));
        BOOST_CHECK(!wallet.GetPQMasterKey(/*material=*/false));
    }
    // Legacy wallet: the HD seed.
    {
        CWallet wallet(m_node.chain.get(), "", CreateMockWalletDatabase());
        LOCK(wallet.cs_wallet);
        LegacyScriptPubKeyMan& legacy = *wallet.GetOrCreateLegacyScriptPubKeyMan();
        CKey seed_key;
        seed_key.Set(material.begin(), material.end(), true);
        legacy.SetHDSeed(legacy.DeriveNewSeed(seed_key));
        const auto with_material = wallet.GetPQMasterKey(/*material=*/true);
        BOOST_REQUIRE(with_material);
        BOOST_CHECK(with_material->origin == PQSecretOrigin::HD_SEED);
        BOOST_CHECK(with_material->id == seed_key.GetPubKey().GetID());
        BOOST_CHECK(std::equal(with_material->material.begin(), with_material->material.end(), material.begin(), material.end()));
    }
}

BOOST_AUTO_TEST_SUITE_END()
} // namespace wallet
