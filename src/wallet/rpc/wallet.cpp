// Copyright (c) 2010 Satoshi Nakamoto
// Copyright (c) 2009-2022 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <chainparams.h>
#include <core_io.h>
#include <logging.h>
#include <key_io.h>
#include <interfaces/chain.h>
#include <rpc/server.h>
#include <rpc/util.h>
#include <sync.h>
#include <uint256.h>
#include <util/translation.h>
#include <wallet/context.h>
#include <wallet/pqscriptpubkeyman.h>
#include <wallet/receive.h>
#include <wallet/rpc/wallet.h>
#include <wallet/rpc/util.h>
#include <wallet/wallet.h>
#include <wallet/walletutil.h>

#include <iterator>
#include <limits>
#include <map>
#include <memory>
#include <optional>

#include <univalue.h>


namespace wallet {

static const std::map<uint64_t, std::string> WALLET_FLAG_CAVEATS{
    {WALLET_FLAG_AVOID_REUSE,
     "You need to rescan the blockchain in order to correctly mark used "
     "destinations in the past. Until this is done, some destinations may "
     "be considered unused, even if the opposite is the case."},
};

/** Checks if a CKey is in the given CWallet compressed or otherwise*/
bool HaveKey(const SigningProvider& wallet, const CKey& key)
{
    CKey key2;
    key2.Set(key.begin(), key.end(), !key.IsCompressed());
    return wallet.HaveKey(key.GetPubKey().GetID()) || wallet.HaveKey(key2.GetPubKey().GetID());
}

// BTCOIL-PQ-001 (backup.cpp)
const std::string& PQBackupWarning();

static RPCHelpMan getwalletinfo()
{
    return RPCHelpMan{"getwalletinfo",
                "Returns an object containing various wallet state info.\n",
                {},
                RPCResult{
                    RPCResult::Type::OBJ, "", "",
                    {
                        {
                        {RPCResult::Type::STR, "walletname", "the wallet name"},
                        {RPCResult::Type::NUM, "walletversion", "the wallet version"},
                        {RPCResult::Type::STR, "format", "the database format (bdb or sqlite)"},
                        {RPCResult::Type::STR_AMOUNT, "balance", "DEPRECATED. Identical to getbalances().mine.trusted"},
                        {RPCResult::Type::STR_AMOUNT, "unconfirmed_balance", "DEPRECATED. Identical to getbalances().mine.untrusted_pending"},
                        {RPCResult::Type::STR_AMOUNT, "immature_balance", "DEPRECATED. Identical to getbalances().mine.immature"},
                        {RPCResult::Type::NUM, "txcount", "the total number of transactions in the wallet"},
                        {RPCResult::Type::NUM_TIME, "keypoololdest", /*optional=*/true, "the " + UNIX_EPOCH_TIME + " of the oldest pre-generated key in the key pool. Legacy wallets only."},
                        {RPCResult::Type::NUM, "keypoolsize", "how many new keys are pre-generated (only counts external keys)"},
                        {RPCResult::Type::NUM, "keypoolsize_hd_internal", /*optional=*/true, "how many new keys are pre-generated for internal use (used for change outputs, only appears if the wallet is using this feature, otherwise external keys are used)"},
                        {RPCResult::Type::NUM_TIME, "unlocked_until", /*optional=*/true, "the " + UNIX_EPOCH_TIME + " until which the wallet is unlocked for transfers, or 0 if the wallet is locked (only present for passphrase-encrypted wallets)"},
                        {RPCResult::Type::STR_AMOUNT, "paytxfee", "the transaction fee configuration, set in " + CURRENCY_UNIT + "/kvB"},
                        {RPCResult::Type::STR_HEX, "hdseedid", /*optional=*/true, "the Hash160 of the HD seed (only present when HD is enabled)"},
                        {RPCResult::Type::BOOL, "private_keys_enabled", "false if privatekeys are disabled for this wallet (enforced watch-only wallet)"},
                        {RPCResult::Type::BOOL, "avoid_reuse", "whether this wallet tracks clean/dirty coins in terms of reuse"},
                        {RPCResult::Type::OBJ, "scanning", "current scanning details, or false if no scan is in progress",
                        {
                            {RPCResult::Type::NUM, "duration", "elapsed seconds since scan start"},
                            {RPCResult::Type::NUM, "progress", "scanning progress percentage [0.0, 1.0]"},
                        }, /*skip_type_check=*/true},
                        {RPCResult::Type::BOOL, "descriptors", "whether this wallet uses descriptors for scriptPubKey management"},
                        {RPCResult::Type::BOOL, "pq_keys", "whether this wallet holds post-quantum (P2MR) keys"},
                        {RPCResult::Type::BOOL, "pq_secret_from_master", /*optional=*/true, "(only present with pq_keys) true if the post-quantum secret was derived from the wallet's master private key by an earlier test build. This is a risk: the master public key is in clear in the wallet file and in descriptor exports, and a quantum attacker who has it can compute the secret (see pq_secret_warning). New secrets are random"},
                        {RPCResult::Type::STR, "pq_secret_warning", /*optional=*/true, "(only present when pq_secret_from_master is true) what to do about it"},
                        {RPCResult::Type::BOOL, "pq_rescan_needed", /*optional=*/true, "(only present when true) P2MR coins of this wallet may be missing: the wallet processed blocks past PQHeight while locked and found a used post-quantum address at the end of its keys, or had no unused key left. Stored in the wallet until a rescan from pq_rescan_from (PQHeight) or earlier, without a stop height, completes with the wallet unlocked. Unlock the wallet and run rescanblockchain pq_rescan_from"},
                        {RPCResult::Type::NUM, "pq_rescan_from", /*optional=*/true, "(only present with pq_rescan_needed) the block height to rescan from (PQHeight)"},
                        {RPCResult::Type::NUM, "pq_rescan_noticed_at", /*optional=*/true, "(only present with pq_rescan_needed, once recorded) the block at which the locked wallet noticed it"},
                        {RPCResult::Type::STR, "pq_backup_warning", /*optional=*/true, "(only present with pq_keys) how to back up the post-quantum keys: the seed, listdescriptors and backups made before they were created do not contain them"},
                        {RPCResult::Type::NUM, "pq_keypoolsize", /*optional=*/true, "(only present with pq_keys) how many post-quantum keys are derived ahead, for receiving and change together (see -pqkeypool and keypoolrefill)"},
                        {RPCResult::Type::BOOL, "external_signer", "whether this wallet is configured to use an external signer such as a hardware wallet"},
                    }},
                },
                RPCExamples{
                    HelpExampleCli("getwalletinfo", "")
            + HelpExampleRpc("getwalletinfo", "")
                },
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
{
    const std::shared_ptr<const CWallet> pwallet = GetWalletForJSONRPCRequest(request);
    if (!pwallet) return UniValue::VNULL;

    // Make sure the results are valid at least up to the most recent block
    // the user could have gotten from another RPC command prior to now
    pwallet->BlockUntilSyncedToCurrentChain();

    LOCK(pwallet->cs_wallet);

    UniValue obj(UniValue::VOBJ);

    size_t kpExternalSize = pwallet->KeypoolCountExternalKeys();
    const auto bal = GetBalance(*pwallet);
    obj.pushKV("walletname", pwallet->GetName());
    obj.pushKV("walletversion", pwallet->GetVersion());
    obj.pushKV("format", pwallet->GetDatabase().Format());
    obj.pushKV("balance", ValueFromAmount(bal.m_mine_trusted));
    obj.pushKV("unconfirmed_balance", ValueFromAmount(bal.m_mine_untrusted_pending));
    obj.pushKV("immature_balance", ValueFromAmount(bal.m_mine_immature));
    obj.pushKV("txcount",       (int)pwallet->mapWallet.size());
    const auto kp_oldest = pwallet->GetOldestKeyPoolTime();
    if (kp_oldest.has_value()) {
        obj.pushKV("keypoololdest", kp_oldest.value());
    }
    obj.pushKV("keypoolsize", (int64_t)kpExternalSize);

    LegacyScriptPubKeyMan* spk_man = pwallet->GetLegacyScriptPubKeyMan();
    if (spk_man) {
        CKeyID seed_id = spk_man->GetHDChain().seed_id;
        if (!seed_id.IsNull()) {
            obj.pushKV("hdseedid", seed_id.GetHex());
        }
    }

    if (pwallet->CanSupportFeature(FEATURE_HD_SPLIT)) {
        obj.pushKV("keypoolsize_hd_internal",   (int64_t)(pwallet->GetKeyPoolSize() - kpExternalSize));
    }
    if (pwallet->IsCrypted()) {
        obj.pushKV("unlocked_until", pwallet->nRelockTime);
    }
    obj.pushKV("paytxfee", ValueFromAmount(pwallet->m_pay_tx_fee.GetFeePerK()));
    obj.pushKV("private_keys_enabled", !pwallet->IsWalletFlagSet(WALLET_FLAG_DISABLE_PRIVATE_KEYS));
    obj.pushKV("avoid_reuse", pwallet->IsWalletFlagSet(WALLET_FLAG_AVOID_REUSE));
    if (pwallet->IsScanning()) {
        UniValue scanning(UniValue::VOBJ);
        scanning.pushKV("duration", pwallet->ScanningDuration() / 1000);
        scanning.pushKV("progress", pwallet->ScanningProgress());
        obj.pushKV("scanning", scanning);
    } else {
        obj.pushKV("scanning", false);
    }
    obj.pushKV("descriptors", pwallet->IsWalletFlagSet(WALLET_FLAG_DESCRIPTORS));
    obj.pushKV("pq_keys", pwallet->IsWalletFlagSet(WALLET_FLAG_PQ_KEYS));
    if (pwallet->IsWalletFlagSet(WALLET_FLAG_PQ_KEYS)) {
        const bool derived{pwallet->PQSecretFromMaster()};
        obj.pushKV("pq_secret_from_master", derived);
        if (derived) obj.pushKV("pq_secret_warning", CWallet::PQSecretFromMasterWarning().original);
        obj.pushKV("pq_backup_warning", PQBackupWarning());
    }
    if (const PQScriptPubKeyMan* pq = pwallet->GetPQScriptPubKeyMan(); pq && pq->IsSetUp()) {
        obj.pushKV("pq_keypoolsize", (uint64_t)pq->GetKeyPoolSize());
    }
    if (pwallet->PQRescanNeeded()) {
        obj.pushKV("pq_rescan_needed", true);
        const PQScriptPubKeyMan* pq = pwallet->GetPQScriptPubKeyMan();
        obj.pushKV("pq_rescan_from", Params().GetConsensus().PQHeight);
        if (const auto noticed{pq->RescanFrom()}) obj.pushKV("pq_rescan_noticed_at", *noticed);
    }
    obj.pushKV("external_signer", pwallet->IsWalletFlagSet(WALLET_FLAG_EXTERNAL_SIGNER));
    return obj;
},
    };
}

static RPCHelpMan listwalletdir()
{
    return RPCHelpMan{"listwalletdir",
                "Returns a list of wallets in the wallet directory.\n",
                {},
                RPCResult{
                    RPCResult::Type::OBJ, "", "",
                    {
                        {RPCResult::Type::ARR, "wallets", "",
                        {
                            {RPCResult::Type::OBJ, "", "",
                            {
                                {RPCResult::Type::STR, "name", "The wallet name"},
                            }},
                        }},
                    }
                },
                RPCExamples{
                    HelpExampleCli("listwalletdir", "")
            + HelpExampleRpc("listwalletdir", "")
                },
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
{
    UniValue wallets(UniValue::VARR);
    for (const auto& path : ListDatabases(GetWalletDir())) {
        UniValue wallet(UniValue::VOBJ);
        wallet.pushKV("name", path.u8string());
        wallets.push_back(wallet);
    }

    UniValue result(UniValue::VOBJ);
    result.pushKV("wallets", wallets);
    return result;
},
    };
}

static RPCHelpMan listwallets()
{
    return RPCHelpMan{"listwallets",
                "Returns a list of currently loaded wallets.\n"
                "For full information on the wallet, use \"getwalletinfo\"\n",
                {},
                RPCResult{
                    RPCResult::Type::ARR, "", "",
                    {
                        {RPCResult::Type::STR, "walletname", "the wallet name"},
                    }
                },
                RPCExamples{
                    HelpExampleCli("listwallets", "")
            + HelpExampleRpc("listwallets", "")
                },
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
{
    UniValue obj(UniValue::VARR);

    WalletContext& context = EnsureWalletContext(request.context);
    for (const std::shared_ptr<CWallet>& wallet : GetWallets(context)) {
        LOCK(wallet->cs_wallet);
        obj.push_back(wallet->GetName());
    }

    return obj;
},
    };
}

static RPCHelpMan loadwallet()
{
    return RPCHelpMan{"loadwallet",
                "\nLoads a wallet from a wallet file or directory."
                "\nNote that all wallet command-line options used when starting bitcoinoild will be"
                "\napplied to the new wallet.\n",
                {
                    {"filename", RPCArg::Type::STR, RPCArg::Optional::NO, "The wallet directory or .dat file."},
                    {"load_on_startup", RPCArg::Type::BOOL, RPCArg::Optional::OMITTED, "Save wallet name to persistent settings and load on startup. True to add wallet to startup list, false to remove, null to leave unchanged."},
                },
                RPCResult{
                    RPCResult::Type::OBJ, "", "",
                    {
                        {RPCResult::Type::STR, "name", "The wallet name if loaded successfully."},
                        {RPCResult::Type::STR, "warning", /*optional=*/true, "Warning messages, if any, related to loading the wallet. Multiple messages will be delimited by newlines. (DEPRECATED, returned only if config option -deprecatedrpc=walletwarningfield is passed.)"},
                        {RPCResult::Type::ARR, "warnings", /*optional=*/true, "Warning messages, if any, related to loading the wallet.",
                        {
                            {RPCResult::Type::STR, "", ""},
                        }},
                    }
                },
                RPCExamples{
                    HelpExampleCli("loadwallet", "\"test.dat\"")
            + HelpExampleRpc("loadwallet", "\"test.dat\"")
                },
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
{
    WalletContext& context = EnsureWalletContext(request.context);
    const std::string name(request.params[0].get_str());

    DatabaseOptions options;
    DatabaseStatus status;
    ReadDatabaseArgs(*context.args, options);
    options.require_existing = true;
    bilingual_str error;
    std::vector<bilingual_str> warnings;
    std::optional<bool> load_on_start = request.params[1].isNull() ? std::nullopt : std::optional<bool>(request.params[1].get_bool());

    {
        LOCK(context.wallets_mutex);
        if (std::any_of(context.wallets.begin(), context.wallets.end(), [&name](const auto& wallet) { return wallet->GetName() == name; })) {
            throw JSONRPCError(RPC_WALLET_ALREADY_LOADED, "Wallet \"" + name + "\" is already loaded.");
        }
    }

    std::shared_ptr<CWallet> const wallet = LoadWallet(context, name, load_on_start, options, status, error, warnings);

    HandleWalletError(wallet, status, error);

    UniValue obj(UniValue::VOBJ);
    obj.pushKV("name", wallet->GetName());
    if (wallet->chain().rpcEnableDeprecated("walletwarningfield")) {
        obj.pushKV("warning", Join(warnings, Untranslated("\n")).original);
    }
    PushWarnings(warnings, obj);

    return obj;
},
    };
}

static RPCHelpMan setwalletflag()
{
            std::string flags;
            for (auto& it : WALLET_FLAG_MAP)
                if (it.second & MUTABLE_WALLET_FLAGS)
                    flags += (flags == "" ? "" : ", ") + it.first;

    return RPCHelpMan{"setwalletflag",
                "\nChange the state of the given wallet flag for a wallet.\n",
                {
                    {"flag", RPCArg::Type::STR, RPCArg::Optional::NO, "The name of the flag to change. Current available flags: " + flags},
                    {"value", RPCArg::Type::BOOL, RPCArg::Default{true}, "The new state."},
                },
                RPCResult{
                    RPCResult::Type::OBJ, "", "",
                    {
                        {RPCResult::Type::STR, "flag_name", "The name of the flag that was modified"},
                        {RPCResult::Type::BOOL, "flag_state", "The new state of the flag"},
                        {RPCResult::Type::STR, "warnings", /*optional=*/true, "Any warnings associated with the change"},
                    }
                },
                RPCExamples{
                    HelpExampleCli("setwalletflag", "avoid_reuse")
                  + HelpExampleRpc("setwalletflag", "\"avoid_reuse\"")
                },
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
{
    std::shared_ptr<CWallet> const pwallet = GetWalletForJSONRPCRequest(request);
    if (!pwallet) return UniValue::VNULL;

    std::string flag_str = request.params[0].get_str();
    bool value = request.params[1].isNull() || request.params[1].get_bool();

    if (!WALLET_FLAG_MAP.count(flag_str)) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("Unknown wallet flag: %s", flag_str));
    }

    auto flag = WALLET_FLAG_MAP.at(flag_str);

    if (!(flag & MUTABLE_WALLET_FLAGS)) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("Wallet flag is immutable: %s", flag_str));
    }

    UniValue res(UniValue::VOBJ);

    if (pwallet->IsWalletFlagSet(flag) == value) {
        throw JSONRPCError(RPC_INVALID_PARAMETER, strprintf("Wallet flag is already set to %s: %s", value ? "true" : "false", flag_str));
    }

    res.pushKV("flag_name", flag_str);
    res.pushKV("flag_state", value);

    if (value) {
        pwallet->SetWalletFlag(flag);
    } else {
        pwallet->UnsetWalletFlag(flag);
    }

    if (flag && value && WALLET_FLAG_CAVEATS.count(flag)) {
        res.pushKV("warnings", WALLET_FLAG_CAVEATS.at(flag));
    }

    return res;
},
    };
}

