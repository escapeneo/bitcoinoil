// Copyright (c) 2018-2022 Daniel Kraft
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#include <rpc/auxpow_miner.h>

#include <arith_uint256.h>
#include <auxpow.h>
#include <chainparams.h>
#include <consensus/merkle.h>
#include <net.h>
#include <node/context.h>
#include <rpc/blockchain.h>
#include <rpc/protocol.h>
#include <rpc/request.h>
#include <rpc/server_util.h>
#include <util/strencodings.h>
#include <util/time.h>
#include <validation.h>

#include <algorithm>
#include <cassert>

namespace
{

/** Work is renewed after this time while the tip does not change, so that the
    block's timestamp is at most about this old.  New transactions do not renew
    it earlier:  Stratum servers such as YIIMP submit the newest hash with a
    proof for an older one, and use it in the merkle branches of other
    merge-mined coins.  Until their parent job is rebuilt after each renewal,
    they lose blocks.  */
constexpr int64_t AUX_WORK_MAX_AGE = 20 * 60;

using node::BlockAssembler;

void auxMiningCheck(const node::NodeContext& node)
{
  const auto& connman = EnsureConnman (node);
  const auto& chainman = EnsureChainman (node);

  if (connman.GetNodeCount (ConnectionDirection::Both) == 0
        && !Params ().MineBlocksOnDemand ())
    throw JSONRPCError (RPC_CLIENT_NOT_CONNECTED,
                        "BitcoinOil is not connected!");

  if (chainman.ActiveChainstate ().IsInitialBlockDownload ()
        && !Params ().MineBlocksOnDemand ())
    throw JSONRPCError (RPC_CLIENT_IN_INITIAL_DOWNLOAD,
                        "BitcoinOil is downloading blocks...");

  /* Pools may request work for the activation block when its parent is tip. */
  {
    LOCK (cs_main);
    const auto auxpowStart = Params ().GetConsensus ().nAuxpowStartHeight;
    if (!Params ().GetConsensus ().IsAuxpowEnabled(chainman.ActiveHeight () + 1))
      throw JSONRPCError (RPC_MISC_ERROR,
                          strprintf("mining auxblock method is not yet available; activation height is %d", auxpowStart));
  }
}

}  // anonymous namespace

int64_t
AuxWorkMaxAge (const Consensus::Params& params, const int height)
{
  if (!params.IsAsertEnabled (height))
    return AUX_WORK_MAX_AGE;
  /* An old timestamp is worth 2^(age / half-life) to ASERT.  With mainnet's
     2-hour half-life 20 minutes are 12%.  Where the half-life is short
     (testnet: 2 minutes) 20 minutes would be a factor of 1024, so the age is
     limited to one half-life there (a factor of 2).  Never below the block
     interval:  at that pace the work changes with every new tip anyway.  */
  return std::min (AUX_WORK_MAX_AGE,
                   std::max (params.nAsertHalfLife, params.nPowTargetSpacing));
}

void
CheckPQCoinbaseScript (const Consensus::Params& params, const int height,
                       const CScript& scriptPubKey)
{
  /* BTCOIL-PQ-001.  Below PQHeight a P2MR output is not validated:  anyone
     could spend the reward.  From Phase A every coinbase output must be P2MR,
     and the block would be invalid.  */
  if (!params.IsPQActive (height) && scriptPubKey.IsPayToMerkleRoot ())
    throw JSONRPCError (RPC_INVALID_ADDRESS_OR_KEY,
                        strprintf ("Block %d is below the post-quantum activation height %d: a post-quantum (P2MR) payout address is not protected there (anyone could spend the reward). Use a classical payout address until block %d.",
                                   height, params.PQHeight, params.PQHeight));
  if (params.IsPQPhaseA (height) && !scriptPubKey.IsPayToMerkleRoot ())
    throw JSONRPCError (RPC_INVALID_ADDRESS_OR_KEY,
                        strprintf ("From block %d every coinbase output must be post-quantum (P2MR): this payout address is not. Use a P2MR (btco1z...) payout address.",
                                   params.PQPhaseAHeight));
}

