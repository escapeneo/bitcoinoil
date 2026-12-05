// Copyright (c) 2026 The BitcoinOil developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOINOIL_WALLET_PQSCRIPTPUBKEYMAN_H
#define BITCOINOIL_WALLET_PQSCRIPTPUBKEYMAN_H

#include <crypto/slhdsa.h>
#include <script/p2mr.h>
#include <wallet/scriptpubkeyman.h>

#include <algorithm>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace wallet {

/** Where the post-quantum secret of a wallet came from (record "pqorigin"). */
enum class PQSecretOrigin : uint8_t {
    NONE = 0,              //!< fresh entropy, or imported with importpqsecret (wallets of earlier test builds have no record)
    DESCRIPTOR_MASTER = 1, //!< derived from the master xprv of the wallet's active descriptors
    HD_SEED = 2,           //!< derived from the HD seed of a legacy wallet
};

/** BTCOIL-PQ-001: keys and addresses for single-key post-quantum (P2MR + SLH-DSA) outputs.
 *
 *  One 32-byte secret per wallet. When the wallet has a master private key (descriptor wallets: the master
 *  xprv of the active descriptors; legacy wallets: the HD seed), the secret is derived from it with
 *  DeriveSecretFromMaster, so a backup of the descriptors or of the seed restores it. Otherwise it is fresh
 *  entropy. Keys are derived with p2mr::DeriveKey(secret, account, index): account 0 for receiving,
 *  account 1 for change.
 *
 *  The public key of every derived index is stored, so addresses can be recognised and handed out while
 *  the wallet is locked. Deriving new keys and signing need the secret.
 */
class PQScriptPubKeyMan : public ScriptPubKeyMan
{
public:
    //! Default number of unused keys kept derived ahead of the next index, per account (-pqkeypool). Key
    //! generation costs about 56 ms per key, so keys are derived in parallel (see DerivePubKeys).
    static constexpr uint32_t DEFAULT_LOOKAHEAD = 100;
    static constexpr uint32_t ACCOUNT_RECEIVE = 0;
    static constexpr uint32_t ACCOUNT_CHANGE = 1;

    PQScriptPubKeyMan(WalletStorage& storage, uint32_t lookahead) : ScriptPubKeyMan(storage), m_lookahead(std::max<uint32_t>(lookahead, 1)) {}

    //! The id under which the (single) manager is registered in the wallet.
    static uint256 ManagerID();

    //! Create a random secret and the first keys, in one database transaction. Fails if the wallet is locked or
    //! if ANY post-quantum record already exists: an existing secret is never replaced, even with force.
    bool SetupGeneration(bool force = false) override;
    //! Like SetupGeneration, with a secret derived from the wallet's master private key material. The origin
    //! (kind and the id of the master public key) is stored with it.
    bool SetupDerived(const CKeyingMaterial& secret, PQSecretOrigin origin, const CKeyID& master_id);
    //! Replace a secret derived from an earlier master key by one derived from the current master key, after
    //! encryptwallet replaced it. Only if the existing secret was derived (origin recorded) and never handed out
    //! an address (both next indexes 0); the caller also checks that none of its keys appears in a wallet
    //! transaction. The old records go in the same database transaction as the new ones are written.
    bool ReplaceUnusedDerived(const CKeyingMaterial& secret, PQSecretOrigin origin, const CKeyID& master_id);
    //! The post-quantum secret for a master private key: HMAC-SHA512 keyed with "BTCO-PQ-SLHDSA-v1" over
    //! "wallet secret" || origin byte || material, first 32 bytes. `material` is chain code || private key of
    //! the master xprv (DESCRIPTOR_MASTER) or the 32-byte HD seed key (HD_SEED).
    static CKeyingMaterial DeriveSecretFromMaster(PQSecretOrigin origin, Span<const unsigned char> material);
    //! Where the secret came from, and the id of the master public key it was derived from (if any).
    PQSecretOrigin GetOrigin(CKeyID* master_id = nullptr) const;
    bool IsSetUp() const;
    //! The secret (wallet must be unlocked), the check key and the next index of each account. Fails if the
    //! secret does not derive the check key: a damaged record must never pass as a backup.
    bool ExportSecret(CKeyingMaterial& secret, slhdsa::PublicKey& check_pubkey, uint32_t& next_receive, uint32_t& next_change) const;
    //! Short identifier of a secret: the first 4 bytes of the hash of its check key (the key of 0/0), in hex.
    //! exportpqsecret reports it; importpqsecret refuses a secret that does not have it (a typo, another wallet).
    static std::optional<std::string> Fingerprint(const CKeyingMaterial& secret);
    static std::string FingerprintOfCheckKey(const slhdsa::PublicKey& check_pubkey);
    //! Import a secret exported by ExportSecret. Into a manager without post-quantum records: set it up with that
    //! secret, deriving every key below the next indexes and the lookahead after them. Into a manager that has
    //! records: only the same secret (by check key) is accepted; the next indexes move forward if larger.
    //! One exception: a secret that was derived from the wallet's master key (not imported, not random) is
    //! replaced if it was never used: both next indexes are 0 and `seen_on_chain` (the caller looked at the
    //! wallet's transactions) is false. This is the restore of a wallet that was encrypted after it got its keys:
    //! importdescriptors derives keys from the new master, importpqsecret brings the old secret.
    //! Returns an error, or nullopt on success. The caller rescans.
    std::optional<bilingual_str> ImportSecret(const CKeyingMaterial& secret, uint32_t next_receive, uint32_t next_change, bool seen_on_chain = true);
    //! True if any post-quantum record was loaded or created (complete or not).
    bool HasAnyState() const;
    //! Check the loaded records for consistency. Returns an error description, or nullopt if they are
    //! complete (or if there are none at all).
    std::optional<std::string> ValidateLoadedState() const;