static RPCHelpMan createwallet()
{
    return RPCHelpMan{
        "createwallet",
        "\nCreates and loads a new wallet.\n",
        {
            {"wallet_name", RPCArg::Type::STR, RPCArg::Optional::NO, "The name for the new wallet. If this is a path, the wallet will be created at the path location."},
            {"disable_private_keys", RPCArg::Type::BOOL, RPCArg::Default{false}, "Disable the possibility of private keys (only watchonlys are possible in this mode)."},
            {"blank", RPCArg::Type::BOOL, RPCArg::Default{false}, "Create a blank wallet. A blank wallet has no keys or HD seed. One can be set using sethdseed."},
            {"passphrase", RPCArg::Type::STR, RPCArg::Optional::OMITTED, "Encrypt the wallet with this passphrase."},
            {"avoid_reuse", RPCArg::Type::BOOL, RPCArg::Default{false}, "Keep track of coin reuse, and treat dirty and clean coins differently with privacy considerations in mind."},
            {"descriptors", RPCArg::Type::BOOL, RPCArg::Default{true}, "Create a native descriptor wallet. The wallet will use descriptors internally to handle address creation."
                                                                       " Setting to \"false\" will create a legacy wallet; however, the legacy wallet type is being deprecated and"
                                                                       " support for creating and opening legacy wallets will be removed in the future."},
            {"load_on_startup", RPCArg::Type::BOOL, RPCArg::Optional::OMITTED, "Save wallet name to persistent settings and load on startup. True to add wallet to startup list, false to remove, null to leave unchanged."},
            {"external_signer", RPCArg::Type::BOOL, RPCArg::Default{false}, "Use an external signer such as a hardware wallet. Requires -signer to be configured. Wallet creation will fail if keys cannot be fetched. Requires disable_private_keys and descriptors set to true."},
        },
        RPCResult{
            RPCResult::Type::OBJ, "", "",
            {
                {RPCResult::Type::STR, "name", "The wallet name if created successfully. If the wallet was created using a full path, the wallet_name will be the full path."},
                {RPCResult::Type::STR, "warning", /*optional=*/true, "Warning messages, if any, related to creating the wallet. Multiple messages will be delimited by newlines. (DEPRECATED, returned only if config option -deprecatedrpc=walletwarningfield is passed.)"},
                {RPCResult::Type::ARR, "warnings", /*optional=*/true, "Warning messages, if any, related to creating the wallet.",
                {
                    {RPCResult::Type::STR, "", ""},
                }},
            }
        },
        RPCExamples{
            HelpExampleCli("createwallet", "\"testwallet\"")
            + HelpExampleRpc("createwallet", "\"testwallet\"")
            + HelpExampleCliNamed("createwallet", {{"wallet_name", "descriptors"}, {"avoid_reuse", true}, {"descriptors", true}, {"load_on_startup", true}})
            + HelpExampleRpcNamed("createwallet", {{"wallet_name", "descriptors"}, {"avoid_reuse", true}, {"descriptors", true}, {"load_on_startup", true}})
        },
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
{
    WalletContext& context = EnsureWalletContext(request.context);
    uint64_t flags = 0;
    if (!request.params[1].isNull() && request.params[1].get_bool()) {
        flags |= WALLET_FLAG_DISABLE_PRIVATE_KEYS;
    }

    if (!request.params[2].isNull() && request.params[2].get_bool()) {
        flags |= WALLET_FLAG_BLANK_WALLET;
    }
    SecureString passphrase;
    passphrase.reserve(100);
    std::vector<bilingual_str> warnings;
    if (!request.params[3].isNull()) {
        passphrase = std::string_view{request.params[3].get_str()};
        if (passphrase.empty()) {
            // Empty string means unencrypted
            warnings.emplace_back(Untranslated("Empty string given as passphrase, wallet will not be encrypted."));
        }
    }

    if (!request.params[4].isNull() && request.params[4].get_bool()) {
        flags |= WALLET_FLAG_AVOID_REUSE;
    }
    if (request.params[5].isNull() || request.params[5].get_bool()) {
#ifndef USE_SQLITE
        throw JSONRPCError(RPC_WALLET_ERROR, "Compiled without sqlite support (required for descriptor wallets)");
#endif
        flags |= WALLET_FLAG_DESCRIPTORS;
    }
    if (!request.params[7].isNull() && request.params[7].get_bool()) {
#ifdef ENABLE_EXTERNAL_SIGNER
        flags |= WALLET_FLAG_EXTERNAL_SIGNER;
#else
        throw JSONRPCError(RPC_WALLET_ERROR, "Compiled without external signing support (required for external signing)");
#endif
    }

#ifndef USE_BDB
    if (!(flags & WALLET_FLAG_DESCRIPTORS)) {
        throw JSONRPCError(RPC_WALLET_ERROR, "Compiled without bdb support (required for legacy wallets)");
    }
#endif

    DatabaseOptions options;
    DatabaseStatus status;
    ReadDatabaseArgs(*context.args, options);
    options.require_create = true;
    options.create_flags = flags;
    options.create_passphrase = passphrase;
    bilingual_str error;
    std::optional<bool> load_on_start = request.params[6].isNull() ? std::nullopt : std::optional<bool>(request.params[6].get_bool());
    const std::shared_ptr<CWallet> wallet = CreateWallet(context, request.params[0].get_str(), load_on_start, options, status, error, warnings);
    if (!wallet) {
        RPCErrorCode code = status == DatabaseStatus::FAILED_ENCRYPT ? RPC_WALLET_ENCRYPTION_FAILED : RPC_WALLET_ERROR;
        throw JSONRPCError(code, error.original);
    }

    UniValue obj(UniValue::VOBJ);
    obj.pushKV("name", wallet->GetName());
    if (wallet->chain().rpcEnableDeprecated("walletwarningfield")) {
        obj.pushKV("warning", Join(warnings, Untranslated("\n")).original);
    }
    PushWarnings(warnings, obj);

    return obj;
},
    };
}

