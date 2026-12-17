#!/usr/bin/env python3
# Copyright (c) 2026 The BitcoinOil developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""BTCOIL-PQ-001: the "pqrules" marker in the block index database.

A node must have enforced the post-quantum rules from the first height where one applies (PQHeight minus
the guard window). Without the marker:
- tip below the first rule height: the marker is written;
- tip in the guard window (below PQHeight): the blocks from the first rule height are read and checked
  against the guard rule; clean, the marker is written; a violation refuses the start (restart with -reindex);
- tip at or past PQHeight: mainnet and testnet refuse to start (-reindex); regtest only warns, so that tests
  can change the schedule of an existing chain. A start that only warns does not write the marker.
The marker records the schedule (PQHeight, Phase A, switch-off, guard window). Under another schedule it counts
as missing. It also records the last two tips validated under the rules, written before each coins flush.
Active-chain blocks above the highest common ancestor of a recorded tip and the active tip were accepted
without the rules (a temporary downgrade, simulated here by a start without -pqheight) and are treated as above.
"""
import re

from test_framework.segwit_addr import encode_segwit_address
from test_framework.test_framework import BitcoinOilTestFramework
from test_framework.test_node import ErrorMatch
from test_framework.util import assert_equal

WARNING = "already has blocks from height 1, where post-quantum rules apply"
CHECKED = "Post-quantum rules: blocks 1 to 50 follow them"
CHECKING = "Post-quantum rules: checking"
STALE = "Post-quantum rules: the marker was written for PQHeight"


class PQRulesMarkerTest(BitcoinOilTestFramework):
    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 6
        self.extra_args = [[], ["-pqheight=3000"], [], [], [], []]

    def setup_network(self):
        self.setup_nodes()  # the nodes are not connected

    def run_test(self):
        old, new = self.nodes[0], self.nodes[1]
        self.log.info("A node that starts below the first post-quantum rule height writes the marker silently")
        self.generate(new, 10, sync_fun=self.no_op)
        with self.nodes[1].assert_debug_log(expected_msgs=[], unexpected_msgs=[WARNING, "Post-quantum rules: checking"]):
            self.restart_node(1)

        self.log.info("A node that gets a schedule only at or after PQHeight is told to reindex (regtest: a warning)")
        self.generate(old, 50, sync_fun=self.no_op)
        with self.nodes[0].assert_debug_log(expected_msgs=[WARNING]):
            self.restart_node(0, extra_args=["-pqheight=40"])
        self.log.info("...and again at the next start: a start that only warns does not write the marker")
        with self.nodes[0].assert_debug_log(expected_msgs=[WARNING]):
            self.restart_node(0, extra_args=["-pqheight=40"])

        self.log.info("Tip in the guard window, below PQHeight: the blocks are checked instead of a reindex")
        late = self.nodes[2]
        self.generate(late, 50, sync_fun=self.no_op)
        with self.nodes[2].assert_debug_log(expected_msgs=[CHECKED], unexpected_msgs=[WARNING]):
            self.restart_node(2, extra_args=["-pqheight=100"])
        with self.nodes[2].assert_debug_log(expected_msgs=[], unexpected_msgs=[WARNING, "Post-quantum rules: checking"]):
            self.restart_node(2, extra_args=["-pqheight=100"])

        self.log.info("Another schedule: the marker counts as missing, the window is checked again")
        with self.nodes[2].assert_debug_log(expected_msgs=[STALE + " 100, Phase A 2116", CHECKED], unexpected_msgs=[WARNING]):
            self.restart_node(2, extra_args=["-pqheight=100", "-pqphaseadelay=3000"])
        with self.nodes[2].assert_debug_log(expected_msgs=[], unexpected_msgs=[STALE, "Post-quantum rules: checking"]):
            self.restart_node(2, extra_args=["-pqheight=100", "-pqphaseadelay=3000"])
        self.log.info("...and a schedule whose PQHeight the chain has passed asks for a reindex (regtest: a warning)")
        with self.nodes[2].assert_debug_log(expected_msgs=[STALE, WARNING]):
            self.restart_node(2, extra_args=["-pqheight=40"])

        self.log.info("A reindex validates every block again and writes the marker")
        with self.nodes[2].assert_debug_log(expected_msgs=[], unexpected_msgs=[WARNING]):
            self.restart_node(2, extra_args=["-pqheight=1000", "-reindex"])
        self.wait_until(lambda: self.nodes[2].getblockcount() == 50)
        with self.nodes[2].assert_debug_log(expected_msgs=[], unexpected_msgs=[WARNING]):
            self.restart_node(2, extra_args=["-pqheight=1000"])

        self.log.info("A block in the guard window that pays to P2MR: the node refuses to start, -reindex drops it")
        dirty = self.nodes[3]
        self.generate(dirty, 10, sync_fun=self.no_op)
        p2mr = encode_segwit_address("rbtco", 2, b"\x09" * 32)
        bad_hash = self.generatetoaddress(dirty, 1, p2mr, sync_fun=self.no_op)[0]
        self.generate(dirty, 5, sync_fun=self.no_op)
        self.stop_node(3)
        dirty.assert_start_raises_init_error(
            extra_args=["-pqheight=100"],
            expected_msg=re.escape(f"Block 11 ({bad_hash}), accepted by software without the post-quantum rules, violates them (pq-output-premature)"),
            match=ErrorMatch.PARTIAL_REGEX)
        self.start_node(3, extra_args=["-pqheight=100", "-reindex"])
        self.wait_until(lambda: dirty.getblockcount() == 10)
        dirty.syncwithvalidationinterfacequeue()
        assert_equal(dirty.getbestblockhash(), dirty.getblockhash(10))
        assert bad_hash not in [t["hash"] for t in dirty.getchaintips() if t["status"] == "active"]

        self.log.info("Downgrade: blocks added without the rules above the recorded tip are checked")
        down = self.nodes[4]
        self.restart_node(4, extra_args=["-pqheight=100"])
        self.generate(down, 10, sync_fun=self.no_op)
        with down.assert_debug_log(expected_msgs=[], unexpected_msgs=[CHECKING]):
            self.restart_node(4, extra_args=["-pqheight=100"])
        self.restart_node(4, extra_args=[])  # no schedule: the marker is neither checked nor written
        self.generate(down, 5, sync_fun=self.no_op)
        with down.assert_debug_log(expected_msgs=["Post-quantum rules: blocks 11 to 15 follow them"], unexpected_msgs=[WARNING]):
            self.restart_node(4, extra_args=["-pqheight=100"])
        self.restart_node(4, extra_args=[])
        bad_hash = self.generatetoaddress(down, 1, p2mr, sync_fun=self.no_op)[0]
        self.generate(down, 2, sync_fun=self.no_op)
        self.stop_node(4)
        down.assert_start_raises_init_error(
            extra_args=["-pqheight=100"],
            expected_msg=re.escape(f"Block 16 ({bad_hash}), accepted by software without the post-quantum rules, violates them (pq-output-premature)"),
            match=ErrorMatch.PARTIAL_REGEX)

        self.log.info("Downgrade past PQHeight: a permissive (warn-only) start, then a strict one below PQHeight")
        perm = self.nodes[5]
        self.restart_node(5, extra_args=["-pqheight=100"])
        self.generate(perm, 50, sync_fun=self.no_op)
        self.restart_node(5, extra_args=[])
        self.generate(perm, 70, sync_fun=self.no_op)  # height 120, past PQHeight
        with perm.assert_debug_log(expected_msgs=["already has blocks from height 51, where post-quantum rules apply"]):
            self.restart_node(5, extra_args=["-pqheight=100"])
        self.generate(perm, 5, sync_fun=self.no_op)  # connected by a start that only warns: not recorded
        perm.invalidateblock(perm.getblockhash(61))
        assert_equal(perm.getblockcount(), 60)
        with perm.assert_debug_log(expected_msgs=["Post-quantum rules: blocks 51 to 60 follow them"]):
            self.restart_node(5, extra_args=["-pqheight=100"])
        with perm.assert_debug_log(expected_msgs=[], unexpected_msgs=[CHECKING, WARNING]):
            self.restart_node(5, extra_args=["-pqheight=100"])


if __name__ == '__main__':
    PQRulesMarkerTest().main()
