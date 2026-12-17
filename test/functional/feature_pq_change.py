#!/usr/bin/env python3
# Copyright (c) 2026 The BitcoinOil developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""BTCOIL-PQ-001: post-quantum change addresses are used up only by transactions that pay change.

From PQHeight the change goes to post-quantum (P2MR) addresses, numbered by the change counter that
exportpqsecret reports. A transaction without change, and the alternative the wallet builds to compare fees
(avoid-partial-spends), must not move the counter: a restored backup or an imported secret only looks a
limited number of addresses ahead of it, and the counter is bounded.
Ported from the Pepecoin post-quantum work.
"""
from decimal import Decimal

from test_framework.test_framework import BitcoinOilTestFramework
from test_framework.util import assert_equal

PQ_HEIGHT = 300


class PQChangeTest(BitcoinOilTestFramework):
    def add_options(self, parser):
        self.add_wallet_options(parser)

    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 1
        self.extra_args = [[f"-pqheight={PQ_HEIGHT}", "-pqkeypool=4", "-fallbackfee=0.0002"]]

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def next_change(self, wallet):
        return wallet.exportpqsecret()["change_index"]

    def run_test(self):
        node = self.nodes[0]
        miner = node.get_wallet_rpc(self.default_wallet_name)
        self.generatetoaddress(node, PQ_HEIGHT + 1, miner.getnewaddress("", "bech32"))
        node.createwallet(wallet_name="w")
        w = node.get_wallet_rpc("w")
        for _ in range(3):
            miner.sendtoaddress(w.getnewaddress(), 10)
        self.generate(node, 1)
        assert_equal(w.getbalance(), Decimal("30"))
        assert_equal(self.next_change(w), 0)
        dest = miner.getnewaddress()

        self.log.info("A send without change does not move the change counter")
        coin = w.listunspent()[0]
        w.lockunspent(False, [{"txid": u["txid"], "vout": u["vout"]} for u in w.listunspent() if u != coin])
        w.sendtoaddress(address=dest, amount=coin["amount"], subtractfeefromamount=True)
        w.lockunspent(True)
        assert_equal(self.next_change(w), 0)

        self.log.info("A send with change uses one change address (not one more for the fee comparison)")
        txid = w.sendtoaddress(dest, 1)
        assert_equal(self.next_change(w), 1)
        outputs = w.gettransaction(txid=txid, verbose=True)["decoded"]["vout"]
        change = [o for o in outputs if o["scriptPubKey"]["address"] != dest]
        assert_equal(len(change), 1)
        assert_equal(change[0]["scriptPubKey"]["type"], "witness_v2_p2mr")
        assert w.getaddressinfo(change[0]["scriptPubKey"]["address"])["ischange"]

        self.log.info("A fee quote (fundrawtransaction) keeps its change address, as a classical wallet does")
        funded = w.fundrawtransaction(node.createrawtransaction([], [{dest: 1}]))
        assert funded["changepos"] >= 0
        assert_equal(self.next_change(w), 2)

        self.log.info("getrawchangeaddress uses one up")
        w.getrawchangeaddress()
        assert_equal(self.next_change(w), 3)


if __name__ == '__main__':
    PQChangeTest().main()