static RPCHelpMan unloadwallet()
{
    return RPCHelpMan{"unloadwallet",
                "Unloads the wallet referenced by the request endpoint otherwise unloads the wallet specified in the argument.\n"
                "Specifying the wallet name on a wallet endpoint is invalid.",
                {
                    {"wallet_name", RPCArg::Type::STR, RPCArg::DefaultHint{"the wallet name from the RPC endpoint"}, "The name of the wallet to unload. If provided both here and in the RPC endpoint, the two must be identical."},
                    {"load_on_startup", RPCArg::Type::BOOL, RPCArg::Optional::OMITTED, "Save wallet name to persistent settings and load on startup. True to add wallet to startup list, false to remove, null to leave unchanged."},
                },
                RPCResult{RPCResult::Type::OBJ, "", "", {
                    {RPCResult::Type::STR, "warning", /*optional=*/true, "Warning messages, if any, related to unloading the wallet. Multiple messages will be delimited by newlines. (DEPRECATED, returned only if config option -deprecatedrpc=walletwarningfield is passed.)"},
                    {RPCResult::Type::ARR, "warnings", /*optional=*/true, "Warning messages, if any, related to unloading the wallet.",
                    {
                        {RPCResult::Type::STR, "", ""},
                    }},
                }},
                RPCExamples{
                    HelpExampleCli("unloadwallet", "wallet_name")
            + HelpExampleRpc("unloadwallet", "wallet_name")
                },
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
{
    std::string wallet_name;
    if (GetWalletNameFromJSONRPCRequest(request, wallet_name)) {
        if (!(request.params[0].isNull() || request.params[0].get_str() == wallet_name)) {
            throw JSONRPCError(RPC_INVALID_PARAMETER, "RPC endpoint wallet and wallet_name parameter specify different wallets");
        }
    } else {
        wallet_name = request.params[0].get_str();
    }

    WalletContext& context = EnsureWalletContext(request.context);
    std::shared_ptr<CWallet> wallet = GetWallet(context, wallet_name);
    if (!wallet) {
        throw JSONRPCError(RPC_WALLET_NOT_FOUND, "Requested wallet does not exist or is not loaded");
    }

    std::vector<bilingual_str> warnings;
    {
        WalletRescanReserver reserver(*wallet);
        if (!reserver.reserve()) {
            throw JSONRPCError(RPC_WALLET_ERROR, "Wallet is currently rescanning. Abort existing rescan or wait.");
        }

        // Release the "main" shared pointer and prevent further notifications.
        // Note that any attempt to load the same wallet would fail until the wallet
        // is destroyed (see CheckUniqueFileid).
        std::optional<bool> load_on_start = request.params[1].isNull() ? std::nullopt : std::optional<bool>(request.params[1].get_bool());
        if (!RemoveWallet(context, wallet, load_on_start, warnings)) {
            throw JSONRPCError(RPC_MISC_ERROR, "Requested wallet already unloaded");
        }
    }
    UniValue result(UniValue::VOBJ);
    if (wallet->chain().rpcEnableDeprecated("walletwarningfield")) {
        result.pushKV("warning", Join(warnings, Untranslated("\n")).original);
    }
    PushWarnings(warnings, result);

    UnloadWallet(std::move(wallet));
    return result;
},
    };
}

