#!/usr/bin/env python3
# Copyright (c) 2026 The BitcoinOil developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""BTCOIL-PQ-001: the MWEB exit window.

MWEB is paused from PQHeight. From PQHeight up to (not including) the classical switch-off, MWEB coins can only
leave MWEB: a peg-out to a P2MR script, with no peg-in and no new MWEB output. From the switch-off every MWEB
kernel is rejected and MWEB coins are frozen.

Stages on this regtest chain: MWEB 105, PQHeight 130, Phase A 135, EC switch-off 150.
"""
from decimal import Decimal

from test_framework.test_framework import BitcoinOilTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error

MWEB_HEIGHT = 105
PQ_HEIGHT = 130
PHASE_A = 135
EC_OFF = 150
P2MR_PREFIX = "rbtco1z"


class PQMWEBExitTest(BitcoinOilTestFramework):
    def add_options(self, parser):
        self.add_wallet_options(parser)

    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 1
        self.extra_args = [[f"-mwebheight={MWEB_HEIGHT}", f"-pqheight={PQ_HEIGHT}",
                            f"-pqphaseadelay={PHASE_A - PQ_HEIGHT}", f"-pqecoffdelay={EC_OFF - PQ_HEIGHT}",
                            "-fallbackfee=0.0002", "-whitelist=noban@127.0.0.1"]]

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def mine_to(self, height, address):
        node = self.nodes[0]
        n = height - node.getblockcount()
        if n > 0:
            self.generatetoaddress(node, n, address, sync_fun=self.no_op)
        assert_equal(node.getblockcount(), height)

    def run_test(self):
        node = self.nodes[0]
        node.createwallet("w1")
        node.createwallet("w2")
        miner = node.get_wallet_rpc(self.default_wallet_name)
        w1 = node.get_wallet_rpc("w1")
        w2 = node.get_wallet_rpc("w2")
        legacy = miner.getnewaddress()

        self.log.info("Peg coins into MWEB before PQHeight")
        self.mine_to(MWEB_HEIGHT - 1, legacy)
        miner.sendtoaddress(w1.getnewaddress(address_type="mweb"), 10)
        miner.sendtoaddress(w2.getnewaddress(address_type="mweb"), 5)
        self.mine_to(MWEB_HEIGHT, legacy)
        assert_equal(w1.getbalances()["mine"]["trusted"], 10)
        assert_equal(w2.getbalances()["mine"]["trusted"], 5)

        self.log.info("Before PQHeight, prepare a peg-out to a classical address and an MWEB-to-MWEB spend (not broadcast)")
        self.mine_to(PQ_HEIGHT - 3, legacy)
        classical_pegout = w1.sendall(recipients=[legacy], options={"add_to_wallet": False})["hex"]
        mweb_to_mweb = w1.sendall(recipients=[w1.getnewaddress(address_type="mweb")], options={"add_to_wallet": False})["hex"]
        self.mine_to(PQ_HEIGHT - 1, legacy)  # the next block is the first post-quantum one

        self.log.info("In the exit window MWEB coins are reported apart, as mweb_exit")
        bal = w1.getbalances()["mine"]
        assert_equal(bal["trusted"], 0)
        assert_equal(bal["mweb_exit"], 10)
        assert_equal(bal["frozen"], 0)

        self.log.info("A peg-out to a classical address and an MWEB-to-MWEB spend are rejected")
        assert_raises_rpc_error(-26, "pq-mweb-exit-only", node.sendrawtransaction, classical_pegout)
        assert_raises_rpc_error(-26, "pq-mweb-exit-only", node.sendrawtransaction, mweb_to_mweb)
        assert_raises_rpc_error(-6, "MWEB is paused", w1.sendtoaddress, w1.getnewaddress(address_type="mweb"), 1)
        assert_raises_rpc_error(-6, "Insufficient funds", w1.sendtoaddress, miner.getnewaddress(), 1)
        assert_raises_rpc_error(-5, "only be pegged out to a post-quantum (P2MR) address", w1.exitmweb, legacy)

        self.log.info("exitmweb pegs every MWEB coin out to a P2MR address")
        exit_res = w1.exitmweb()
        assert exit_res["address"].startswith(P2MR_PREFIX)
        assert_equal(exit_res["inputs"], 1)
        assert_equal(exit_res["amount"] + exit_res["fee"], 10)
        assert_equal(node.getrawmempool(), [exit_res["txid"]])
        exit_hex = w1.gettransaction(exit_res["txid"])["hex"]
        hog_before = node.getblock(node.getbestblockhash(), 2)["tx"][-1]["vout"][0]["value"]
        p2mr_mining = miner.getnewaddress()
        assert p2mr_mining.startswith(P2MR_PREFIX)
        self.mine_to(PQ_HEIGHT, p2mr_mining)
        assert_equal(node.getrawmempool(), [])
        hogex = node.getblock(node.getbestblockhash(), 2)["tx"][-1]
        assert_equal(hogex["vout"][1]["scriptPubKey"]["address"], exit_res["address"])
        assert_equal(hogex["vout"][1]["value"], exit_res["amount"])
        assert_equal(hogex["vout"][0]["value"], hog_before - 10)  # the rest (w2, the miner's change) stays in MWEB
        self.mine_to(PQ_HEIGHT + 6, p2mr_mining)  # peg-out maturity
        bal = w1.getbalances()["mine"]
        assert_equal(bal["trusted"], exit_res["amount"])
        assert_equal(bal["mweb_exit"], 0)

        self.log.info("Reorganisation across PQHeight: below it the peg-out to P2MR is not relayed")
        block_129 = node.getblockhash(PQ_HEIGHT - 1)
        node.invalidateblock(block_129)
        assert_equal(node.getblockcount(), PQ_HEIGHT - 2)
        assert exit_res["txid"] not in node.getrawmempool()
        assert_raises_rpc_error(-26, "p2mr-not-active", node.sendrawtransaction, exit_hex)
        assert "mweb_exit" not in w2.getbalances()["mine"]
        node.reconsiderblock(block_129)
        assert_equal(node.getblockcount(), PQ_HEIGHT + 6)
        assert_equal(w1.gettransaction(exit_res["txid"])["confirmations"], 7)

        self.log.info("The exit window closes with the classical switch-off")
        self.mine_to(EC_OFF - 2, p2mr_mining)  # the next block is the last one of the window
        assert_equal(w2.getbalances()["mine"]["mweb_exit"], 5)
        late = w2.exitmweb()
        late_hex = w2.gettransaction(late["txid"])["hex"]
        assert_equal(node.getrawmempool(), [late["txid"]])
        self.generateblock(node, p2mr_mining, [], sync_fun=self.no_op)  # the last window block, empty
        assert_equal(node.getrawmempool(), [])
        assert_raises_rpc_error(-26, "pq-mweb-paused", node.sendrawtransaction, late_hex)
        assert_raises_rpc_error(-25, "", node.rpc.generateblock, p2mr_mining, [late_hex])
        assert_equal(node.getblockcount(), EC_OFF - 1)
        assert_raises_rpc_error(-4, "window has closed", w2.exitmweb)
        w2.abandontransaction(late["txid"])
        bal = w2.getbalances()["mine"]
        assert_equal(bal["frozen"], 5)
        assert_equal(bal["trusted"], 0)
        assert "mweb_exit" not in bal
        hog_frozen = node.getblock(node.getbestblockhash(), 2)["tx"][-1]["vout"][0]["value"]
        assert hog_frozen >= 5
        self.mine_to(EC_OFF + 1, p2mr_mining)
        hogex = node.getblock(node.getbestblockhash(), 2)["tx"][-1]
        assert_equal(len(hogex["vout"]), 1)
        assert_equal(hogex["vout"][0]["value"], hog_frozen)  # frozen, not burned


if __name__ == '__main__':
    PQMWEBExitTest().main()
