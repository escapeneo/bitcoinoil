// Copyright (c) 2026 The BitcoinOil developers
// Distributed under the MIT software license, see the accompanying
// file COPYING or http://www.opensource.org/licenses/mit-license.php.

#ifndef BITCOINOIL_SCRIPT_P2MR_H
#define BITCOINOIL_SCRIPT_P2MR_H

#include <crypto/slhdsa.h>
#include <primitives/transaction.h>
#include <script/script.h>
#include <span.h>
#include <uint256.h>

#include <cstdint>
#include <vector>

/** BTCOIL-PQ-001 single-key post-quantum output.
 *
 *  A P2MR (witness v2) output whose script tree has exactly two leaves:
 *    - leaf version 0xc2: 0x01 || SLH-DSA-SHA2-128s public key   (the only way to spend)
 *    - leaf version 0xc0: OP_RETURN                              (padding, never spendable)
 *  The padding leaf gives the tree depth 1. BIP 360 makes depth-0 trees anyone-can-spend, so a
 *  single-leaf tree must never be used. The output is a function of the public key alone.
 */
namespace p2mr {

struct SingleKeyOutput {
    CScript script_pubkey;              //!< OP_2 <32-byte Merkle root>
    std::vector<unsigned char> leaf;    //!< 0x01 || pubkey
    std::vector<unsigned char> control; //!< control byte || hash of the padding leaf
    uint256 leaf_hash;                  //!< tapleaf hash of `leaf` (leaf version 0xc2)
};

/** Serialized witness size of a single-key spend: item count, signature, leaf (0x01 || pubkey), control
 *  block (control byte || 32-byte hash), each item with its compact-size length. 7928 bytes, so a spending
 *  input is 41 + 7928 / 4 = 2023 vbytes. */
static constexpr size_t SINGLE_KEY_WITNESS_SIZE{1 + (3 + slhdsa::SIGNATURE_SIZE) + (1 + 1 + slhdsa::PUBLIC_KEY_SIZE) + (1 + 1 + 32)};
static_assert(SINGLE_KEY_WITNESS_SIZE == 7928);

/** Build the single-key output for a public key. */
SingleKeyOutput BuildSingleKeyOutput(const slhdsa::PublicKey& pubkey);

/** Derive an SLH-DSA key pair from a 32-byte wallet secret and a two-level index.
 *
 *  seeds = HMAC-SHA512(key = "BTCO-PQ-SLHDSA-v1", msg = secret || be32(account) || be32(index))
 *  SK.seed, SK.prf, PK.seed = seeds[0:16], seeds[16:32], seeds[32:48]
 *
 *  Only secret material enters the derivation: nothing about the key pair can be computed from
 *  public data such as an xpub. Returns false if secret is not 32 bytes. */
bool DeriveKey(Span<const unsigned char> secret, uint32_t account, uint32_t index, slhdsa::SecretKey& sk, slhdsa::PublicKey& pk);

/** The signature hash a single-key P2MR input signs (SIGHASH_DEFAULT, no annex).
 *  spent_outputs must hold the previous output of every input of tx, in order. */
bool SignatureHash(const CMutableTransaction& tx, unsigned int n_in, const std::vector<CTxOut>& spent_outputs, const uint256& leaf_hash, uint256& hash_out);

/** Sign input n_in of tx, which must spend the single-key output of sk's public key, and set its witness.
 *  Returns false if the previous output is not that output or signing fails. */
bool SignInput(CMutableTransaction& tx, unsigned int n_in, const std::vector<CTxOut>& spent_outputs, const slhdsa::SecretKey& sk);

} // namespace p2mr

#endif // BITCOINOIL_SCRIPT_P2MR_H