static RPCHelpMan sethdseed()
{
    return RPCHelpMan{"sethdseed",
                "\nSet or generate a new HD wallet seed. Non-HD wallets will not be upgraded to being a HD wallet. Wallets that are already\n"
                "HD will have a new HD seed set so that new keys added to the keypool will be derived from this new seed.\n"
                "Replacing an existing HD seed is not supported for MWEB-enabled wallets. Setting an initial seed is allowed.\n"
                "\nNote that you will need to MAKE A NEW BACKUP of your wallet after setting the HD wallet seed." +
        HELP_REQUIRING_PASSPHRASE,
                {
                    {"newkeypool", RPCArg::Type::BOOL, RPCArg::Default{true}, "Whether to flush old unused addresses, including change addresses, from the keypool and regenerate it.\n"
                                         "If true, the next address from getnewaddress and change address from getrawchangeaddress will be from this new seed.\n"
                                         "If false, addresses (including change addresses if the wallet already had HD Chain Split enabled) from the existing\n"
                                         "keypool will be used until it has been depleted."},
                    {"seed", RPCArg::Type::STR, RPCArg::DefaultHint{"random seed"}, "The WIF private key to use as the new HD seed.\n"
                                         "The seed value can be retrieved using the dumpwallet command. It is the private key marked hdseed=1"},
                },
                RPCResult{RPCResult::Type::NONE, "", ""},
                RPCExamples{
                    HelpExampleCli("sethdseed", "")
            + HelpExampleCli("sethdseed", "false")
            + HelpExampleCli("sethdseed", "true \"wifkey\"")
            + HelpExampleRpc("sethdseed", "true, \"wifkey\"")
                },
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
{
    std::shared_ptr<CWallet> const pwallet = GetWalletForJSONRPCRequest(request);
    if (!pwallet) return UniValue::VNULL;

    LegacyScriptPubKeyMan& spk_man = EnsureLegacyScriptPubKeyMan(*pwallet, true);

    if (pwallet->IsWalletFlagSet(WALLET_FLAG_DISABLE_PRIVATE_KEYS)) {
        throw JSONRPCError(RPC_WALLET_ERROR, "Cannot set a HD seed to a wallet with private keys disabled");
    }

    LOCK2(pwallet->cs_wallet, spk_man.cs_KeyStore);

    // Do not do anything to non-HD wallets
    if (!pwallet->CanSupportFeature(FEATURE_HD)) {
        throw JSONRPCError(RPC_WALLET_ERROR, "Cannot set an HD seed on a non-HD wallet. Use the upgradewallet RPC in order to upgrade a non-HD wallet to HD");
    }

    EnsureWalletIsUnlocked(*pwallet);

    // Legacy MWEB key management cannot retain access to inactive keychains after seed replacement.
    if (spk_man.IsHDEnabled() && pwallet->CanSupportFeature(FEATURE_MWEB)) {
        throw JSONRPCError(RPC_WALLET_ERROR, "Cannot replace the HD seed of an MWEB-enabled wallet");
    }

    bool flush_key_pool = true;
    if (!request.params[0].isNull()) {
        flush_key_pool = request.params[0].get_bool();
    }

    CPubKey master_pub_key;
    if (request.params[1].isNull()) {
        master_pub_key = spk_man.GenerateNewSeed();
    } else {
        CKey key = DecodeSecret(request.params[1].get_str());
        if (!key.IsValid()) {
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Invalid private key");
        }

        if (HaveKey(spk_man, key)) {
            throw JSONRPCError(RPC_INVALID_ADDRESS_OR_KEY, "Already have this key (either as an HD seed or as a loose private key)");
        }

        master_pub_key = spk_man.DeriveNewSeed(key);
    }

    spk_man.SetHDSeed(master_pub_key);
    if (flush_key_pool) spk_man.NewKeyPool();

    return UniValue::VNULL;
},
    };
}

