// Copyright (c) 2018-2020 Daniel Kraft
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOIN_RPC_AUXPOW_MINER_H
#define BITCOIN_RPC_AUXPOW_MINER_H

#include <consensus/params.h>
#include <node/miner.h>
#include <rpc/request.h>
#include <script/script.h>
#include <script/standard.h>
#include <sync.h>
#include <txmempool.h>
#include <uint256.h>
#include <univalue.h>

#include <map>
#include <memory>
#include <string>
#include <vector>

class ChainstateManager;
namespace node {
struct CBlockTemplate;
} // namespace node

namespace auxpow_tests
{
class AuxpowMinerForTest;
}

/**
 * BTCOIL-PQ-001: throws a JSONRPCError if the coinbase script is not allowed
 * at the given block height (P2MR before PQHeight, non-P2MR from Phase A).
 */
void CheckPQCoinbaseScript (const Consensus::Params& params, int height,
                            const CScript& scriptPubKey);

/**
 * The age in seconds after which the auxpow mining RPCs renew the work for a
 * block of the given height while the tip does not change:  20 minutes, or
 * less where the ASERT half-life is shorter than that (never less than the
 * block interval).  RPC behaviour only, not a consensus rule.
 */
int64_t AuxWorkMaxAge (const Consensus::Params& params, int height);

/**
 * This class holds "global" state used to construct blocks for the auxpow
 * mining RPCs and the map of already constructed blocks to look them up
 * in the submitauxblock RPC.
 *
 * It is used as a singleton that is initialised during startup, taking the
 * place of the previously real global and static variables.
 */
class AuxpowMiner
{

private:

  /** The lock used for state in this object.  */
  mutable RecursiveMutex cs;
  /** All currently "active" block templates.  */
  std::vector<std::unique_ptr<node::CBlockTemplate>> templates;
  /** Maps block hashes to pointers in vTemplates.  Does not own the memory.  */
  std::map<uint256, const CBlock*> blocks;
  /** The current block for a coinbase script and when it was constructed.  */
  struct CurrentBlock
  {
    /** Points into templates.  Does not own the memory.  */
    const CBlock* pblock;
    int64_t time;
  };
  /** Maps coinbase script hashes to their current blocks.  */
  std::map<CScriptID, CurrentBlock> curBlocks;

  /** The current extra nonce for block creation.  */
  unsigned extraNonce = 0;

  /** The tip on which the current blocks were constructed.  */
  const CBlockIndex* pindexPrev = nullptr;

  /**
   * Constructs a new current block if necessary (checking the current state to
   * see if "enough changed" for this), and returns a pointer to the block
   * that should be returned to a miner for working on at the moment.  Also
   * fills in the difficulty target value.
   */
  const CBlock* getCurrentBlock (const ChainstateManager& chainman,
                                 const CTxMemPool& mempool,
                                 const CScript& scriptPubKey, uint256& target)
      EXCLUSIVE_LOCKS_REQUIRED (cs);

  /**
   * Looks up a previously constructed block by its (hex-encoded) hash.  If the
   * block is found, it is returned.  Otherwise, a JSONRPCError is thrown.
   */
  const CBlock* lookupSavedBlock (const std::string& hashHex) const
      EXCLUSIVE_LOCKS_REQUIRED (cs);

  friend class auxpow_tests::AuxpowMinerForTest;

public:

  AuxpowMiner () = default;

  /**
   * Performs the main work for the "createauxblock" RPC:  Construct a new block
   * to work on with the given address for the block reward and return the
   * necessary information for the miner to construct an auxpow for it.
   */
  UniValue createAuxBlock (const JSONRPCRequest& request,
                           const CScript& scriptPubKey);

  /**
   * Performs the main work for the "submitauxblock" RPC:  Look up the block
   * previously created for the given hash, attach the given auxpow to it
   * and try to submit it.  Returns true if all was successful and the block
   * was accepted.
   */
  bool submitAuxBlock (const JSONRPCRequest& request,
                       const std::string& hashHex,
                       const std::string& auxpowHex) const;

  /**
   * Returns the singleton instance of AuxpowMiner that is used for RPCs.
   */
  static AuxpowMiner& get ();

};

#endif // BITCOIN_RPC_AUXPOW_MINER_H
