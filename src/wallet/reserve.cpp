#include <wallet/reserve.h>
#include <wallet/pqscriptpubkeyman.h>
#include <wallet/scriptpubkeyman.h>
#include <wallet/wallet.h>

using namespace wallet;

util::Result<CTxDestination> ReserveDestination::GetReservedDestination(bool internal)
{
    // Legacy MWEB wallets share one keypool for receive and change addresses.
    const bool use_internal = internal && (type != OutputType::MWEB || pwallet->IsWalletFlagSet(WALLET_FLAG_DESCRIPTORS));

    m_spk_man = pwallet->GetScriptPubKeyMan(type, use_internal);
    if (type != OutputType::MWEB && pwallet->IsPQActive()) {
        // BTCOIL-PQ-001: from PQHeight every new receive and change address is post-quantum (P2MR).
        // The keys may have to be created here, which writes to the wallet (as TopUp below does too).
        if (auto error = WITH_LOCK(pwallet->cs_wallet, return pwallet->PQAddressBlockedByRescan())) return util::Error{*error};
        auto pq = const_cast<CWallet*>(pwallet)->GetOrCreatePQScriptPubKeyMan();
        if (!pq) return util::Error{util::ErrorString(pq)};
        m_spk_man = *pq;
    }
    if (!m_spk_man) {
        return util::Error{strprintf(_("Error: No %s addresses available."), FormatOutputType(type))};
    }

    if (nIndex == -1) {
        m_spk_man->TopUp();

        CKeyPool keypool;
        auto op_address = m_spk_man->GetReservedDestination(type, use_internal, nIndex, keypool);
        if (!op_address) return op_address;
        address = *op_address;
        fInternal = keypool.fInternal;
    }

    return address;
}

void ReserveDestination::KeepDestination()
{
    if (nIndex != -1) {
        m_spk_man->KeepDestination(nIndex, type);
    }
    nIndex = -1;
    address = CNoDestination();
}

void ReserveDestination::ReturnDestination()
{
    if (nIndex != -1) {
        KeyPurpose purpose = GetPurpose(type, fInternal);
        m_spk_man->ReturnDestination(nIndex, purpose, address);
    }
    nIndex = -1;
    address = CNoDestination();
}