static RPCHelpMan upgradewallet()
{
    return RPCHelpMan{"upgradewallet",
        "\nUpgrade the wallet. Upgrades to the latest version if no version number is specified.\n"
        "New keys may be generated and a new wallet backup will need to be made.",
        {
            {"version", RPCArg::Type::NUM, RPCArg::Default{int{FEATURE_LATEST}}, "The version number to upgrade to. Default is the latest wallet version."}
        },
        RPCResult{
            RPCResult::Type::OBJ, "", "",
            {
                {RPCResult::Type::STR, "wallet_name", "Name of wallet this operation was performed on"},
                {RPCResult::Type::NUM, "previous_version", "Version of wallet before this operation"},
                {RPCResult::Type::NUM, "current_version", "Version of wallet after this operation"},
                {RPCResult::Type::STR, "result", /*optional=*/true, "Description of result, if no error"},
                {RPCResult::Type::STR, "error", /*optional=*/true, "Error message (if there is one)"}
            },
        },
        RPCExamples{
            HelpExampleCli("upgradewallet", "169900")
            + HelpExampleRpc("upgradewallet", "169900")
        },
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
{
    std::shared_ptr<CWallet> const pwallet = GetWalletForJSONRPCRequest(request);
    if (!pwallet) return UniValue::VNULL;

    EnsureWalletIsUnlocked(*pwallet);

    int version = 0;
    if (!request.params[0].isNull()) {
        version = request.params[0].getInt<int>();
    }
    bilingual_str error;
    const int previous_version{pwallet->GetVersion()};
    const bool wallet_upgraded{pwallet->UpgradeWallet(version, error)};
    const int current_version{pwallet->GetVersion()};
    std::string result;

    if (wallet_upgraded) {
        if (previous_version == current_version) {
            result = "Already at latest version. Wallet version unchanged.";
        } else {
            result = strprintf("Wallet upgraded successfully from version %i to version %i.", previous_version, current_version);
        }
    }

    UniValue obj(UniValue::VOBJ);
    obj.pushKV("wallet_name", pwallet->GetName());
    obj.pushKV("previous_version", previous_version);
    obj.pushKV("current_version", current_version);
    if (!result.empty()) {
        obj.pushKV("result", result);
    } else {
        CHECK_NONFATAL(!error.empty());
        obj.pushKV("error", error.original);
    }
    return obj;
},
    };
}