    util::Result<CTxDestination> GetNewDestination(const OutputType type) override;
    util::Result<CTxDestination> GetReservedDestination(const OutputType type, const bool internal, int64_t& index, CKeyPool& keypool) override;
    isminetype IsMine(const GenericAddress& script) const override;
    bool CheckDecryptionKey(const CKeyingMaterial& master_key, bool accept_no_keys = false) override;
    bool Encrypt(const CKeyingMaterial& master_key, WalletBatch* batch) override;
    //! Derive keys up to `size` (or the lookahead if 0) past the next index of each account. Needs the
    //! secret: fails while the wallet is locked.
    bool TopUp(unsigned int size = 0) override;
    //! Number of unused keys kept ahead of each account's next index.
    uint32_t GetLookahead() const { return m_lookahead; }
    //! True if keys could not be derived ahead because the wallet was locked (so a rescan may miss coins).
    bool TopUpBlockedByLock() const;
    //! True if a used address was found (by a block or a rescan) while the wallet was locked and the keys after it
    //! could not be derived: coins on later addresses may be missing until the wallet is unlocked and rescanned.
    bool RescanNeeded() const;
    //! Called when a rescan starts with the wallet unlocked (it can derive keys as it goes).
    void ClearRescanNeeded();
    std::vector<WalletDestination> MarkUnusedAddresses(const GenericAddress& script) override;
    bool CanGetAddresses(const KeyPurpose purpose) const override;
    bool HavePrivateKeys() const override { return IsSetUp(); }
    unsigned int GetKeyPoolSize() const override;
    //! Keys derived ahead of the next index of one account (addresses it can hand out while locked).
    unsigned int GetUnusedKeys(uint32_t account) const;
    std::unique_ptr<SigningProvider> GetSolvingProvider(const GenericAddress& dest_addr) const override;
    bool CanProvide(const GenericAddress& dest_addr, SignatureData& sigdata) override;
    //! P2MR inputs of a PSBT are signed in PSBTFiller::SignScriptInputs, which sees the previous output of
    //! every input. Contribute nothing here, and do not fail: the wallet asks every manager, also for
    //! transactions that have no post-quantum input.
    TransactionError FillPSBT(PartiallySignedTransaction&, const PrecomputedTransactionData&, int = SIGHASH_DEFAULT, bool = true, bool = false, int* n_signed = nullptr, bool = true) const override
    {
        if (n_signed) *n_signed = 0;
        return TransactionError::OK;
    }
    uint256 GetID() const override { return ManagerID(); }
    std::unordered_set<GenericAddress, SaltedGenericAddressHasher> GetScriptPubKeys() const override;

    /** Sign every input of tx that spends one of this manager's outputs. spent_outputs holds the previous
     *  output of every input. Returns the number of inputs signed; failures are reported in input_errors. */
    int SignInputs(CMutableTransaction& tx, const std::vector<CTxOut>& spent_outputs, std::map<int, bilingual_str>& input_errors) const;

    //! Next index that will be handed out for an account.
    uint32_t GetNextIndex(uint32_t account) const;

