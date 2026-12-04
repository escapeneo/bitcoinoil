#!/usr/bin/env python3
# Copyright (c) 2026 The BitcoinOil developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""BTCOIL-PQ-001: mining RPCs across the post-quantum stages.

- createauxblock refuses a P2MR payout address below PQHeight and a classical one from Phase A, judged by the
  height of the block it builds.

Stages on this regtest chain: PQHeight 120, Phase A 125, EC switch-off 140.
"""
from test_framework.segwit_addr import encode_segwit_address
from test_framework.test_framework import BitcoinOilTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error

PQ_HEIGHT = 120
PHASE_A = 125
EC_OFF = 140


class PQMiningTest(BitcoinOilTestFramework):
    def add_options(self, parser):
        self.add_wallet_options(parser)

    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 1
        self.extra_args = [[f"-pqheight={PQ_HEIGHT}", f"-pqphaseadelay={PHASE_A - PQ_HEIGHT}",
                            f"-pqecoffdelay={EC_OFF - PQ_HEIGHT}", "-fallbackfee=0.0002"]]

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def mine_to(self, height, address):
        node = self.nodes[0]
        if height > node.getblockcount():
            self.generatetoaddress(node, height - node.getblockcount(), address, sync_fun=self.no_op)
        assert_equal(node.getblockcount(), height)

    def run_test(self):
        node = self.nodes[0]
        self.legacy = node.getnewaddress()
        # Any P2MR address will do for createauxblock: it only needs the script.
        self.p2mr = encode_segwit_address("rbtco", 2, bytes(range(32)))
        self.test_createauxblock()

    def test_createauxblock(self):
        node = self.nodes[0]
        self.log.info("createauxblock below PQHeight: P2MR payout refused, classical accepted")
        self.mine_to(PQ_HEIGHT - 2, self.legacy)  # the template is for block PQ_HEIGHT - 1
        assert_raises_rpc_error(-5, "below the post-quantum activation height", node.createauxblock, self.p2mr)
        assert_equal(node.createauxblock(self.legacy)["height"], PQ_HEIGHT - 1)

        self.log.info("createauxblock from PQHeight up to Phase A: both accepted")
        self.mine_to(PQ_HEIGHT - 1, self.legacy)
        assert_equal(node.createauxblock(self.p2mr)["height"], PQ_HEIGHT)
        assert_equal(node.createauxblock(self.legacy)["height"], PQ_HEIGHT)
        self.mine_to(PHASE_A - 2, self.legacy)
        assert_equal(node.createauxblock(self.legacy)["height"], PHASE_A - 1)

        self.log.info("createauxblock from Phase A: classical payout refused with a clear message")
        self.mine_to(PHASE_A - 1, self.legacy)
        assert_raises_rpc_error(-5, "every coinbase output must be post-quantum", node.createauxblock, self.legacy)
        assert_equal(node.createauxblock(self.p2mr)["height"], PHASE_A)

        self.log.info("After a reorg below PQHeight the P2MR payout is refused again")
        block = node.getblockhash(PQ_HEIGHT - 1)
        node.invalidateblock(block)
        assert_raises_rpc_error(-5, "below the post-quantum activation height", node.createauxblock, self.p2mr)
        node.reconsiderblock(block)
        assert_equal(node.getblockcount(), PHASE_A - 1)


if __name__ == '__main__':
    PQMiningTest().main()
