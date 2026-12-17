// Copyright (c) 2021-2022 The Bitcoin Core developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOINOIL_WALLET_RECEIVE_H
#define BITCOINOIL_WALLET_RECEIVE_H

#include <consensus/amount.h>
#include <mweb/mweb_wallet.h>
#include <wallet/componentid.h>
#include <wallet/transaction.h>
#include <wallet/types.h>
#include <wallet/wallet.h>

namespace wallet {
isminetype InputIsMine(const CWallet& wallet, const AnyInput& input) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet);

/** Returns whether all of the inputs match the filter */
bool AllInputsMine(const CWallet& wallet, const CWalletTx& wtx, const isminefilter& filter);

CAmount OutputGetCredit(const CWallet& wallet, const CWalletTx& wtx, const AnyOutputID& output_id, const isminefilter& filter);
CAmount TxGetCredit(const CWallet& wallet, const CWalletTx& wtx, const isminefilter& filter);

bool AddressIsChange(const CWallet& wallet, const GenericAddress& address) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet);
bool ScriptIsChange(const CWallet& wallet, const CScript& script) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet);
bool OutputIsChange(const CWallet& wallet, const CWalletTx& wtx, const AnyOutputID& output_id) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet);
CAmount TxGetChange(const CWallet& wallet, const CWalletTx& wtx);

CAmount CachedTxGetCredit(const CWallet& wallet, const CWalletTx& wtx, const isminefilter& filter)
    EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet);
//! filter decides which addresses will count towards the debit
CAmount CachedTxGetDebit(const CWallet& wallet, const CWalletTx& wtx, const isminefilter& filter);
CAmount CachedTxGetChange(const CWallet& wallet, const CWalletTx& wtx);
CAmount CachedTxGetImmatureCredit(const CWallet& wallet, const CWalletTx& wtx, const isminefilter& filter)
    EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet);
CAmount CachedTxGetAvailableCredit(const CWallet& wallet, const CWalletTx& wtx, const isminefilter& filter = ISMINE_SPENDABLE)
    EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet);
CAmount CachedTxGetFee(const CWallet& wallet, const CWalletTx& wtx, const isminefilter& filter);
struct COutputEntry
{
    CTxDestination destination;
    CAmount amount;
    GenericComponentID component_id;
};
void CachedTxGetAmounts(const CWallet& wallet, const CWalletTx& wtx,
                        std::list<COutputEntry>& listReceived,
                        std::list<COutputEntry>& listSent,
                        CAmount& nFee, const isminefilter& filter,
                        bool include_change);
bool CachedTxIsFromMe(const CWallet& wallet, const CWalletTx& wtx, const isminefilter& filter);
bool CachedTxIsTrusted(const CWallet& wallet, const CWalletTx& wtx, std::set<uint256>& trusted_parents) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet);
bool CachedTxIsTrusted(const CWallet& wallet, const CWalletTx& wtx);

struct Balance {
    CAmount m_mine_trusted{0};           //!< Trusted, at depth=GetBalance.min_depth or more
    CAmount m_mine_untrusted_pending{0}; //!< Untrusted, but in mempool (pending)
    CAmount m_mine_immature{0};          //!< Immature coinbases in the main chain
    CAmount m_watchonly_trusted{0};
    CAmount m_watchonly_untrusted_pending{0};
    CAmount m_watchonly_immature{0};
    //! BTCOIL-PQ-001: confirmed coins of this wallet held in classical (not P2MR) outputs while they can
    //! still be spent: what has to be migrated before the EC switch-off. Counted in the balances above too.
    CAmount m_mine_classical{0};
    //! The part of m_mine_classical that is immature (coinbase) and cannot be migrated yet.
    CAmount m_mine_classical_immature{0};
    //! The same coins once the EC switch-off is in force: they cannot be spent under the current rules and
    //! are in none of the balances above.
    CAmount m_mine_frozen{0};
    //! The same for watch-only classical coins: not in the watch-only balances above.
    CAmount m_watchonly_frozen{0};
    //! BTCOIL-PQ-001: MWEB coins during the MWEB exit window (PQHeight up to the switch-off). They can only be
    //! pegged out to a P2MR address with exitmweb, so they are in none of the balances above. After the
    //! switch-off they are counted in m_mine_frozen instead.
    CAmount m_mine_mweb_exit{0};
    //! Height of the EC switch-off, or -1 before the post-quantum upgrade is active or if none is set.
    int m_pq_ec_off_height{-1};
    //! Blocks that can still include a classical spend (0 once the switch-off is in force).
    int m_pq_blocks_left{0};
};
Balance GetBalance(const CWallet& wallet, int min_depth = 0, bool avoid_reuse = true);

std::map<CTxDestination, CAmount> GetAddressBalances(const CWallet& wallet);
std::set<std::set<CTxDestination>> GetAddressGroupings(const CWallet& wallet) EXCLUSIVE_LOCKS_REQUIRED(wallet.cs_wallet);
} // namespace wallet

#endif // BITCOINOIL_WALLET_RECEIVE_H