    // Loading from the wallet database.
    bool LoadSecret(const std::vector<unsigned char>& secret);
    bool LoadCryptedSecret(const std::vector<unsigned char>& crypted_secret);
    bool LoadCheckPubKey(const std::vector<unsigned char>& pubkey);
    bool LoadKey(uint32_t account, uint32_t index, const std::vector<unsigned char>& pubkey);
    bool LoadNextIndex(uint32_t account, uint32_t next);
    bool LoadOrigin(uint8_t origin, const CKeyID& master_id);
    void LoadKeysHash(const uint256& hash);
    //! True for wallets set up without the commitment to their keys (rc2 test build): it is written at the next
    //! unlock (TopUp).
    bool NeedsKeysHash() const;

private:
    const uint32_t m_lookahead;
    mutable RecursiveMutex cs_pq;
    bool m_topup_blocked_by_lock GUARDED_BY(cs_pq){false};
    bool m_rescan_needed GUARDED_BY(cs_pq){false};
    //! Commitment to the stored public keys (record "pqkeyshash"), written whenever they were derived or checked
    //! with the secret. A locked wallet, which cannot re-derive them, hands out an address only if the stored
    //! keys still match it.
    uint256 m_loaded_keys_hash GUARDED_BY(cs_pq);
    bool m_have_keys_hash GUARDED_BY(cs_pq){false};
    bool m_keys_authentic GUARDED_BY(cs_pq){false};
    uint256 ComputeKeysHash() const EXCLUSIVE_LOCKS_REQUIRED(cs_pq);
    bool WriteKeysHash(WalletBatch& batch) EXCLUSIVE_LOCKS_REQUIRED(cs_pq);
    CKeyingMaterial m_secret GUARDED_BY(cs_pq);                    //!< plaintext secret (unencrypted wallets)
    std::vector<unsigned char> m_crypted_secret GUARDED_BY(cs_pq); //!< encrypted secret (encrypted wallets)
    slhdsa::PublicKey m_check_pubkey GUARDED_BY(cs_pq){};          //!< public key of (0, 0): identifies the secret
    bool m_have_check_pubkey GUARDED_BY(cs_pq){false};
    bool m_decryption_checked GUARDED_BY(cs_pq){false};
    //! Whether the stored public keys that have not been handed out yet were re-derived and compared.
    bool m_unissued_keys_verified GUARDED_BY(cs_pq){false};
    std::map<std::pair<uint32_t, uint32_t>, slhdsa::PublicKey> m_keys GUARDED_BY(cs_pq);
    std::map<CScript, std::pair<uint32_t, uint32_t>> m_scripts GUARDED_BY(cs_pq);
    uint32_t m_next[2] GUARDED_BY(cs_pq){0, 0};
    PQSecretOrigin m_origin GUARDED_BY(cs_pq){PQSecretOrigin::NONE};
    CKeyID m_origin_master_id GUARDED_BY(cs_pq);

    uint256 SecretIV() const EXCLUSIVE_LOCKS_REQUIRED(cs_pq);
    bool GetSecret(CKeyingMaterial& secret) const EXCLUSIVE_LOCKS_REQUIRED(cs_pq);
    void AddKey(uint32_t account, uint32_t index, const slhdsa::PublicKey& pubkey) EXCLUSIVE_LOCKS_REQUIRED(cs_pq);
    //! Re-derive the check key and every stored key that has not been handed out yet, and replace any that
    //! does not match (a corrupted record must never become an address). Returns false if the secret
    //! itself does not match the check key.
    bool VerifyUnissuedKeys(const CKeyingMaterial& secret, WalletBatch& batch) EXCLUSIVE_LOCKS_REQUIRED(cs_pq);
    util::Result<CTxDestination> NextDestination(uint32_t account, uint32_t* index_out = nullptr) EXCLUSIVE_LOCKS_REQUIRED(cs_pq);
    //! replace: erase the existing records in the same transaction (only for the exceptions of ImportSecret and
    //! ReplaceUnusedDerived).
    bool SetupFromSecret(const CKeyingMaterial& secret, uint32_t next_receive, uint32_t next_change,
                         PQSecretOrigin origin = PQSecretOrigin::NONE, const CKeyID& master_id = {}, bool replace = false) EXCLUSIVE_LOCKS_REQUIRED(cs_pq);
};

} // namespace wallet

#endif // BITCOINOIL_WALLET_PQSCRIPTPUBKEYMAN_H
