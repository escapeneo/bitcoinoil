#!/usr/bin/env python3
# Copyright (c) 2026 The BitcoinOil developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""BTCOIL-PQ-001: the RPCs that explorers and pools read show the address of a P2MR output.

A P2MR output has the type "witness_v2_p2mr". Explorers and pools match payouts by the "address" field, so it
must be there as well: in getblock (verbosity 2), getrawtransaction (verbose), decoderawtransaction, gettxout
and decodescript, for a coinbase after Phase A and for the outputs of a normal payment.

Stages on this regtest chain: PQHeight 110, Phase A 115.
"""
from test_framework.segwit_addr import encode_segwit_address
from test_framework.test_framework import BitcoinOilTestFramework
from test_framework.util import assert_equal

PQ_HEIGHT = 110
PHASE_A = 115
P2MR_PREFIX = "rbtco1z"


class PQRpcAddressTest(BitcoinOilTestFramework):
    def add_options(self, parser):
        self.add_wallet_options(parser)

    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 1
        self.extra_args = [[f"-pqheight={PQ_HEIGHT}", f"-pqphaseadelay={PHASE_A - PQ_HEIGHT}", "-txindex",
                            "-fallbackfee=0.0002"]]

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def check_spk(self, spk, address):
        """One scriptPubKey object, as every RPC prints it."""
        assert_equal(spk["type"], "witness_v2_p2mr")
        assert_equal(spk["address"], address)
        assert address.startswith(P2MR_PREFIX)
        assert_equal(len(spk["hex"]), 68)
        assert spk["hex"].startswith("5220")

    def check_output(self, txid, n, address, blockhash, block_tx):
        node = self.nodes[0]
        # getblock verbosity 2
        self.check_spk(block_tx["vout"][n]["scriptPubKey"], address)
        # getrawtransaction, with the transaction index and with the block hash
        for tx in (node.getrawtransaction(txid, True), node.getrawtransaction(txid, True, blockhash)):
            self.check_spk(tx["vout"][n]["scriptPubKey"], address)
        # decoderawtransaction
        self.check_spk(node.decoderawtransaction(node.getrawtransaction(txid))["vout"][n]["scriptPubKey"], address)
        # gettxout
        self.check_spk(node.gettxout(txid, n)["scriptPubKey"], address)
        # decodescript
        decoded = node.decodescript(block_tx["vout"][n]["scriptPubKey"]["hex"])
        assert_equal(decoded["type"], "witness_v2_p2mr")
        assert_equal(decoded["address"], address)
        # validateaddress gives the same script back
        info = node.validateaddress(address)
        assert_equal((info["isvalid"], info["witness_version"]), (True, 2))
        assert_equal(info["scriptPubKey"], block_tx["vout"][n]["scriptPubKey"]["hex"])

    def run_test(self):
        node = self.nodes[0]
        self.generatetoaddress(node, PHASE_A - 1, node.getnewaddress("", "bech32"), sync_fun=self.no_op)

        self.log.info("A coinbase after Phase A shows its P2MR payout address")
        payout = encode_segwit_address("rbtco", 2, bytes(range(32)))
        blockhash = self.generatetoaddress(node, 1, payout, sync_fun=self.no_op)[0]
        assert_equal(node.getblockcount(), PHASE_A)
        coinbase = node.getblock(blockhash, 2)["tx"][0]
        self.check_output(coinbase["txid"], 0, payout, blockhash, coinbase)

        self.log.info("A normal payment shows the P2MR address of the payment and of the change")
        dest = node.getnewaddress()
        assert dest.startswith(P2MR_PREFIX)
        txid = node.sendtoaddress(dest, 1)
        # In the mempool already
        mempool_tx = node.getrawtransaction(txid, True)
        assert_equal(sorted(o["scriptPubKey"]["type"] for o in mempool_tx["vout"]), ["witness_v2_p2mr"] * 2)
        assert dest in [o["scriptPubKey"]["address"] for o in mempool_tx["vout"]]
        self.check_spk(node.gettxout(txid, 0, True)["scriptPubKey"], mempool_tx["vout"][0]["scriptPubKey"]["address"])
        blockhash = self.generatetoaddress(node, 1, payout, sync_fun=self.no_op)[0]
        block_tx = next(tx for tx in node.getblock(blockhash, 2)["tx"] if tx["txid"] == txid)
        assert_equal(len(block_tx["vout"]), 2)
        for out in block_tx["vout"]:
            address = out["scriptPubKey"]["address"]
            self.check_output(txid, out["n"], address, blockhash, block_tx)
            assert_equal(node.getaddressinfo(address)["ismine"], True)
        assert dest in [o["scriptPubKey"]["address"] for o in block_tx["vout"]]

        self.log.info("Spending the P2MR output: the input's previous output shows the address (getblock verbosity 3)")
        node.lockunspent(False, [{"txid": u["txid"], "vout": u["vout"]} for u in node.listunspent() if u["address"] != dest])
        spend = node.sendtoaddress(address=node.getnewaddress(), amount=1, subtractfeefromamount=True)
        node.lockunspent(True)
        blockhash = self.generatetoaddress(node, 1, payout, sync_fun=self.no_op)[0]
        block_tx = next(tx for tx in node.getblock(blockhash, 3)["tx"] if tx["txid"] == spend)
        assert_equal(len(block_tx["vin"]), 1)
        self.check_spk(block_tx["vin"][0]["prevout"]["scriptPubKey"], dest)
        self.check_output(spend, 0, block_tx["vout"][0]["scriptPubKey"]["address"], blockhash, block_tx)


if __name__ == "__main__":
    PQRpcAddressTest().main()