RPCHelpMan simulaterawtransaction()
{
    return RPCHelpMan{"simulaterawtransaction",
        "\nCalculate the balance change resulting in the signing and broadcasting of the given transaction(s).\n",
        {
            {"rawtxs", RPCArg::Type::ARR, RPCArg::Optional::OMITTED, "An array of hex strings of raw transactions.\n",
                {
                    {"rawtx", RPCArg::Type::STR_HEX, RPCArg::Optional::OMITTED, ""},
                },
            },
            {"options", RPCArg::Type::OBJ_USER_KEYS, RPCArg::Optional::OMITTED, "Options",
                {
                    {"include_watchonly", RPCArg::Type::BOOL, RPCArg::DefaultHint{"true for watch-only wallets, otherwise false"}, "Whether to include watch-only addresses (see RPC importaddress)"},
                },
            },
        },
        RPCResult{
            RPCResult::Type::OBJ, "", "",
            {
                {RPCResult::Type::STR_AMOUNT, "balance_change", "The wallet balance change (negative means decrease)."},
            }
        },
        RPCExamples{
            HelpExampleCli("simulaterawtransaction", "[\"myhex\"]")
            + HelpExampleRpc("simulaterawtransaction", "[\"myhex\"]")
        },
    [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
{
    const std::shared_ptr<const CWallet> rpc_wallet = GetWalletForJSONRPCRequest(request);
    if (!rpc_wallet) return UniValue::VNULL;
    const CWallet& wallet = *rpc_wallet;

    LOCK(wallet.cs_wallet);

    UniValue include_watchonly(UniValue::VNULL);
    if (request.params[1].isObject()) {
        UniValue options = request.params[1];
        RPCTypeCheckObj(options,
            {
                {"include_watchonly", UniValueType(UniValue::VBOOL)},
            },
            true, true);

        include_watchonly = options["include_watchonly"];
    }

    isminefilter filter = ISMINE_SPENDABLE;
    if (ParseIncludeWatchonly(include_watchonly, wallet)) {
        filter |= ISMINE_WATCH_ONLY;
    }

    const auto& txs = request.params[0].get_array();
    CAmount changes{0};
    std::map<COutPoint, CAmount> new_utxos; // UTXO:s that were made available in transaction array
    std::set<COutPoint> spent;

    for (size_t i = 0; i < txs.size(); ++i) {
        CMutableTransaction mtx;
        if (!DecodeHexTx(mtx, txs[i].get_str(), /* try_no_witness */ true, /* try_witness */ true)) {
            throw JSONRPCError(RPC_DESERIALIZATION_ERROR, "Transaction hex string decoding failure.");
        }

        // Fetch previous transactions (inputs)
        std::map<AnyOutputID, AnyCoin> coins;
        for (const AnyInput& tx_input : mtx.GetInputs()) {
            coins[tx_input.GetID()]; // Create empty map entry keyed by prevout.
        }
        wallet.chain().findCoins(coins);

        // Fetch debit; we are *spending* these; if the transaction is signed and
        // broadcast, we will lose everything in these
        for (const auto& txin : mtx.vin) {
            const auto& outpoint = txin.prevout;
            if (spent.count(outpoint)) {
                throw JSONRPCError(RPC_INVALID_PARAMETER, "Transaction(s) are spending the same output more than once");
            }
            if (new_utxos.count(outpoint)) {
                changes -= new_utxos.at(outpoint);
                new_utxos.erase(outpoint);
            } else {
                if (coins.at(outpoint).IsSpent()) {
                    throw JSONRPCError(RPC_INVALID_PARAMETER, "One or more transaction inputs are missing or have been spent already");
                }
                changes -= wallet.GetDebit(txin, filter);
            }
            spent.insert(outpoint);
        }

        // Iterate over outputs; we are *receiving* these, if the wallet considers
        // them "mine"; if the transaction is signed and broadcast, we will receive
        // everything in these
        // Also populate new_utxos in case these are spent in later transactions

        const auto& hash = mtx.GetHash();
        for (size_t i = 0; i < mtx.vout.size(); ++i) {
            const auto& txout = mtx.vout[i];
            COutPoint outpoint(hash, i);
            bool is_mine = 0 < (wallet.IsMine(AnyOutput(outpoint, txout)) & filter);
            changes += new_utxos[outpoint] = is_mine ? txout.nValue : 0;
        }
    }

    UniValue result(UniValue::VOBJ);
    result.pushKV("balance_change", ValueFromAmount(changes));

    return result;
}
    };
}

static RPCHelpMan migratewallet()
{
    return RPCHelpMan{"migratewallet",
        "EXPERIMENTAL warning: This call may not work as expected and may be changed in future releases\n"
        "\nMigrate the wallet to a descriptor wallet.\n"
        "A new wallet backup will need to be made.\n"
        "\nThe migration process will create a backup of the wallet before migrating. This backup\n"
        "file will be named <wallet name>-<timestamp>.legacy.bak and can be found in the directory\n"
        "for this wallet. In the event of an incorrect migration, the backup can be restored using restorewallet."
        "\nEncrypted wallets must have the passphrase provided as an argument to this call.",
        {
            {"wallet_name", RPCArg::Type::STR, RPCArg::DefaultHint{"the wallet name from the RPC endpoint"}, "The name of the wallet to migrate. If provided both here and in the RPC endpoint, the two must be identical."},
            {"passphrase", RPCArg::Type::STR, RPCArg::Optional::OMITTED, "The wallet passphrase"},
        },
        RPCResult{
            RPCResult::Type::OBJ, "", "",
            {
                {RPCResult::Type::STR, "wallet_name", "The name of the primary migrated wallet"},
                {RPCResult::Type::STR, "watchonly_name", /*optional=*/true, "The name of the migrated wallet containing the watchonly scripts"},
                {RPCResult::Type::STR, "solvables_name", /*optional=*/true, "The name of the migrated wallet containing solvable but not watched scripts"},
                {RPCResult::Type::STR, "backup_path", "The location of the backup of the original wallet"},
            }
        },
        RPCExamples{
            HelpExampleCli("migratewallet", "")
            + HelpExampleRpc("migratewallet", "")
        },
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
        {
            std::string wallet_name;
            if (GetWalletNameFromJSONRPCRequest(request, wallet_name)) {
                if (!(request.params[0].isNull() || request.params[0].get_str() == wallet_name)) {
                    throw JSONRPCError(RPC_INVALID_PARAMETER, "RPC endpoint wallet and wallet_name parameter specify different wallets");
                }
            } else {
                if (request.params[0].isNull()) {
                    throw JSONRPCError(RPC_INVALID_PARAMETER, "Either RPC endpoint wallet or wallet_name parameter must be provided");
                }
                wallet_name = request.params[0].get_str();
            }

            SecureString wallet_pass;
            wallet_pass.reserve(100);
            if (!request.params[1].isNull()) {
                wallet_pass = std::string_view{request.params[1].get_str()};
            }

            WalletContext& context = EnsureWalletContext(request.context);
            util::Result<MigrationResult> res = MigrateLegacyToDescriptor(wallet_name, wallet_pass, context);
            if (!res) {
                throw JSONRPCError(RPC_WALLET_ERROR, util::ErrorString(res).original);
            }

            UniValue r{UniValue::VOBJ};
            r.pushKV("wallet_name", res->wallet_name);
            if (res->watchonly_wallet) {
                r.pushKV("watchonly_name", res->watchonly_wallet->GetName());
            }
            if (res->solvables_wallet) {
                r.pushKV("solvables_name", res->solvables_wallet->GetName());
            }
            r.pushKV("backup_path", res->backup_path.u8string());

            return r;
        },
    };
}

// addresses
RPCHelpMan getaddressinfo();
RPCHelpMan getnewaddress();
RPCHelpMan getrawchangeaddress();
RPCHelpMan setlabel();
RPCHelpMan listaddressgroupings();
RPCHelpMan addmultisigaddress();
RPCHelpMan keypoolrefill();
RPCHelpMan newkeypool();
RPCHelpMan getaddressesbylabel();
RPCHelpMan listlabels();
#ifdef ENABLE_EXTERNAL_SIGNER
RPCHelpMan walletdisplayaddress();
#endif // ENABLE_EXTERNAL_SIGNER

// backup
RPCHelpMan dumpprivkey();
RPCHelpMan importprivkey();
RPCHelpMan importaddress();
RPCHelpMan importpubkey();
RPCHelpMan dumpwallet();
RPCHelpMan importwallet();
RPCHelpMan importprunedfunds();
RPCHelpMan removeprunedfunds();
RPCHelpMan importmulti();
RPCHelpMan importdescriptors();
RPCHelpMan listdescriptors();
RPCHelpMan backupwallet();
RPCHelpMan restorewallet();

// coins
RPCHelpMan getreceivedbyaddress();
RPCHelpMan getreceivedbylabel();
RPCHelpMan getbalance();
RPCHelpMan getunconfirmedbalance();
RPCHelpMan lockunspent();
RPCHelpMan listlockunspent();
RPCHelpMan getbalances();
RPCHelpMan listunspent();

// encryption
RPCHelpMan walletpassphrase();
RPCHelpMan walletpassphrasechange();
RPCHelpMan walletlock();
RPCHelpMan encryptwallet();

// spend
RPCHelpMan sendtoaddress();
RPCHelpMan exitmweb();
RPCHelpMan exportpqsecret();
RPCHelpMan importpqsecret();
RPCHelpMan sendmany();
RPCHelpMan settxfee();
RPCHelpMan fundrawtransaction();
RPCHelpMan bumpfee();
RPCHelpMan psbtbumpfee();
RPCHelpMan send();
RPCHelpMan sendall();
RPCHelpMan walletprocesspsbt();
RPCHelpMan walletcreatefundedpsbt();
RPCHelpMan signrawtransactionwithwallet();

// signmessage
RPCHelpMan signmessage();

// transactions
RPCHelpMan listreceivedbyaddress();
RPCHelpMan listreceivedbylabel();
RPCHelpMan listtransactions();
RPCHelpMan listwallettransactions();
RPCHelpMan listsinceblock();
RPCHelpMan gettransaction();
RPCHelpMan abandontransaction();
RPCHelpMan rescanblockchain();
RPCHelpMan abortrescan();

/** The coinbase destination a loaded wallet uses for getauxblock.  It is
 *  kept until a block it paid is accepted, so that repeated work requests do
 *  not use up the keypool.  The weak pointer detects a wallet that was
 *  unloaded, possibly replaced by another one at the same address.  */
struct AuxblockDestination {
    std::weak_ptr<CWallet> wallet;
    CTxDestination dest;
};
static GlobalMutex g_getauxblock_mutex;
static std::map<const CWallet*, AuxblockDestination> g_getauxblock_destinations GUARDED_BY(g_getauxblock_mutex);
/** The wallet that requested each job and the payout script of its block, so that an accepted proof renews
 *  the destination of the wallet it paid, whichever wallet submitted it, and only if the block paid the
 *  destination that wallet still keeps (an older template submitted after a new address was handed out must
 *  not use up that address). A block submitted with submitauxblock is seen through the wallet's
 *  notifications (CWallet::m_auxblock_payout_paid).  */
struct AuxblockJob {
    std::weak_ptr<CWallet> wallet;
    CScript payout;
};
static std::map<uint256, AuxblockJob> g_getauxblock_jobs GUARDED_BY(g_getauxblock_mutex);
/** Bound on remembered jobs; old ones only matter for address renewal.  */
static constexpr size_t MAX_GETAUXBLOCK_JOBS{10000};
/** BTCOIL-PQ-001: from CWallet::PQ_PREPARE_BLOCKS before PQHeight, getauxblock warns if the wallet could not
 *  pay the reward to a new post-quantum address without being unlocked: it has no post-quantum keys, or
 *  fewer than this many derived ahead while it is locked. Also from Phase A, where running out stops mining.  */
static constexpr unsigned int PQ_AUXBLOCK_MIN_UNUSED{10};
/** The last height for which the warning was logged (once per block, not per call).  */
static int g_getauxblock_warned_height GUARDED_BY(g_getauxblock_mutex){-1};
/** The last height for which the classical fallback was logged.  */
static int g_getauxblock_fallback_warned_height GUARDED_BY(g_getauxblock_mutex){-1};

static RPCHelpMan getauxblock()
{
    return RPCHelpMan{"getauxblock",
        "\nCreates or submits a merge-mined block, paying the reward to this wallet.\n"
        "\nWithout arguments, returns the data needed to merge-mine a block.\n"
        "With hash and auxpow, submits the proof for a block returned earlier.\n"
        "Stratum servers that need a fixed payout address should use createauxblock.\n",
        {
            {"hash", RPCArg::Type::STR_HEX, RPCArg::Optional::OMITTED, "Hash of the block to submit"},
            {"auxpow", RPCArg::Type::STR_HEX, RPCArg::Optional::OMITTED, "Serialised auxpow found"},
        },
        {
            RPCResult{"without arguments",
                RPCResult::Type::OBJ, "", "",
                {
                    {RPCResult::Type::STR_HEX, "hash", "hash of the created block"},
                    {RPCResult::Type::NUM, "chainid", "chain ID for this block"},
                    {RPCResult::Type::STR_HEX, "previousblockhash", "hash of the previous block"},
                    {RPCResult::Type::NUM, "coinbasevalue", "value of the block's coinbase"},
                    {RPCResult::Type::STR_HEX, "bits", "compressed target of the block"},
                    {RPCResult::Type::NUM, "height", "height of the block"},
                    {RPCResult::Type::STR_HEX, "_target", "target in reversed byte order, deprecated"},
                    {RPCResult::Type::STR_HEX, "target", "same value as _target, for stratum servers that read this name"},
                    {RPCResult::Type::STR, "warning", /*optional=*/true, "present near and after the post-quantum activation height if the wallet must be unlocked (or keypoolrefill run) to keep paying new post-quantum addresses, and when this call created the wallet's post-quantum keys (back the wallet up again)"},
                },
            },
            RPCResult{"with hash and auxpow",
                RPCResult::Type::BOOL, "", "whether the submitted block was correct"
            },
        },
        RPCExamples{
            HelpExampleCli("getauxblock", "")
            + HelpExampleCli("getauxblock", "\"hash\" \"serialised auxpow\"")
            + HelpExampleRpc("getauxblock", "")
        },
        [&](const RPCHelpMan& self, const JSONRPCRequest& request) -> UniValue
{
    if (request.params.size() == 1) {
        throw JSONRPCError(RPC_INVALID_PARAMS, "hash and auxpow must be given together");
    }

    const std::shared_ptr<CWallet> pwallet = GetWalletForJSONRPCRequest(request);
    if (!pwallet) return UniValue::VNULL;

    interfaces::Chain& chain = pwallet->chain();

    // BTCOIL-PQ-001: the payout address type depends on the height of the next block.
    if (request.params.empty()) pwallet->BlockUntilSyncedToCurrentChain();

    LOCK(g_getauxblock_mutex);
    if (request.params.empty()) {
        for (auto it = g_getauxblock_destinations.begin(); it != g_getauxblock_destinations.end();) {
            it = it->second.wallet.expired() ? g_getauxblock_destinations.erase(it) : std::next(it);
        }
        const Consensus::Params& consensus = Params().GetConsensus();
        // BTCOIL-PQ-001: the payout type follows the height of the block that is built, taken from the chain and
        // not from the wallet (which may lag it by a block). If the chain moves between choosing the payout and
        // building the block, createauxblock refuses a payout of the wrong stage: choose again.
        bool created_pq_keys{false}; // this call created the wallet's post-quantum secret (kept across the attempts)
        for (int attempt{0};; ++attempt) {
            const int block_height{chain.getHeight().value_or(-1) + 1};
            const bool pay_pq{consensus.IsPQActive(block_height)};
            // From PQHeight until Phase A a classical payout is still valid. A wallet that cannot pay a new
            // post-quantum address now (locked, and its post-quantum keys were never created or none is left
            // derived ahead) pays a classical address of its own instead of failing; from Phase A it fails.
            // An unlocked wallet always pays a P2MR address: GetNewCoinbaseDestination creates the post-quantum
            // keys if the wallet has none yet.
            bool classical_fallback{false};
            CScript script_pub_key;
            {
                LOCK(pwallet->cs_wallet);
                if (pay_pq && !consensus.IsPQPhaseA(block_height)) {
                    const PQScriptPubKeyMan* pq_man = pwallet->GetPQScriptPubKeyMan();
                    const bool pq_usable{!pwallet->IsLocked() || (pq_man && pq_man->IsSetUp() && pq_man->CanGetAddresses(KeyPurpose::EXTERNAL))};
                    classical_fallback = !pq_usable;
                }
                auto it = g_getauxblock_destinations.find(pwallet.get());
                // The cached payout must still be spendable by this very wallet: never a script that is only
                // watched, and a P2MR one only if the post-quantum key manager holds its key AND handed it out
                // (index below the counter on disk). IsMine alone is not enough: a key derived ahead is IsMine too,
                // and handing it out from the cache would not advance the counter (the cache is per wallet
                // instance, so a reloaded wallet starts afresh; this is the second line of defence).
                const auto still_ours = [&](const CTxDestination& dest) EXCLUSIVE_LOCKS_REQUIRED(pwallet->cs_wallet) {
                    const CScript script{GetScriptForDestination(dest)};
                    if (script.IsPayToMerkleRoot()) {
                        const PQScriptPubKeyMan* pq_man = pwallet->GetPQScriptPubKeyMan();
                        return pq_man && pq_man->IsMine(script) == ISMINE_SPENDABLE && pq_man->IsHandedOut(script);
                    }
                    return (pwallet->IsMine(dest) & ISMINE_SPENDABLE) != 0;
                };
                // A payout the coinbase of a connected block already paid (for example a template submitted with
                // submitauxblock) is not used again: a new address for the next block.
                const auto paid = [&](const CTxDestination& dest) EXCLUSIVE_LOCKS_REQUIRED(pwallet->cs_wallet) {
                    return pwallet->m_auxblock_payout_paid && pwallet->m_auxblock_payout == GetScriptForDestination(dest);
                };
                if (it != g_getauxblock_destinations.end()
                    && (it->second.wallet.lock() != pwallet || !still_ours(it->second.dest) || paid(it->second.dest))) {
                    g_getauxblock_destinations.erase(it);
                    it = g_getauxblock_destinations.end();
                }
                // A cached payout address must match the stage of the block being built. A classical one is
                // invalid from Phase A; a P2MR one is anyone-can-spend if a reorg took the chain below PQHeight.
                if (it != g_getauxblock_destinations.end()
                    && GetScriptForDestination(it->second.dest).IsPayToMerkleRoot() != pay_pq
                    && !(classical_fallback && !GetScriptForDestination(it->second.dest).IsPayToMerkleRoot())) {
                    g_getauxblock_destinations.erase(it);
                    it = g_getauxblock_destinations.end();
                }
                if (it == g_getauxblock_destinations.end()) {
                    const PQScriptPubKeyMan* pq_before = pwallet->GetPQScriptPubKeyMan();
                    const bool had_pq_keys{pq_before && pq_before->HasAnyState()};
                    auto dest = classical_fallback ? util::Result<CTxDestination>{util::Error{}}
                                                   : pwallet->GetNewCoinbaseDestination(pwallet->m_default_address_type, block_height);
                    if (!dest && pay_pq && !consensus.IsPQPhaseA(block_height)) {
                        // The classical fallback (also when a post-quantum address could not be handed out for
                        // another reason): a classical key of this wallet, if it has any.
                        const std::string pq_error{util::ErrorString(dest).original};
                        dest = pwallet->GetNewClassicalCoinbaseDestination(pwallet->m_default_address_type);
                        if (dest) {
                            classical_fallback = true;
                            if (g_getauxblock_fallback_warned_height != block_height) {
                                g_getauxblock_fallback_warned_height = block_height;
                                pwallet->WalletLogPrintf("getauxblock: WARNING: block %d pays a classical address of this wallet: it cannot pay a new post-quantum (P2MR) address now%s. "
                                                         "From block %d (Phase A) classical payouts are invalid and getauxblock fails unless the wallet has post-quantum keys: "
                                                         "unlock it (walletpassphrase) and run keypoolrefill.\n",
                                                         block_height, pq_error.empty() ? "" : " (" + pq_error + ")", consensus.PQPhaseAHeight);
                            }
                        } else if (!pq_error.empty()) {
                            dest = util::Error{Untranslated(pq_error)};
                        }
                    }
                    if (!dest) {
                        std::string error{util::ErrorString(dest).original};
                        if (pay_pq) {
                            if (consensus.IsPQPhaseA(block_height)) {
                                error += strprintf(" From block %d (Phase A) every block reward must go to a post-quantum (P2MR) address, so getauxblock can no longer pay a classical one.", consensus.PQPhaseAHeight);
                            }
                            error += strprintf(" From block %d getauxblock pays every block to a new post-quantum (P2MR) address of this wallet. "
                                               "Unlock the wallet (walletpassphrase) and run keypoolrefill so that post-quantum addresses are derived ahead, "
                                               "or mine with createauxblock and a fixed P2MR address.", consensus.PQHeight);
                        }
                        throw JSONRPCError(RPC_WALLET_KEYPOOL_RAN_OUT, error);
                    }
                    if (!had_pq_keys && GetScriptForDestination(*dest).IsPayToMerkleRoot()) created_pq_keys = true;
                    it = g_getauxblock_destinations.emplace(pwallet.get(), AuxblockDestination{pwallet, *dest}).first;
                }
                script_pub_key = GetScriptForDestination(it->second.dest);
                if (pwallet->m_auxblock_payout != script_pub_key) {
                    pwallet->m_auxblock_payout = script_pub_key;
                    pwallet->m_auxblock_payout_paid = false;
                }
            }
            UniValue job;
            try {
                job = chain.createAuxBlock(script_pub_key);
            } catch (const UniValue& e) {
                // The stage check of createauxblock (CheckPQCoinbaseScript): the chain moved past a boundary.
                if (attempt < 2 && find_value(e, "code").isNum() && find_value(e, "code").getInt<int>() == RPC_INVALID_ADDRESS_OR_KEY) continue;
                throw;
            }
            // Re-check against the block actually built before handing it out. A classical payout is valid below
            // Phase A, but from PQHeight only as the fallback above.
            const int job_height{find_value(job, "height").getInt<int>()};
            const bool payout_ok{script_pub_key.IsPayToMerkleRoot() ? consensus.IsPQActive(job_height)
                                                                     : !consensus.IsPQPhaseA(job_height) && (!consensus.IsPQActive(job_height) || classical_fallback)};
            if (!payout_ok) {
                if (attempt < 2) continue;
                throw JSONRPCError(RPC_MISC_ERROR, "The chain moved across a post-quantum stage while the block was built: call getauxblock again");
            }
            std::string job_warning;
            if (created_pq_keys) {
                // The secret is random and not in any earlier backup: say so to an operator who only sees RPC results.
                job_warning = "getauxblock created the post-quantum (P2MR) keys of this wallet to pay this block. " + PQBackupWarning();
                pwallet->WalletLogPrintf("getauxblock: %s\n", job_warning);
            }
            if (consensus.PQHeight != std::numeric_limits<int>::max() && job_height >= consensus.PQHeight - CWallet::PQ_PREPARE_BLOCKS) {
                if (const auto why = pwallet->PQAddressesNeedUnlock(PQ_AUXBLOCK_MIN_UNUSED)) {
                    // From Phase A there is no classical fallback: a locked wallet stops mining when its last
                    // post-quantum address derived ahead is used (one per block found, -pqkeypool of them after
                    // each unlock). Say so before it happens.
                    const std::string warning{consensus.IsPQPhaseA(job_height)
                        ? strprintf("getauxblock pays every block to a new post-quantum (P2MR) address, but %s. "
                                    "A locked wallet cannot derive more: when none is left getauxblock fails and this node mines no block. "
                                    "Unlock the wallet (walletpassphrase) and run keypoolrefill (-pqkeypool sets how many addresses are derived ahead), "
                                    "or mine with createauxblock and a fixed P2MR address.", why->original)
                        : strprintf("From block %d getauxblock pays every block to a new post-quantum (P2MR) address, but %s. "
                                    "Until block %d (Phase A) it then pays a classical address of this wallet instead; from Phase A classical payouts are invalid "
                                    "and getauxblock fails unless the wallet has post-quantum keys. "
                                    "Unlock the wallet (walletpassphrase) and run keypoolrefill, or mine with createauxblock and a fixed P2MR address.",
                                    consensus.PQHeight, why->original, consensus.PQPhaseAHeight)};
                    job_warning += (job_warning.empty() ? "" : " ") + warning;
                    if (g_getauxblock_warned_height != job_height) {
                        g_getauxblock_warned_height = job_height;
                        pwallet->WalletLogPrintf("getauxblock: %s\n", warning);
                    }
                }
            }
            if (!job_warning.empty()) job.pushKV("warning", job_warning);
            if (g_getauxblock_jobs.size() >= MAX_GETAUXBLOCK_JOBS) g_getauxblock_jobs.clear();
            g_getauxblock_jobs[uint256S(job["hash"].get_str())] = AuxblockJob{pwallet, script_pub_key};
            return job;
        }
    }

    const std::string& hash = request.params[0].get_str();
    const bool accepted = chain.submitAuxBlock(hash, request.params[1].get_str());
    if (accepted) {
        const auto job = g_getauxblock_jobs.find(uint256S(hash));
        if (job != g_getauxblock_jobs.end()) {
            if (const auto creator = job->second.wallet.lock()) {
                const auto dest = g_getauxblock_destinations.find(creator.get());
                if (dest != g_getauxblock_destinations.end() && GetScriptForDestination(dest->second.dest) == job->second.payout) {
                    g_getauxblock_destinations.erase(dest);
                }
            }
            g_getauxblock_jobs.erase(job);
        }
    }
    return accepted;
},
    };
}

Span<const CRPCCommand> GetWalletRPCCommands()
{
    static const CRPCCommand commands[]{
        {"mining", &getauxblock},
        {"rawtransactions", &fundrawtransaction},
        {"wallet", &abandontransaction},
        {"wallet", &abortrescan},
        {"wallet", &addmultisigaddress},
        {"wallet", &backupwallet},
        {"wallet", &bumpfee},
        {"wallet", &psbtbumpfee},
        {"wallet", &createwallet},
        {"wallet", &restorewallet},
        {"wallet", &dumpprivkey},
        {"wallet", &dumpwallet},
        {"wallet", &encryptwallet},
        {"wallet", &exitmweb},
        {"wallet", &exportpqsecret},
        {"wallet", &importpqsecret},
        {"wallet", &getaddressesbylabel},
        {"wallet", &getaddressinfo},
        {"wallet", &getbalance},
        {"wallet", &getnewaddress},
        {"wallet", &getrawchangeaddress},
        {"wallet", &getreceivedbyaddress},
        {"wallet", &getreceivedbylabel},
        {"wallet", &gettransaction},
        {"wallet", &getunconfirmedbalance},
        {"wallet", &getbalances},
        {"wallet", &getwalletinfo},
        {"wallet", &importaddress},
        {"wallet", &importdescriptors},
        {"wallet", &importmulti},
        {"wallet", &importprivkey},
        {"wallet", &importprunedfunds},
        {"wallet", &importpubkey},
        {"wallet", &importwallet},
        {"wallet", &keypoolrefill},
        {"wallet", &listaddressgroupings},
        {"wallet", &listdescriptors},
        {"wallet", &listlabels},
        {"wallet", &listlockunspent},
        {"wallet", &listreceivedbyaddress},
        {"wallet", &listreceivedbylabel},
        {"wallet", &listsinceblock},
        {"wallet", &listtransactions},
        {"wallet", &listunspent},
        {"wallet", &listwalletdir},
        {"wallet", &listwallets},
        {"wallet", &listwallettransactions},
        {"wallet", &loadwallet},
        {"wallet", &lockunspent},
        {"wallet", &migratewallet},
        {"wallet", &newkeypool},
        {"wallet", &removeprunedfunds},
        {"wallet", &rescanblockchain},
        {"wallet", &send},
        {"wallet", &sendmany},
        {"wallet", &sendtoaddress},
        {"wallet", &sethdseed},
        {"wallet", &setlabel},
        {"wallet", &settxfee},
        {"wallet", &setwalletflag},
        {"wallet", &signmessage},
        {"wallet", &signrawtransactionwithwallet},
        {"wallet", &simulaterawtransaction},
        {"wallet", &sendall},
        {"wallet", &unloadwallet},
        {"wallet", &upgradewallet},
        {"wallet", &walletcreatefundedpsbt},
#ifdef ENABLE_EXTERNAL_SIGNER
        {"wallet", &walletdisplayaddress},
#endif // ENABLE_EXTERNAL_SIGNER
        {"wallet", &walletlock},
        {"wallet", &walletpassphrase},
        {"wallet", &walletpassphrasechange},
        {"wallet", &walletprocesspsbt},
    };
    return commands;
}
} // namespace wallet
