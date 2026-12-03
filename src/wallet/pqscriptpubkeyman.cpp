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
#include <util/translation.h>
#include <wallet/crypter.h>
#include <wallet/walletdb.h>

#include <algorithm>

namespace wallet {

namespace {
constexpr size_t SECRET_SIZE = 32;

slhdsa::PublicKey ToPubKey(const std::vector<unsigned char>& v)
{
    slhdsa::PublicKey pk{};
    std::copy(v.begin(), v.end(), pk.begin());
    return pk;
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

bool PQScriptPubKeyMan::SetupGeneration(bool force)
{
    LOCK(cs_pq);
    if (IsSetUp() && !force) return false;
    if (m_storage.IsWalletFlagSet(WALLET_FLAG_DISABLE_PRIVATE_KEYS)) return false;
    if (m_storage.HasEncryptionKeys() && m_storage.IsLocked()) return false;

    CKeyingMaterial secret(SECRET_SIZE);
    GetStrongRandBytes(secret);
    slhdsa::SecretKey sk;
    slhdsa::PublicKey check;
    if (!p2mr::DeriveKey(secret, ACCOUNT_RECEIVE, 0, sk, check)) return false;
    memory_cleanse(sk.data(), sk.size());

    WalletBatch batch(m_storage.GetDatabase());
    m_check_pubkey = check;
    m_have_check_pubkey = true;
    if (!batch.WritePQCheckPubKey(std::vector<unsigned char>(check.begin(), check.end()))) return false;
    if (m_storage.HasEncryptionKeys()) {
        std::vector<unsigned char> crypted;
        if (!EncryptSecret(m_storage.GetEncryptionKey(), secret, SecretIV(), crypted)) return false;
        if (!batch.WritePQCryptedSecret(crypted)) return false;
        m_crypted_secret = std::move(crypted);
        m_decryption_checked = true;
    } else {
        if (!batch.WritePQSecret(std::vector<unsigned char>(secret.begin(), secret.end()))) return false;
        m_secret = secret;
    }
    m_keys.clear();
    m_scripts.clear();
    m_next[0] = m_next[1] = 0;
    return TopUp();
}

bool PQScriptPubKeyMan::TopUp(unsigned int)
{
    LOCK(cs_pq);
    if (!IsSetUp()) return false;
    CKeyingMaterial secret;
    bool have_secret = false;
    bool complete = true;
    WalletBatch batch(m_storage.GetDatabase());
    for (uint32_t account : {ACCOUNT_RECEIVE, ACCOUNT_CHANGE}) {
        for (uint32_t index = m_next[account]; index < m_next[account] + LOOKAHEAD; ++index) {
            if (m_keys.count({account, index})) continue;
            if (!have_secret) {
                if (!GetSecret(secret)) return false; // locked: cannot derive more keys now
                have_secret = true;
            }
            slhdsa::SecretKey sk;
            slhdsa::PublicKey pk;
            if (!p2mr::DeriveKey(secret, account, index, sk, pk)) {
                complete = false;
                break;
            }
            memory_cleanse(sk.data(), sk.size());
            if (!batch.WritePQKey(account, index, std::vector<unsigned char>(pk.begin(), pk.end()))) {
                complete = false;
                break;
            }
            AddKey(account, index, pk);
        }
    }
    return complete;
}

util::Result<CTxDestination> PQScriptPubKeyMan::NextDestination(uint32_t account, uint32_t* index_out)
{
    if (!IsSetUp()) return util::Error{_("Error: post-quantum keys are not set up in this wallet.")};
    auto it = m_keys.find({account, m_next[account]});
    if (it == m_keys.end()) {
        TopUp();
        it = m_keys.find({account, m_next[account]});
        if (it == m_keys.end()) {
            return util::Error{_("Error: no post-quantum addresses left. Unlock the wallet so that new keys can be derived.")};
        }
    }
    const uint32_t index = m_next[account];
    const CScript script = p2mr::BuildSingleKeyOutput(it->second).script_pubkey;
    CTxDestination dest;
    if (!ExtractDestination(script, dest)) return util::Error{Untranslated("Error: cannot encode the post-quantum address")};
    m_next[account] = index + 1;
    if (!WalletBatch(m_storage.GetDatabase()).WritePQNextIndex(account, m_next[account])) {
        return util::Error{_("Error: could not write to the wallet database")};
    }
    TopUp(); // best effort; fails silently while the wallet is locked
    if (index_out) *index_out = index;
    return dest;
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
    auto dest = NextDestination(internal ? ACCOUNT_CHANGE : ACCOUNT_RECEIVE, &used);
    if (dest) {
        index = used;
        keypool.fInternal = internal;
    }
    return dest;
}

isminetype PQScriptPubKeyMan::IsMine(const GenericAddress& script) const
{
    if (script.IsMWEB()) return ISMINE_NO;
    LOCK(cs_pq);
    return m_scripts.count(script.GetScript()) ? ISMINE_SPENDABLE : ISMINE_NO;
}

std::vector<WalletDestination> PQScriptPubKeyMan::MarkUnusedAddresses(const GenericAddress& script)
{
    if (script.IsMWEB()) return {};
    LOCK(cs_pq);
    const auto it = m_scripts.find(script.GetScript());
    if (it == m_scripts.end()) return {};
    const auto [account, index] = it->second;
    if (index >= m_next[account]) {
        m_next[account] = index + 1;
        WalletBatch(m_storage.GetDatabase()).WritePQNextIndex(account, m_next[account]);
        TopUp();
    }
    return {};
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
        const bool ok = p2mr::DeriveKey(secret, it->second.first, it->second.second, sk, pk) && p2mr::SignInput(tx, i, spent_outputs, sk);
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

bool PQScriptPubKeyMan::Encrypt(const CKeyingMaterial& master_key, WalletBatch* batch)
{
    LOCK(cs_pq);
    if (!m_crypted_secret.empty()) return false;
    if (m_secret.empty()) return true; // not set up yet: nothing to encrypt
    std::vector<unsigned char> crypted;
    if (!EncryptSecret(master_key, m_secret, SecretIV(), crypted)) return false;
    if (!batch->WritePQCryptedSecret(crypted)) return false;
    m_crypted_secret = std::move(crypted);
    m_secret.clear();
    m_decryption_checked = true;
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
    if (account > ACCOUNT_CHANGE) return false;
    m_next[account] = next;
    return true;
}

} // namespace wallet
