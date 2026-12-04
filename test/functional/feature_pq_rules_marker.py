#!/usr/bin/env python3
# Copyright (c) 2026 The BitcoinOil developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""BTCOIL-PQ-001: the "pqrules" marker in the block index database.

A node must have enforced the post-quantum rules from the first height where one applies (PQHeight minus
the guard window), or it must reindex. Mainnet and testnet refuse to start without the marker once the tip
is past that height; regtest only warns, so that tests can change the schedule of an existing chain.
"""
from test_framework.test_framework import BitcoinOilTestFramework

WARNING = "already has blocks from height 1, where post-quantum rules apply"


class PQRulesMarkerTest(BitcoinOilTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 3
        self.extra_args = [[], ["-pqheight=3000"], []]

    def setup_network(self):
        self.setup_nodes()  # the nodes are not connected

    def run_test(self):
        old, new = self.nodes[0], self.nodes[1]
        self.log.info("A node that starts below the first post-quantum rule height writes the marker silently")
        self.generate(new, 10, sync_fun=self.no_op)
        with self.nodes[1].assert_debug_log(expected_msgs=[], unexpected_msgs=[WARNING]):
            self.restart_node(1)

        self.log.info("A node that gets a schedule only after the first rule height is told to reindex (regtest: a warning)")
        self.generate(old, 50, sync_fun=self.no_op)
        with self.nodes[0].assert_debug_log(expected_msgs=[WARNING]):
            self.restart_node(0, extra_args=["-pqheight=1000"])
        self.log.info("...once: the marker is written")
        with self.nodes[0].assert_debug_log(expected_msgs=[], unexpected_msgs=[WARNING]):
            self.restart_node(0, extra_args=["-pqheight=1000"])

        self.log.info("A reindex validates every block again and writes the marker")
        late = self.nodes[2]
        self.generate(late, 50, sync_fun=self.no_op)
        with self.nodes[2].assert_debug_log(expected_msgs=[], unexpected_msgs=[WARNING]):
            self.restart_node(2, extra_args=["-pqheight=1000", "-reindex"])
        self.wait_until(lambda: self.nodes[2].getblockcount() == 50)
        with self.nodes[2].assert_debug_log(expected_msgs=[], unexpected_msgs=[WARNING]):
            self.restart_node(2, extra_args=["-pqheight=1000"])

if __name__ == '__main__':
    PQRulesMarkerTest().main()