const CBlock*
AuxpowMiner::getCurrentBlock (const ChainstateManager& chainman,
                              const CTxMemPool& mempool,
                              const CScript& scriptPubKey, uint256& target)
{
  AssertLockHeld (cs);
  const CBlock* pblockCur = nullptr;

  {
    LOCK (cs_main);
    /* The template is built on the current tip, under this same lock:  check
       the payout script against the stage of exactly that height.  */
    CheckPQCoinbaseScript (Params ().GetConsensus (),
                           chainman.ActiveHeight () + 1, scriptPubKey);
    CScriptID scriptID (scriptPubKey);
    /* ASERT sees only timestamps:  If a block carries an old one, a long wait
       lowers the difficulty one block late.  So the age of work is limited.  */
    const bool newTip = (pindexPrev != chainman.ActiveChain ().Tip ());
    auto iter = curBlocks.find (scriptID);
    if (!newTip && iter != curBlocks.end ())
      {
        /* The age is negative if the clock was set back.  */
        const int64_t age = GetTime () - iter->second.time;
        const int64_t maxAge
            = AuxWorkMaxAge (Params ().GetConsensus (),
                             chainman.ActiveHeight () + 1);
        if (age >= 0 && age <= maxAge)
          pblockCur = iter->second.pblock;
      }

    if (pblockCur == nullptr)
      {
        if (newTip)
          {
            /* Clear old blocks since they're obsolete now.  Until then, work
               handed out before can still be submitted.  */
            blocks.clear ();
            templates.clear ();
            curBlocks.clear ();
          }

        /* Create new block with nonce = 0 and extraNonce = 1.  */
        std::unique_ptr<node::CBlockTemplate> newBlock
            = BlockAssembler (chainman.ActiveChainstate (), &mempool)
                .CreateNewBlock (scriptPubKey);
        if (newBlock == nullptr)
          throw JSONRPCError (RPC_OUT_OF_MEMORY, "out of memory");

        /* Update state only when CreateNewBlock succeeded.  */
        pindexPrev = chainman.ActiveTip ();

        /* Finalise it by setting the version and building the merkle root.  */
        newBlock->block.hashMerkleRoot = BlockMerkleRoot (newBlock->block);
        newBlock->block.SetBaseVersion (4, Params ().GetConsensus ().nAuxpowChainId);
        newBlock->block.SetAuxpowVersion (true);

        /* Save in our map of constructed blocks.  */
        pblockCur = &newBlock->block;
        curBlocks[scriptID] = {pblockCur, GetTime ()};
        blocks[pblockCur->GetHash ()] = pblockCur;
        templates.push_back (std::move (newBlock));
      }
  }

  /* At this point, pblockCur is always initialised:  If we make it here
     without creating a new block above, it means that, in particular,
     pindexPrev == ::ChainActive ().Tip().  But for that to happen, we must
     already have created a pblockCur in a previous call, as pindexPrev is
     initialised only when pblockCur is.  */
  assert (pblockCur);

  arith_uint256 arithTarget;
  bool fNegative, fOverflow;
  arithTarget.SetCompact (pblockCur->nBits, &fNegative, &fOverflow);
  if (fNegative || fOverflow || arithTarget == 0)
    throw std::runtime_error ("invalid difficulty bits in block");
  target = ArithToUint256 (arithTarget);

  return pblockCur;
}

const CBlock*
AuxpowMiner::lookupSavedBlock (const std::string& hashHex) const
{
  AssertLockHeld (cs);

  uint256 hash;
  hash.SetHex (hashHex);

  const auto iter = blocks.find (hash);
  if (iter == blocks.end ())
    throw JSONRPCError (RPC_INVALID_PARAMETER, "block hash unknown");

  return iter->second;
}

UniValue
AuxpowMiner::createAuxBlock (const JSONRPCRequest& request,
                             const CScript& scriptPubKey)
{
  LOCK (cs);

  const auto& node = EnsureAnyNodeContext (request);
  auxMiningCheck (node);
  const auto& mempool = EnsureMemPool (node);
  const auto& chainman = EnsureChainman (node);

  uint256 target;
  const CBlock* pblock = getCurrentBlock (chainman, mempool, scriptPubKey, target);

  UniValue result(UniValue::VOBJ);
  result.pushKV ("hash", pblock->GetHash ().GetHex ());
  result.pushKV ("chainid", pblock->GetChainId ());
  result.pushKV ("previousblockhash", pblock->hashPrevBlock.GetHex ());
  result.pushKV ("coinbasevalue",
                 static_cast<int64_t> (pblock->vtx[0]->vout[0].nValue));
  result.pushKV ("bits", strprintf ("%08x", pblock->nBits));
  result.pushKV ("height", static_cast<int64_t> (pindexPrev->nHeight + 1));
  result.pushKV ("_target", HexStr (target));
  /* Stratum servers such as YIIMP read this name.  */
  result.pushKV ("target", HexStr (target));

  return result;
}

bool
AuxpowMiner::submitAuxBlock (const JSONRPCRequest& request,
                             const std::string& hashHex,
                             const std::string& auxpowHex) const
{
  const auto& node = EnsureAnyNodeContext (request);
  auxMiningCheck (node);
  auto& chainman = EnsureChainman (node);

  std::shared_ptr<CBlock> shared_block;
  {
    LOCK (cs);
    const CBlock* pblock = lookupSavedBlock (hashHex);
    shared_block = std::make_shared<CBlock> (*pblock);
  }

  if (!IsHex(auxpowHex))
    throw JSONRPCError(RPC_DESERIALIZATION_ERROR, "AuxPoW must be hexadecimal");
  const std::vector<unsigned char> vchAuxPow = ParseHex (auxpowHex);
  CDataStream ss(vchAuxPow, SER_GETHASH, PROTOCOL_VERSION);
  std::unique_ptr<CAuxPow> pow(new CAuxPow ());
  ss >> *pow;
  if (!ss.empty())
    throw JSONRPCError(RPC_DESERIALIZATION_ERROR, "Trailing data after AuxPoW");
  shared_block->SetAuxpow (std::move (pow));
  assert (shared_block->GetHash ().GetHex () == hashHex);

  return chainman.ProcessNewBlock (shared_block, /*force_processing=*/true,
                                   /*min_pow_checked=*/true, nullptr);
}

AuxpowMiner&
AuxpowMiner::get ()
{
  static AuxpowMiner* instance = nullptr;
  static RecursiveMutex lock;

  LOCK (lock);
  if (instance == nullptr)
    instance = new AuxpowMiner ();

  return *instance;
}
