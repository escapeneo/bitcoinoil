// Copyright (c) 2026 The BitcoinOil developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <wallet/pqscriptpubkeyman.h>

#include <hash.h>
#include <logging.h>
#include <random.h>
#include <script/signingprovider.h>
#include <script/standard.h>
#include <support/cleanse.h>
#include <util/strencodings.h>
#include <util/translation.h>
#include <wallet/crypter.h>
#include <wallet/walletdb.h>

#include <algorithm>
#include <atomic>
#include <limits>
#include <thread>

namespace wallet {

namespace {
constexpr size_t SECRET_SIZE = 32;

slhdsa::PublicKey ToPubKey(const std::vector<unsigned char>& v)
{
    slhdsa::PublicKey pk{};
    std::copy(v.begin(), v.end(), pk.begin());
    return pk;
}

using KeyId = std::pair<uint32_t, uint32_t>;

/** The commitment to the stored post-quantum records (record "pqkeyshash"): the check key, every (account, index,
 *  public key) in order and, from version 2 on, a hash of the encrypted secret (or a marker for a plaintext one),
 *  so that a damaged ciphertext is noticed by a locked wallet too. Version 1 (round 3 test build) had no secret. */
uint256 KeysCommitment(const slhdsa::PublicKey& check, const std::map<KeyId, slhdsa::PublicKey>& keys, const std::vector<unsigned char>& crypted, bool v2)
{
    HashWriter hasher{};
    hasher << std::string{v2 ? "BitcoinOil post-quantum key records v2" : "BitcoinOil post-quantum key records"};
    hasher.write(MakeByteSpan(check));
    for (const auto& [id, pk] : keys) { // ordered by (account, index)
        hasher << id.first << id.second;
        hasher.write(MakeByteSpan(pk));
    }
    if (v2) {
        hasher << uint8_t{crypted.empty() ? uint8_t{0} : uint8_t{1}};
        if (!crypted.empty()) hasher << Hash(crypted);
    }
    return hasher.GetSHA256();
}

/** Derive the public keys of `ids`. SLH-DSA key generation costs about 56 ms per key, so a lookahead of 100
 *  keys per account would take over 10 s on one core: use up to 8 threads. p2mr::DeriveKey is a pure function
 *  of its arguments. Returns false if any derivation failed. */
bool DerivePubKeys(const CKeyingMaterial& secret, const std::vector<KeyId>& ids, std::vector<slhdsa::PublicKey>& out)
{
    out.assign(ids.size(), slhdsa::PublicKey{});
    if (ids.empty()) return true;
    std::atomic<bool> ok{true};
    const size_t workers = std::min<size_t>(std::clamp<unsigned>(std::thread::hardware_concurrency(), 1, 8), (ids.size() + 3) / 4);
    auto work = [&](size_t first, size_t step) {
        for (size_t i = first; i < ids.size(); i += step) {
            slhdsa::SecretKey sk;
            slhdsa::PublicKey pk;
            if (!p2mr::DeriveKey(secret, ids[i].first, ids[i].second, sk, pk)) ok = false;
            memory_cleanse(sk.data(), sk.size());
            out[i] = pk;
        }
    };
    std::vector<std::thread> threads;
    size_t started{1};
    for (size_t w = 1; w < workers; ++w) {
        try {
            threads.emplace_back(work, w, workers);
            ++started;
        } catch (const std::system_error&) {
            break; // no more threads available: the remaining indexes are derived below
        }
    }
    work(0, workers);
    for (auto& t : threads) t.join();
    // Indexes assigned to workers that could not be started.
    for (size_t w = started; w < workers; ++w) work(w, workers);
    return ok;
}
} // namespace

uint256 PQScriptPubKeyMan::ManagerID()
{
    return (HashWriter{} << std::string{"BitcoinOil post-quantum ScriptPubKeyMan"}).GetSHA256();
}

bool PQScriptPubKeyMan::IsSetUp() const
{
    LOCK(cs_pq);
    return m_have_check_pubkey && (!m_secret.empty() || !m_crypted_secret.empty());
}

uint256 PQScriptPubKeyMan::SecretIV() const
{
    return Hash(m_check_pubkey);
}

bool PQScriptPubKeyMan::GetSecret(CKeyingMaterial& secret) const
{
    if (!m_secret.empty()) {
        secret = m_secret;
        return true;
    }
    if (m_crypted_secret.empty() || m_storage.IsLocked()) return false;
    return DecryptSecret(m_storage.GetEncryptionKey(), m_crypted_secret, SecretIV(), secret) && secret.size() == SECRET_SIZE;
}

void PQScriptPubKeyMan::AddKey(uint32_t account, uint32_t index, const slhdsa::PublicKey& pubkey)
{
    m_keys[{account, index}] = pubkey;
    m_scripts[p2mr::BuildSingleKeyOutput(pubkey).script_pubkey] = {account, index};
}

bool PQScriptPubKeyMan::HasAnyState() const
{
    LOCK(cs_pq);
    return m_have_check_pubkey || !m_secret.empty() || !m_crypted_secret.empty() || !m_keys.empty() || m_next[0] != 0 || m_next[1] != 0;
}

std::optional<std::string> PQScriptPubKeyMan::ValidateLoadedState() const
{
    LOCK(cs_pq);
    if (!HasAnyState()) return std::nullopt;
    if (!m_have_check_pubkey) return "the post-quantum check key record is missing";
    if (m_secret.empty() && m_crypted_secret.empty()) return "the post-quantum secret record is missing";
    if (!m_secret.empty() && !m_crypted_secret.empty()) return "both a plaintext and an encrypted post-quantum secret are present";
    const auto first = m_keys.find({ACCOUNT_RECEIVE, 0});
    if (first != m_keys.end() && first->second != m_check_pubkey) return "the first post-quantum key does not match the check key";
    for (uint32_t account : {ACCOUNT_RECEIVE, ACCOUNT_CHANGE}) {
        // Every index that was handed out must have its public key, or its coins would not be recognised.
        for (uint32_t index = 0; index < m_next[account]; ++index) {
            if (!m_keys.count({account, index})) return "the public key of a post-quantum address that was handed out is missing";
        }
    }
    return std::nullopt;
}

bool PQScriptPubKeyMan::SetupGeneration(bool)
{
    LOCK(cs_pq);
    CKeyingMaterial secret(SECRET_SIZE);
    GetStrongRandBytes(secret);
    return SetupFromSecret(secret, 0, 0);
}

PQSecretOrigin PQScriptPubKeyMan::GetOrigin(CKeyID* master_id) const
{
    LOCK(cs_pq);
    if (master_id) *master_id = m_origin_master_id;
    return m_origin;
}

bool PQScriptPubKeyMan::LoadOrigin(uint8_t origin, const CKeyID& master_id)
{
    LOCK(cs_pq);
    if (origin != static_cast<uint8_t>(PQSecretOrigin::DESCRIPTOR_MASTER) && origin != static_cast<uint8_t>(PQSecretOrigin::HD_SEED)) return false;
    m_origin = static_cast<PQSecretOrigin>(origin);
    m_origin_master_id = master_id;
    return true;
}

// The counters and the keys derived ahead of them stay far from the end of the index range.
static_assert(uint64_t{PQScriptPubKeyMan::MAX_NEXT_INDEX} + PQScriptPubKeyMan::MAX_LOOKAHEAD < std::numeric_limits<uint32_t>::max());

bool PQScriptPubKeyMan::SetupFromSecret(const CKeyingMaterial& secret, uint32_t next_receive, uint32_t next_change, bool replace)
{
    // Never generate over existing records: a secret that exists, even with other records missing or
    // damaged, may still be needed to recover funds. (ImportSecret's exception passes `replace`.)
    if (HasAnyState() != replace) return false;
    if (secret.size() != SECRET_SIZE) return false;
    if (m_storage.IsWalletFlagSet(WALLET_FLAG_DISABLE_PRIVATE_KEYS)) return false;
    if (m_storage.HasEncryptionKeys() && m_storage.IsLocked()) return false;
    const uint32_t next[2]{next_receive, next_change};
    for (uint32_t n : next) {
        if (n > MAX_NEXT_INDEX) return false;
    }

    // Every index below the next one (handed out) and the lookahead after it (never at or past MAX_NEXT_INDEX).
    std::vector<KeyId> ids;
    for (uint32_t account : {ACCOUNT_RECEIVE, ACCOUNT_CHANGE}) {
        const uint32_t end{std::min<uint32_t>(next[account] + m_lookahead, MAX_NEXT_INDEX)};
        for (uint32_t index = 0; index < std::max(end, next[account]); ++index) ids.emplace_back(account, index);
    }
    std::vector<slhdsa::PublicKey> pubkeys;
    if (!DerivePubKeys(secret, ids, pubkeys)) return false;
    const slhdsa::PublicKey check = pubkeys.front(); // (ACCOUNT_RECEIVE, 0)
    std::vector<std::pair<KeyId, slhdsa::PublicKey>> keys;
    for (size_t i = 0; i < ids.size(); ++i) keys.emplace_back(ids[i], pubkeys[i]);
    const uint256 iv = Hash(check);
    std::vector<unsigned char> crypted;
    if (m_storage.HasEncryptionKeys() && !EncryptSecret(m_storage.GetEncryptionKey(), secret, iv, crypted)) return false;

    // One transaction: either the whole initial state is on disk, or none of it.
    WalletBatch batch(m_storage.GetDatabase());
    if (!batch.TxnBegin()) return false;
    bool ok{true};
    if (replace) {
        for (const auto& [id, pk] : m_keys) ok = ok && batch.ErasePQKey(id.first, id.second);
        ok = ok && batch.ErasePQOrigin();
    }
    ok = ok && batch.WritePQCheckPubKey(std::vector<unsigned char>(check.begin(), check.end()));
    ok = ok && (crypted.empty() ? batch.WritePQSecret(secret) : batch.WritePQCryptedSecret(crypted));
    for (const auto& [id, pk] : keys) {
        ok = ok && batch.WritePQKey(id.first, id.second, std::vector<unsigned char>(pk.begin(), pk.end()));
    }
    ok = ok && batch.WritePQNextIndex(ACCOUNT_RECEIVE, next[ACCOUNT_RECEIVE]) && batch.WritePQNextIndex(ACCOUNT_CHANGE, next[ACCOUNT_CHANGE]);
    // Commitment to exactly these keys and this encrypted secret (see ComputeKeysHash), so that a locked wallet
    // can hand them out. Kept in memory only once it is on disk.
    const std::map<KeyId, slhdsa::PublicKey> ordered(keys.begin(), keys.end());
    const uint256 keys_hash{KeysCommitment(check, ordered, crypted, /*v2=*/true)};
    ok = ok && batch.WritePQKeysHash(keys_hash);
    if (!ok) {
        batch.TxnAbort();
        return false;
    }
    if (!batch.TxnCommit()) return false;
    m_loaded_keys_hash = keys_hash;
    m_have_keys_hash = true;

    if (replace) {
        m_keys.clear();
        m_scripts.clear();
        m_reserved[ACCOUNT_RECEIVE].clear();
        m_reserved[ACCOUNT_CHANGE].clear();
        CKeyingMaterial().swap(m_secret);
        m_crypted_secret.clear();
        m_rescan_needed = false;
        m_topup_blocked_by_lock = false;
    }
    m_check_pubkey = check;
    m_have_check_pubkey = true;
    if (crypted.empty()) {
        m_secret = secret;
    } else {
        m_crypted_secret = std::move(crypted);
        m_decryption_checked = true;
    }
    for (const auto& [id, pk] : keys) AddKey(id.first, id.second, pk);
    m_next[ACCOUNT_RECEIVE] = next[ACCOUNT_RECEIVE];
    m_next[ACCOUNT_CHANGE] = next[ACCOUNT_CHANGE];
    m_origin = PQSecretOrigin::NONE; // generated or imported here: never derived from the master key
    m_origin_master_id = CKeyID{};
    m_unissued_keys_verified = true;
    m_keys_authentic = true;
    return true;
}

bool PQScriptPubKeyMan::ExportSecret(CKeyingMaterial& secret, slhdsa::PublicKey& check_pubkey, uint32_t& next_receive, uint32_t& next_change) const
{
    LOCK(cs_pq);
    if (!IsSetUp() || !GetSecret(secret)) return false;
    slhdsa::SecretKey sk;
    slhdsa::PublicKey pk;
    const bool matches{p2mr::DeriveKey(secret, ACCOUNT_RECEIVE, 0, sk, pk) && pk == m_check_pubkey};
    memory_cleanse(sk.data(), sk.size());
    if (!matches) {
        LogPrintf("ERROR: the post-quantum secret does not match its check key; it is not exported. The wallet file may be corrupt.\n");
        CKeyingMaterial().swap(secret);
        return false;
    }
    check_pubkey = m_check_pubkey;
    next_receive = m_next[ACCOUNT_RECEIVE];
    next_change = m_next[ACCOUNT_CHANGE];
    return true;
}

std::string PQScriptPubKeyMan::FingerprintOfCheckKey(const slhdsa::PublicKey& check_pubkey)
{
    const uint256 hash{Hash(check_pubkey)};
    return HexStr(Span{hash}.first(4));
}

std::optional<std::string> PQScriptPubKeyMan::Fingerprint(const CKeyingMaterial& secret)
{
    if (secret.size() != SECRET_SIZE) return std::nullopt;
    slhdsa::SecretKey sk;
    slhdsa::PublicKey pk;
    const bool ok{p2mr::DeriveKey(secret, ACCOUNT_RECEIVE, 0, sk, pk)};
    memory_cleanse(sk.data(), sk.size());
    if (!ok) return std::nullopt;
    return FingerprintOfCheckKey(pk);
}

uint256 PQScriptPubKeyMan::ComputeKeysHash(bool v2) const
{
    return KeysCommitment(m_check_pubkey, m_keys, m_crypted_secret, v2);
}

bool PQScriptPubKeyMan::WriteKeysHash(WalletBatch& batch)
{
    const uint256 hash{ComputeKeysHash()};
    if (m_have_keys_hash && hash == m_loaded_keys_hash) {
        m_keys_authentic = true;
        return true;
    }
    if (!batch.WritePQKeysHash(hash)) return false;
    m_loaded_keys_hash = hash;
    m_have_keys_hash = true;
    m_keys_authentic = true;
    return true;
}

bool PQScriptPubKeyMan::NeedsKeysHash() const
{
    LOCK(cs_pq);
    // Missing (rc2), or of the round-3 format that does not cover the encrypted secret.
    return IsSetUp() && (!m_have_keys_hash || ComputeKeysHash() != m_loaded_keys_hash);
}

void PQScriptPubKeyMan::LoadKeysHash(const uint256& hash)
{
    LOCK(cs_pq);
    m_loaded_keys_hash = hash;
    m_have_keys_hash = true;
}

bool PQScriptPubKeyMan::RescanNeeded() const
{
    LOCK(cs_pq);
    return m_rescan_needed || m_rescan_from.has_value();
}

std::optional<int> PQScriptPubKeyMan::RescanFrom() const
{
    LOCK(cs_pq);
    return m_rescan_from;
}

void PQScriptPubKeyMan::MarkRescanPending(const std::string& reason)
{
    LOCK(cs_pq);
    ++m_rescan_epoch;
    if (m_rescan_needed) return;
    m_rescan_needed = true;
    LogPrintf("WARNING: %s Unlock the wallet and run rescanblockchain: coins on later post-quantum addresses may be missing.\n", reason);
}

void PQScriptPubKeyMan::RecordRescanIfPending(int height)
{
    LOCK(cs_pq);
    if (!m_rescan_needed) return;
    if (!m_rescan_from || height < *m_rescan_from) {
        if (!WalletBatch(m_storage.GetDatabase()).WritePQRescan(height)) {
            LogPrintf("ERROR: could not record that the wallet needs a rescan from block %d.\n", height);
            return; // stays pending: tried again at the next block
        }
        m_rescan_from = height;
        LogPrintf("Post-quantum keys: recorded that a rescan from block %d is needed.\n", height);
    }
    m_rescan_needed = false;
}

uint64_t PQScriptPubKeyMan::StartRescan()
{
    LOCK(cs_pq);
    // A pending need stays pending (it is recorded at the next block at or past PQHeight, as always): only a
    // rescan that FinishRescan accepts resolves it, and this one may stop early or start too late.
    return m_rescan_epoch;
}

void PQScriptPubKeyMan::FinishRescan(int start_height, uint64_t token)
{
    LOCK(cs_pq);
    if (token != m_rescan_epoch) return; // flagged again during the scan
    if (m_rescan_from) {
        if (!WalletBatch(m_storage.GetDatabase()).ErasePQRescan()) return;
        LogPrintf("Post-quantum keys: the rescan from block %d covers the recorded need for a rescan from block %d.\n", start_height, *m_rescan_from);
        m_rescan_from.reset();
    }
    m_rescan_needed = false;
}

void PQScriptPubKeyMan::LoadRescanFrom(int from_height)
{
    LOCK(cs_pq);
    m_rescan_from = from_height;
}

std::optional<bilingual_str> PQScriptPubKeyMan::ImportSecret(const CKeyingMaterial& secret, uint32_t next_receive, uint32_t next_change, bool seen_on_chain, std::optional<int> replace_refused_from)
{
    LOCK(cs_pq);
    if (secret.size() != SECRET_SIZE) return _("The post-quantum secret must be 32 bytes (64 hex characters).");
    if (m_storage.HasEncryptionKeys() && m_storage.IsLocked()) return _("Error: Please enter the wallet passphrase with walletpassphrase first.");
    // Bound the keys this import derives (see MAX_IMPORT_NEW_KEYS), counted from `from_receive`/`from_change`.
    const auto too_many_keys = [&](uint32_t from_receive, uint32_t from_change) -> std::optional<bilingual_str> {
        if (next_receive <= uint64_t{from_receive} + MAX_IMPORT_NEW_KEYS && next_change <= uint64_t{from_change} + MAX_IMPORT_NEW_KEYS) return std::nullopt;
        return strprintf(_("Error: these address indexes would derive more than %u post-quantum keys in one import (each takes tens of milliseconds, with the wallet busy meanwhile). Check the numbers from exportpqsecret: the next indexes may be at most %u above the current ones (receive %u, change %u)."),
                         MAX_IMPORT_NEW_KEYS, MAX_IMPORT_NEW_KEYS, from_receive, from_change);
    };
    if (!HasAnyState()) {
        if (const auto error = too_many_keys(0, 0)) return error;
        if (!SetupFromSecret(secret, next_receive, next_change)) return _("Error: could not store the post-quantum secret.");
        return std::nullopt;
    }
    if (!IsSetUp()) {
        return _("Error: the post-quantum key records of this wallet are incomplete. They are not replaced automatically, because the existing secret may be needed to recover funds.");
    }
    // A wallet that already has post-quantum keys accepts only its own secret.
    slhdsa::SecretKey sk;
    slhdsa::PublicKey pk;
    if (!p2mr::DeriveKey(secret, ACCOUNT_RECEIVE, 0, sk, pk)) return _("Error: could not derive the post-quantum keys.");
    memory_cleanse(sk.data(), sk.size());
    if (pk != m_check_pubkey) {
        // Replacing a secret is allowed only before activation, while no wallet can hand out a P2MR address: after
        // it, a zero counter here does not prove that another copy of this wallet never handed one out.
        if (replace_refused_from) {
            return strprintf(_("This wallet already holds a different post-quantum secret, and the post-quantum upgrade is active (from block %d) or the node is still syncing: a secret is replaced only before activation, because another copy of this wallet may already have handed out its addresses. Import it into a new wallet (createwallet), not into this one; or, only if no copy of this wallet ever handed out a post-quantum address, pass replace_unused=true."), *replace_refused_from);
        }
        if (m_next[ACCOUNT_RECEIVE] != 0 || m_next[ACCOUNT_CHANGE] != 0 || seen_on_chain) {
            return _("This wallet already holds a different post-quantum secret that has been used. Import it into a new wallet (createwallet), not into this one.");
        }
        if (const auto error = too_many_keys(0, 0)) return error;
        if (!SetupFromSecret(secret, next_receive, next_change, /*replace=*/true)) {
            return _("Error: could not store the post-quantum secret.");
        }
        LogPrintf("Replaced the unused post-quantum secret of this wallet with the imported one (before activation).\n");
        return std::nullopt;
    }
    // Same secret: move the next indexes forward if the export knew later ones, deriving the keys up to them.
    if (next_receive > MAX_NEXT_INDEX || next_change > MAX_NEXT_INDEX) return _("Error: post-quantum address index out of range.");
    if (const auto error = too_many_keys(m_next[ACCOUNT_RECEIVE], m_next[ACCOUNT_CHANGE])) return error;
    const uint32_t next[2]{std::max(next_receive, m_next[ACCOUNT_RECEIVE]), std::max(next_change, m_next[ACCOUNT_CHANGE])};
    if (next[ACCOUNT_RECEIVE] == m_next[ACCOUNT_RECEIVE] && next[ACCOUNT_CHANGE] == m_next[ACCOUNT_CHANGE]) {
        TopUp();
        return std::nullopt;
    }
    std::vector<KeyId> missing;
    for (uint32_t account : {ACCOUNT_RECEIVE, ACCOUNT_CHANGE}) {
        for (uint32_t index = m_next[account]; index < next[account]; ++index) {
            if (!m_keys.count({account, index})) missing.emplace_back(account, index);
        }
    }
    std::vector<slhdsa::PublicKey> pubkeys;
    if (!DerivePubKeys(secret, missing, pubkeys)) return _("Error: could not derive the post-quantum keys.");
    // The stored keys the counters move past, the new keys, the counters and the commitment go to disk in one
    // transaction. The stored keys at or past the current counters are checked against the secret first (they
    // count as handed out afterwards, and handed-out keys are never checked again).
    WalletBatch batch(m_storage.GetDatabase());
    if (!batch.TxnBegin()) return _("Error: could not write to the wallet database");
    m_unissued_keys_verified = false;
    if (!VerifyUnissuedKeys(secret, batch)) {
        batch.TxnAbort();
        m_unissued_keys_verified = false;
        return _("Error: could not check the stored post-quantum keys against the secret (see the log).");
    }
    bool ok{true};
    for (size_t i = 0; ok && i < missing.size(); ++i) {
        ok = batch.WritePQKey(missing[i].first, missing[i].second, std::vector<unsigned char>(pubkeys[i].begin(), pubkeys[i].end()));
    }
    for (uint32_t account : {ACCOUNT_RECEIVE, ACCOUNT_CHANGE}) {
        if (ok && next[account] != m_next[account]) ok = batch.WritePQNextIndex(account, next[account]);
    }
    const uint256 old_hash{m_loaded_keys_hash};
    const bool old_have_hash{m_have_keys_hash}, old_authentic{m_keys_authentic};
    if (ok) {
        for (size_t i = 0; i < missing.size(); ++i) AddKey(missing[i].first, missing[i].second, pubkeys[i]);
        ok = WriteKeysHash(batch);
    }
    if (!ok || !batch.TxnCommit()) {
        if (ok) LogPrintf("ERROR: could not commit the imported post-quantum keys to the wallet database.\n");
        else batch.TxnAbort();
        for (const KeyId& id : missing) {
            if (const auto it{m_keys.find(id)}; it != m_keys.end()) {
                m_scripts.erase(p2mr::BuildSingleKeyOutput(it->second).script_pubkey);
                m_keys.erase(it);
            }
        }
        m_loaded_keys_hash = old_hash;
        m_have_keys_hash = old_have_hash;
        m_keys_authentic = old_authentic;
        m_unissued_keys_verified = false; // the repairs (if any) were not written: check again
        return _("Error: could not write to the wallet database");
    }
    for (uint32_t account : {ACCOUNT_RECEIVE, ACCOUNT_CHANGE}) {
        m_next[account] = next[account];
        m_reserved[account].erase(m_reserved[account].begin(), m_reserved[account].lower_bound(m_next[account]));
    }
    TopUp(); // the lookahead after the new counters, in its own transaction
    return std::nullopt;
}

bool PQScriptPubKeyMan::VerifyUnissuedKeys(const CKeyingMaterial& secret, WalletBatch& batch)
{
    if (m_unissued_keys_verified) return true;
    slhdsa::SecretKey sk;
    slhdsa::PublicKey pk;
    if (!p2mr::DeriveKey(secret, ACCOUNT_RECEIVE, 0, sk, pk)) return false;
    memory_cleanse(sk.data(), sk.size());
    if (pk != m_check_pubkey) {
        LogPrintf("ERROR: the post-quantum secret does not match its check key. The wallet file may be corrupt.\n");
        return false;
    }
    std::vector<KeyId> unissued;
    for (const auto& [id, stored] : m_keys) {
        if (id.second >= m_next[id.first]) unissued.push_back(id); // handed out already: leave as recorded
    }
    std::vector<slhdsa::PublicKey> derived;
    if (!DerivePubKeys(secret, unissued, derived)) return false;
    for (size_t i = 0; i < unissued.size(); ++i) {
        const auto [account, index] = unissued[i];
        slhdsa::PublicKey& stored = m_keys.at(unissued[i]);
        if (derived[i] == stored) continue;
        LogPrintf("ERROR: stored post-quantum public key %u/%u was corrupt and has been replaced.\n", account, index);
        m_scripts.erase(p2mr::BuildSingleKeyOutput(stored).script_pubkey);
        if (!batch.WritePQKey(account, index, std::vector<unsigned char>(derived[i].begin(), derived[i].end()))) return false;
        stored = derived[i];
        m_scripts[p2mr::BuildSingleKeyOutput(derived[i]).script_pubkey] = {account, index};
    }
    m_unissued_keys_verified = true;
    return true;
}

bool PQScriptPubKeyMan::TopUp(unsigned int size)
{
    LOCK(cs_pq);
    if (!IsSetUp()) return false;
    const uint32_t target = size > 0 ? size : m_lookahead;
    // Which keys are missing from the window [next, next + target) of each account.
    std::vector<KeyId> missing;
    for (uint32_t account : {ACCOUNT_RECEIVE, ACCOUNT_CHANGE}) {
        // Never at or past MAX_NEXT_INDEX: a used key found in the pool can then not move the counter past it.
        const uint64_t end = std::min<uint64_t>(uint64_t{m_next[account]} + target, MAX_NEXT_INDEX);
        for (uint64_t i = m_next[account]; i < end; ++i) {
            if (!m_keys.count({account, static_cast<uint32_t>(i)})) missing.emplace_back(account, static_cast<uint32_t>(i));
        }
    }
    CKeyingMaterial secret;
    if (!GetSecret(secret)) {
        // Locked: keys cannot be verified or derived now. Remember it if the window is short, so that a
        // rescan can warn that coins sent to later addresses may be missed until the wallet is unlocked.
        if (!missing.empty()) {
            if (!m_topup_blocked_by_lock) {
                LogPrintf("Post-quantum keys: the wallet is locked, so %u keys ahead of the last used address cannot be derived. Unlock the wallet (and rescan if coins are missing).\n", missing.size());
            }
            m_topup_blocked_by_lock = true;
        }
        return false;
    }
    std::vector<slhdsa::PublicKey> pubkeys;
    if (!DerivePubKeys(secret, missing, pubkeys)) return false;
    // The new keys and the commitment over all keys go to disk in one transaction: a locked wallet must never
    // find keys on disk that its commitment does not cover, or a commitment over keys that are not there.
    WalletBatch batch(m_storage.GetDatabase());
    if (!batch.TxnBegin()) {
        LogPrintf("ERROR: could not start a wallet database transaction to store post-quantum keys.\n");
        return false;
    }
    if (!VerifyUnissuedKeys(secret, batch)) {
        batch.TxnAbort();
        return false;
    }
    bool ok{true};
    for (size_t i = 0; ok && i < missing.size(); ++i) {
        ok = batch.WritePQKey(missing[i].first, missing[i].second, std::vector<unsigned char>(pubkeys[i].begin(), pubkeys[i].end()));
    }
    // Every stored key that can still be handed out now comes from the secret: commit to them.
    const uint256 old_hash{m_loaded_keys_hash};
    const bool old_have_hash{m_have_keys_hash}, old_authentic{m_keys_authentic};
    if (ok) {
        for (size_t i = 0; i < missing.size(); ++i) AddKey(missing[i].first, missing[i].second, pubkeys[i]);
        ok = WriteKeysHash(batch);
    }
    if (!ok || !batch.TxnCommit()) {
        if (ok) LogPrintf("ERROR: could not commit the post-quantum keys to the wallet database.\n");
        else batch.TxnAbort();
        for (size_t i = 0; i < missing.size(); ++i) {
            if (const auto it{m_keys.find(missing[i])}; it != m_keys.end()) {
                m_scripts.erase(p2mr::BuildSingleKeyOutput(it->second).script_pubkey);
                m_keys.erase(it);
            }
        }
        m_loaded_keys_hash = old_hash;
        m_have_keys_hash = old_have_hash;
        m_keys_authentic = old_authentic;
        LogPrintf("ERROR: could not store post-quantum keys and their commitment.\n");
        return false;
    }
    m_topup_blocked_by_lock = false;
    return true;
}

bool PQScriptPubKeyMan::TopUpBlockedByLock() const
{
    LOCK(cs_pq);
    return m_topup_blocked_by_lock;
}

util::Result<CTxDestination> PQScriptPubKeyMan::NextDestination(uint32_t account, uint32_t* index_out, bool reserve)
{
    if (!IsSetUp()) return util::Error{_("Error: post-quantum keys are not set up in this wallet.")};
    // Never hand out an address before the secret is known to match the stored keys, whenever the secret
    // can be read: coins sent to a key that the secret does not derive could never be spent. A locked
    // wallet cannot check here; its secret is checked against the check key when it is unlocked.
    if (!m_unissued_keys_verified) {
        CKeyingMaterial secret;
        if (GetSecret(secret)) {
            WalletBatch batch(m_storage.GetDatabase());
            if (!VerifyUnissuedKeys(secret, batch)) {
                return util::Error{_("Error: the post-quantum secret of this wallet does not match its keys. The wallet file may be corrupt: restore a backup.")};
            }
            WriteKeysHash(batch); // best effort: without it a locked wallet asks to be unlocked once
        } else {
            // Locked: the keys cannot be re-derived. Hand one out only if the stored keys still match the
            // commitment written when they were derived; coins sent to a damaged key could never be spent.
            // The commitment covers the encrypted secret too: a damaged ciphertext, which could never sign for the
            // address, stops it as well. Wallets of the rc2 test build have no commitment, and those of the round-3
            // build one that does not cover the secret: they are trusted as they are (as those builds did), and the
            // current commitment is written when the wallet is next unlocked (CWallet::Unlock).
            if (!m_keys_authentic) {
                m_keys_authentic = !m_have_keys_hash || ComputeKeysHash() == m_loaded_keys_hash || ComputeKeysHash(/*v2=*/false) == m_loaded_keys_hash;
            }
            if (!m_keys_authentic) {
                return util::Error{_("Error: the post-quantum keys of this wallet have to be checked before a new address is handed out. Unlock the wallet once (walletpassphrase).")};
            }
        }
    }
    // The next index that is neither used nor reserved by a transaction being built.
    uint32_t index = m_next[account];
    while (m_reserved[account].count(index)) ++index;
    if (index >= MAX_ISSUED) return util::Error{_("Error: post-quantum address indexes are exhausted.")};
    auto it = m_keys.find({account, index});
    if (it == m_keys.end()) {
        TopUp();
        it = m_keys.find({account, index});
        if (it == m_keys.end()) {
            return util::Error{_("Error: no post-quantum addresses left. Unlock the wallet so that new keys can be derived.")};
        }
    }
    const CScript script = p2mr::BuildSingleKeyOutput(it->second).script_pubkey;
    CTxDestination dest;
    if (!ExtractDestination(script, dest)) return util::Error{Untranslated("Error: cannot encode the post-quantum address")};
    if (reserve) {
        // Held in memory until KeepDestination (called before the transaction is committed) or
        // ReturnDestination. An address that was only reserved holds no coins after a crash.
        m_reserved[account].insert(index);
    } else if (!MarkIndexUsed(account, index)) {
        // Persist the new index before the address leaves this function: after a crash it must not be issued twice.
        return util::Error{_("Error: could not write to the wallet database")};
    }
    if (index_out) *index_out = index;
    return dest;
}

bool PQScriptPubKeyMan::MarkIndexUsed(uint32_t account, uint32_t index)
{
    AssertLockHeld(cs_pq);
    if (index < m_next[account]) {
        m_reserved[account].erase(index);
        return true;
    }
    // On a failed write the index stays reserved, so that this session does not hand it out again.
    if (!WalletBatch(m_storage.GetDatabase()).WritePQNextIndex(account, index + 1)) return false;
    m_next[account] = index + 1;
    // Reservations below the new next index are covered by it (such an address is never handed out again).
    m_reserved[account].erase(m_reserved[account].begin(), m_reserved[account].lower_bound(m_next[account]));
    TopUp(); // best effort; fails silently while the wallet is locked
    return true;
}

util::Result<CTxDestination> PQScriptPubKeyMan::GetNewDestination(const OutputType)
{
    LOCK(cs_pq);
    return NextDestination(ACCOUNT_RECEIVE);
}

util::Result<CTxDestination> PQScriptPubKeyMan::GetReservedDestination(const OutputType, const bool internal, int64_t& index, CKeyPool& keypool)
{
    LOCK(cs_pq);
    uint32_t used{0};
    const uint32_t account = internal ? ACCOUNT_CHANGE : ACCOUNT_RECEIVE;
    auto dest = NextDestination(account, &used, /*reserve=*/true);
    if (dest) {
        // The account goes into the upper half of the index handed back to Keep/ReturnDestination.
        index = (int64_t{account} << 32) | used;
        keypool.fInternal = internal;
    }
    return dest;
}

void PQScriptPubKeyMan::KeepDestination(int64_t index, const OutputType&)
{
    LOCK(cs_pq);
    const uint32_t account = uint32_t(index >> 32) == ACCOUNT_CHANGE ? ACCOUNT_CHANGE : ACCOUNT_RECEIVE;
    const uint32_t i = uint32_t(index & 0xffffffff);
    if (!MarkIndexUsed(account, i)) {
        LogPrintf("ERROR: could not record post-quantum %s index %u as used.\n", account == ACCOUNT_CHANGE ? "change" : "receive", i);
    }
}

void PQScriptPubKeyMan::ReturnDestination(int64_t index, const KeyPurpose, const CTxDestination&)
{
    LOCK(cs_pq);
    const uint32_t account = uint32_t(index >> 32) == ACCOUNT_CHANGE ? ACCOUNT_CHANGE : ACCOUNT_RECEIVE;
    m_reserved[account].erase(uint32_t(index & 0xffffffff));
}

isminetype PQScriptPubKeyMan::IsMine(const GenericAddress& script) const
{
    if (script.IsMWEB()) return ISMINE_NO;
    LOCK(cs_pq);
    return m_scripts.count(script.GetScript()) ? ISMINE_SPENDABLE : ISMINE_NO;
}

bool PQScriptPubKeyMan::IsHandedOut(const CScript& script) const
{
    LOCK(cs_pq);
    const auto it = m_scripts.find(script);
    return it != m_scripts.end() && it->second.second < m_next[it->second.first];
}

std::vector<WalletDestination> PQScriptPubKeyMan::MarkUnusedAddresses(const GenericAddress& script)
{
    if (script.IsMWEB()) return {};
    LOCK(cs_pq);
    const auto it = m_scripts.find(script.GetScript());
    if (it == m_scripts.end()) return {};
    const auto [account, index] = it->second;
    std::vector<WalletDestination> result;
    if (index >= m_next[account] && index < MAX_NEXT_INDEX) { // keys are never derived at or past it
        if (!WalletBatch(m_storage.GetDatabase()).WritePQNextIndex(account, index + 1)) {
            // Keep going with the in-memory value: it still prevents reuse until the next restart.
            LogPrintf("ERROR: could not record that post-quantum address %u/%u was used.\n", account, index);
        }
        m_next[account] = index + 1;
        ++m_used_found;
        m_reserved[account].erase(m_reserved[account].begin(), m_reserved[account].lower_bound(m_next[account]));
        if (!TopUp() && m_topup_blocked_by_lock) {
            // Locked: the keys cannot follow the addresses found in use. Coins on addresses beyond the stored keys
            // are not seen until the wallet is unlocked and rescanned.
            MarkRescanPending("a used post-quantum address was found while the wallet is locked, and no keys after it could be derived.");
        }
        CTxDestination dest;
        if (ExtractDestination(it->first, dest)) result.push_back({dest, account == ACCOUNT_CHANGE});
    }
    return result;
}

uint64_t PQScriptPubKeyMan::GetUsedAddressesFound() const
{
    LOCK(cs_pq);
    return m_used_found;
}

bool PQScriptPubKeyMan::CanGetAddresses(const KeyPurpose purpose) const
{
    LOCK(cs_pq);
    const uint32_t account = purpose == KeyPurpose::INTERNAL ? ACCOUNT_CHANGE : ACCOUNT_RECEIVE;
    return m_keys.count({account, m_next[account]}) > 0;
}

unsigned int PQScriptPubKeyMan::GetKeyPoolSize() const
{
    LOCK(cs_pq);
    unsigned int n{0};
    for (const auto& [id, pk] : m_keys) {
        if (id.second >= m_next[id.first]) ++n;
    }
    return n;
}

unsigned int PQScriptPubKeyMan::GetUnusedKeys(uint32_t account) const
{
    LOCK(cs_pq);
    if (account > ACCOUNT_CHANGE) return 0;
    unsigned int n{0};
    for (auto it = m_keys.lower_bound({account, m_next[account]}); it != m_keys.end() && it->first.first == account; ++it) ++n;
    return n;
}

uint32_t PQScriptPubKeyMan::GetNextIndex(uint32_t account) const
{
    LOCK(cs_pq);
    return account < 2 ? m_next[account] : 0;
}

std::unique_ptr<SigningProvider> PQScriptPubKeyMan::GetSolvingProvider(const GenericAddress& dest_addr) const
{
    // There is nothing for the classical signing code to solve. A non-null provider only tells the
    // wallet that this output is ours; sizes and signatures are handled by the P2MR-specific code.
    if (IsMine(dest_addr) == ISMINE_NO) return nullptr;
    return std::make_unique<FlatSigningProvider>();
}

bool PQScriptPubKeyMan::CanProvide(const GenericAddress& dest_addr, SignatureData&)
{
    return IsMine(dest_addr) != ISMINE_NO;
}

std::unordered_set<GenericAddress, SaltedGenericAddressHasher> PQScriptPubKeyMan::GetScriptPubKeys() const
{
    LOCK(cs_pq);
    std::unordered_set<GenericAddress, SaltedGenericAddressHasher> result;
    for (const auto& [script, id] : m_scripts) result.emplace(script);
    return result;
}

int PQScriptPubKeyMan::SignInputs(CMutableTransaction& tx, const std::vector<CTxOut>& spent_outputs, std::map<int, bilingual_str>& input_errors) const
{
    LOCK(cs_pq);
    if (spent_outputs.size() != tx.vin.size()) return 0;
    CKeyingMaterial secret;
    bool have_secret = false;
    int n_signed{0};
    for (unsigned int i = 0; i < tx.vin.size(); ++i) {
        const auto it = m_scripts.find(spent_outputs[i].scriptPubKey);
        if (it == m_scripts.end()) continue;
        if (!have_secret) {
            if (!GetSecret(secret)) {
                input_errors[i] = _("The wallet is locked: cannot sign the post-quantum input");
                continue;
            }
            have_secret = true;
        }
        slhdsa::SecretKey sk;
        slhdsa::PublicKey pk;
        // The derived key must be the one the address was built from (guards against a corrupt record).
        const bool ok = p2mr::DeriveKey(secret, it->second.first, it->second.second, sk, pk) &&
                        pk == m_keys.at(it->second) && p2mr::SignInput(tx, i, spent_outputs, sk);
        memory_cleanse(sk.data(), sk.size());
        if (ok) {
            ++n_signed;
            input_errors.erase(i);
        } else {
            input_errors[i] = _("Could not sign the post-quantum input");
        }
    }
    return n_signed;
}

bool PQScriptPubKeyMan::CheckDecryptionKey(const CKeyingMaterial& master_key, bool)
{
    LOCK(cs_pq);
    if (!m_secret.empty()) return false; // an unencrypted secret in a wallet that is being unlocked
    if (m_crypted_secret.empty()) return true; // nothing to decrypt
    if (m_decryption_checked) {
        // Cheap check once the key is known to be right: the ciphertext must still decrypt.
        CKeyingMaterial secret;
        return DecryptSecret(master_key, m_crypted_secret, SecretIV(), secret) && secret.size() == SECRET_SIZE;
    }
    CKeyingMaterial secret;
    if (!DecryptSecret(master_key, m_crypted_secret, SecretIV(), secret) || secret.size() != SECRET_SIZE) return false;
    slhdsa::SecretKey sk;
    slhdsa::PublicKey pk;
    if (!p2mr::DeriveKey(secret, ACCOUNT_RECEIVE, 0, sk, pk)) return false;
    memory_cleanse(sk.data(), sk.size());
    if (pk != m_check_pubkey) return false;
    m_decryption_checked = true;
    return true;
}

bool PQScriptPubKeyMan::CheckCanEncrypt(std::string& error)
{
    LOCK(cs_pq);
    if (!m_crypted_secret.empty()) {
        error = "the wallet file holds an encrypted post-quantum secret, but the wallet is not encrypted";
        return false;
    }
    if (m_secret.empty()) return true; // not set up yet: nothing to encrypt
    WalletBatch batch(m_storage.GetDatabase());
    if (!VerifyUnissuedKeys(m_secret, batch)) {
        error = "the post-quantum secret does not match its check key: the wallet file may be damaged";
        return false;
    }
    return true;
}

bool PQScriptPubKeyMan::Encrypt(const CKeyingMaterial& master_key, WalletBatch* batch)
{
    LOCK(cs_pq);
    if (!m_crypted_secret.empty()) return false;
    if (m_secret.empty()) return true; // not set up yet: nothing to encrypt
    std::vector<unsigned char> crypted;
    if (!EncryptSecret(master_key, m_secret, SecretIV(), crypted)) return false;
    // Whether the records matched the commitment before: only then is it written again over the new ciphertext.
    const bool commitment_matched{m_have_keys_hash && (ComputeKeysHash() == m_loaded_keys_hash || ComputeKeysHash(/*v2=*/false) == m_loaded_keys_hash)};
    if (!batch->WritePQCryptedSecret(crypted)) return false;
    m_crypted_secret = std::move(crypted);
    CKeyingMaterial().swap(m_secret); // release (and thereby cleanse) the plaintext buffer, not just empty it
    m_decryption_checked = true;
    // The commitment covers the encrypted secret: write it again over the new ciphertext (same transaction). If it
    // did not match before, it is left for the next unlock (TopUp checks the keys with the secret first).
    if (commitment_matched && !WriteKeysHash(*batch)) return false;
    return true;
}

bool PQScriptPubKeyMan::LoadSecret(const std::vector<unsigned char>& secret)
{
    LOCK(cs_pq);
    if (secret.size() != SECRET_SIZE) return false;
    m_secret.assign(secret.begin(), secret.end());
    return true;
}

bool PQScriptPubKeyMan::LoadCryptedSecret(const std::vector<unsigned char>& crypted_secret)
{
    LOCK(cs_pq);
    if (crypted_secret.empty()) return false;
    m_crypted_secret = crypted_secret;
    return true;
}

bool PQScriptPubKeyMan::LoadCheckPubKey(const std::vector<unsigned char>& pubkey)
{
    LOCK(cs_pq);
    if (pubkey.size() != slhdsa::PUBLIC_KEY_SIZE) return false;
    m_check_pubkey = ToPubKey(pubkey);
    m_have_check_pubkey = true;
    return true;
}

bool PQScriptPubKeyMan::LoadKey(uint32_t account, uint32_t index, const std::vector<unsigned char>& pubkey)
{
    LOCK(cs_pq);
    if (account > ACCOUNT_CHANGE || pubkey.size() != slhdsa::PUBLIC_KEY_SIZE) return false;
    AddKey(account, index, ToPubKey(pubkey));
    return true;
}

bool PQScriptPubKeyMan::LoadNextIndex(uint32_t account, uint32_t next)
{
    LOCK(cs_pq);
    if (account > ACCOUNT_CHANGE || next > MAX_NEXT_INDEX) return false;
    m_next[account] = next;
    return true;
}

} // namespace wallet
