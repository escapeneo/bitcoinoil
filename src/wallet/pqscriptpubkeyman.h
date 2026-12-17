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
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace wallet {

/** Where the post-quantum secret of a wallet came from (record "pqorigin"). Only wallets created by the test
 *  builds of 2026-12-04/05 have the record: they derived the secret from the master private key. That is no
 *  longer done (the master public key is not secret against a quantum attacker); such wallets still load and
 *  work, and report the origin as a risk. */
enum class PQSecretOrigin : uint8_t {
    NONE = 0,              //!< fresh entropy (GetStrongRandBytes), or imported with importpqsecret: no record
    DESCRIPTOR_MASTER = 1, //!< (earlier test builds) derived from the master xprv of the wallet's active descriptors
    HD_SEED = 2,           //!< (earlier test builds) derived from the HD seed of a legacy wallet
};

/** BTCOIL-PQ-001: keys and addresses for single-key post-quantum (P2MR + SLH-DSA) outputs.
 *
 *  One 32-byte secret per wallet, from strong randomness, stored like the wallet's other private keys
 *  (encrypted when the wallet is). It is independent of the wallet's master key and of its descriptors, so a
 *  backup made before it was created does not contain it: back up the wallet file again, or exportpqsecret.
 *  Keys are derived with p2mr::DeriveKey(secret, account, index): account 0 for receiving,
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
    //! Largest -pqkeypool (keys derived ahead per account).
    static constexpr uint32_t MAX_LOOKAHEAD = 100000;
    //! Issuance limit: no address is handed out at an index at or above it (GetNewDestination).
    static constexpr uint32_t MAX_ISSUED = uint32_t{1} << 30;
    //! Largest next index of an account in any state the wallet can reach: a used key found in the pool (at most
    //! MAX_LOOKAHEAD keys past the issuance limit) moves the counter past the issuance limit. No key is derived at
    //! or above it (TopUp), so this bounds the counter; importpqsecret and the loaded records accept up to it.
    static constexpr uint32_t MAX_NEXT_INDEX = MAX_ISSUED + MAX_LOOKAHEAD;
    //! Most keys one ImportSecret may derive below the next index of each account (from 0 into a wallet without
    //! these keys, from the current counter into the wallet that holds the secret). Every key is derived at once,
    //! under the wallet's locks, at about 56 ms each: a mistyped counter must not stall or exhaust the node.
    static constexpr uint32_t MAX_IMPORT_NEW_KEYS = 1000000;
    static constexpr uint32_t ACCOUNT_RECEIVE = 0;
    static constexpr uint32_t ACCOUNT_CHANGE = 1;

    PQScriptPubKeyMan(WalletStorage& storage, uint32_t lookahead) : ScriptPubKeyMan(storage), m_lookahead(std::clamp<uint32_t>(lookahead, 1, MAX_LOOKAHEAD)) {}

    //! The id under which the (single) manager is registered in the wallet.
    static uint256 ManagerID();

    //! Create a random secret and the first keys, in one database transaction. Fails if the wallet is locked or
    //! if ANY post-quantum record already exists: an existing secret is never replaced, even with force.
    bool SetupGeneration(bool force = false) override;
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
    //! One exception: before activation (`replace_refused_from` is nullopt: the next block is below PQHeight and
    //! the node is not syncing) a different secret replaces the existing one if it was never used: both next
    //! indexes are 0 and `seen_on_chain` (the caller looked at the wallet's transactions) is false. From
    //! activation on it is refused, with the height in `replace_refused_from`, unless the caller was told to replace
    //! an unused secret explicitly (importpqsecret replace_unused): then it passes nullopt too.
    //! Returns an error, or nullopt on success. The caller rescans.
    std::optional<bilingual_str> ImportSecret(const CKeyingMaterial& secret, uint32_t next_receive, uint32_t next_change, bool seen_on_chain = true, std::optional<int> replace_refused_from = 0);
    //! True if any post-quantum record was loaded or created (complete or not).
    bool HasAnyState() const;
    //! Check the loaded records for consistency. Returns an error description, or nullopt if they are
    //! complete (or if there are none at all).
    std::optional<std::string> ValidateLoadedState() const;

    util::Result<CTxDestination> GetNewDestination(const OutputType type) override;
    //! Reserves the next unused index of the account in memory only: KeepDestination records it as used,
    //! ReturnDestination gives it back (a transaction built without change, or not committed).
    util::Result<CTxDestination> GetReservedDestination(const OutputType type, const bool internal, int64_t& index, CKeyPool& keypool) override;
    void KeepDestination(int64_t index, const OutputType& type) override;
    void ReturnDestination(int64_t index, const KeyPurpose purpose, const CTxDestination& addr) override;
    isminetype IsMine(const GenericAddress& script) const override;
    //! True if `script` is the address of a key this wallet handed out (or found used): its index is below the
    //! account's next index, which is written to the database before an address is handed out. A key that is
    //! only derived ahead (keypool) is IsMine but not handed out.
    bool IsHandedOut(const CScript& script) const;
    bool CheckDecryptionKey(const CKeyingMaterial& master_key, bool accept_no_keys = false) override;
    bool Encrypt(const CKeyingMaterial& master_key, WalletBatch* batch) override;
    /** Whether Encrypt can succeed and leave a wallet that unlocks: no encrypted secret in an unencrypted wallet
     *  (Encrypt would fail half-way, which stops the node), and the secret matches its check key (an encrypted
     *  secret that does not would refuse every unlock). Also repairs stored unissued public keys, as TopUp does. */
    bool CheckCanEncrypt(std::string& error);
    //! Derive keys up to `size` (or the lookahead if 0) past the next index of each account. Needs the
    //! secret: fails while the wallet is locked.
    bool TopUp(unsigned int size = 0) override;
    //! Number of unused keys kept ahead of each account's next index.
    uint32_t GetLookahead() const { return m_lookahead; }
    //! True if keys could not be derived ahead because the wallet was locked (so a rescan may miss coins).
    bool TopUpBlockedByLock() const;
    //! True if P2MR coins may be missing until a rescan: a used address was found (by a block or a rescan) while the
    //! wallet was locked and the keys after it could not be derived, or the wallet processed blocks past PQHeight
    //! while locked with no unused key left in an account. Pending (in memory) until a block at or past PQHeight
    //! is processed, then recorded (record "pqrescan", with the height to rescan from) so that it survives a
    //! restart after the wallet's locator has moved on.
    bool RescanNeeded() const;
    //! The block at which the need was recorded (the first such block seen locked), if any. A rescan that clears it
    //! must still start at or below PQHeight: payments in earlier blocks to keys beyond the stored ones (which an
    //! unlocked wallet would have derived) were missed too.
    std::optional<int> RescanFrom() const;
    //! Set the pending flag (see RescanNeeded).
    void MarkRescanPending(const std::string& reason);
    //! If the flag is pending, record it with `height` (the lowest recorded height is kept).
    void RecordRescanIfPending(int height);
    //! Called when a rescan starts with the wallet unlocked (it can derive keys as it goes): returns a token for
    //! FinishRescan. A pending flag is left as it is: the rescan may turn out partial.
    uint64_t StartRescan();
    //! Called when a rescan that started unlocked completed successfully, with no stop height, from at or below
    //! PQHeight, and with the wallet unlocked at the end (the caller checks these): the pending flag and the record
    //! are cleared if nothing was flagged during the scan.
    void FinishRescan(int start_height, uint64_t token);
    void LoadRescanFrom(int from_height);
    std::vector<WalletDestination> MarkUnusedAddresses(const GenericAddress& script) override;
    //! How many times MarkUnusedAddresses found an address in use at or past its account's next index (and so moved
    //! the counter and derived keys after it). A rescan compares it before and after each block it processes.
    uint64_t GetUsedAddressesFound() const;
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
    bool m_rescan_needed GUARDED_BY(cs_pq){false};      //!< pending, not recorded yet
    std::optional<int> m_rescan_from GUARDED_BY(cs_pq); //!< recorded ("pqrescan")
    uint64_t m_rescan_epoch GUARDED_BY(cs_pq){0};       //!< counts MarkRescanPending calls
    uint64_t m_used_found GUARDED_BY(cs_pq){0};         //!< see GetUsedAddressesFound
    //! Commitment to the stored public keys and the encrypted secret (record "pqkeyshash"), written whenever they
    //! were derived or checked with the secret. A locked wallet, which cannot re-derive them or decrypt the
    //! secret, hands out an address only if the stored records still match it.
    uint256 m_loaded_keys_hash GUARDED_BY(cs_pq);
    bool m_have_keys_hash GUARDED_BY(cs_pq){false};
    bool m_keys_authentic GUARDED_BY(cs_pq){false};
    //! v2 (current) also covers the encrypted secret; v1 is the round-3 format, accepted while locked.
    uint256 ComputeKeysHash(bool v2 = true) const EXCLUSIVE_LOCKS_REQUIRED(cs_pq);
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
    //! Indexes at or after m_next handed out by GetReservedDestination, not kept or returned yet (memory only).
    std::set<uint32_t> m_reserved[2] GUARDED_BY(cs_pq);
    PQSecretOrigin m_origin GUARDED_BY(cs_pq){PQSecretOrigin::NONE};
    CKeyID m_origin_master_id GUARDED_BY(cs_pq);

    uint256 SecretIV() const EXCLUSIVE_LOCKS_REQUIRED(cs_pq);
    bool GetSecret(CKeyingMaterial& secret) const EXCLUSIVE_LOCKS_REQUIRED(cs_pq);
    void AddKey(uint32_t account, uint32_t index, const slhdsa::PublicKey& pubkey) EXCLUSIVE_LOCKS_REQUIRED(cs_pq);
    //! Re-derive the check key and every stored key that has not been handed out yet, and replace any that
    //! does not match (a corrupted record must never become an address). Returns false if the secret
    //! itself does not match the check key.
    bool VerifyUnissuedKeys(const CKeyingMaterial& secret, WalletBatch& batch) EXCLUSIVE_LOCKS_REQUIRED(cs_pq);
    //! reserve: do not record the index as used, only hold it in m_reserved until it is kept or returned.
    util::Result<CTxDestination> NextDestination(uint32_t account, uint32_t* index_out = nullptr, bool reserve = false) EXCLUSIVE_LOCKS_REQUIRED(cs_pq);
    //! Record index as used (the next index becomes index + 1, if that is higher). Returns false on a write error,
    //! in which case the index stays reserved, so that this session does not hand it out again.
    bool MarkIndexUsed(uint32_t account, uint32_t index) EXCLUSIVE_LOCKS_REQUIRED(cs_pq);
    //! replace: erase the existing records (keys and origin) in the same transaction (only for the exception of
    //! ImportSecret).
    bool SetupFromSecret(const CKeyingMaterial& secret, uint32_t next_receive, uint32_t next_change, bool replace = false) EXCLUSIVE_LOCKS_REQUIRED(cs_pq);
};

} // namespace wallet

#endif // BITCOINOIL_WALLET_PQSCRIPTPUBKEYMAN_H
