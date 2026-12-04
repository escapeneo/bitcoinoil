#!/usr/bin/env python3
# Copyright (c) 2026 The BitcoinOil developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""BTCOIL-PQ-001: backing up and restoring post-quantum (P2MR) keys.

- The post-quantum lookahead (-pqkeypool) and keypoolrefill.
- A backup made after the first P2MR address finds coins sent to much later addresses: the rescan derives more
  keys as it finds used ones.
- A wallet restored while locked says that it could not derive keys ahead; rescanblockchain after unlocking
  finds the rest.
"""
import os

from test_framework.test_framework import BitcoinOilTestFramework
from test_framework.util import assert_equal

PQ_HEIGHT = 110
LOOKAHEAD = 20
P2MR_PREFIX = "rbtco1z"


class PQBackupTest(BitcoinOilTestFramework):
    def add_options(self, parser):
        self.add_wallet_options(parser)

    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        self.extra_args = [
            [f"-pqheight={PQ_HEIGHT}", f"-pqkeypool={LOOKAHEAD}", "-fallbackfee=0.0002"],
            [f"-pqheight={PQ_HEIGHT}", "-fallbackfee=0.0002"],  # default lookahead
        ]

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def pay(self, miner, address, amount):
        miner.sendtoaddress(address, amount)
        self.generate(self.nodes[0], 1)

    def run_test(self):
        node = self.nodes[0]
        miner = node.get_wallet_rpc(self.default_wallet_name)
        self.generate(node, PQ_HEIGHT + 10)

        self.test_lookahead()
        self.test_restore_finds_later_addresses(miner)
        self.test_restore_locked(miner)

    def test_lookahead(self):
        self.log.info("Default lookahead is 100 keys per account; -pqkeypool and keypoolrefill change it")
        node1 = self.nodes[1]
        node1.createwallet("default_lookahead")
        w = node1.get_wallet_rpc("default_lookahead")
        assert w.getnewaddress().startswith(P2MR_PREFIX)
        assert_equal(w.getwalletinfo()["pq_keypoolsize"], 200)

        node = self.nodes[0]
        node.createwallet("small")
        w = node.get_wallet_rpc("small")
        w.getnewaddress()
        assert_equal(w.getwalletinfo()["pq_keypoolsize"], 2 * LOOKAHEAD)
        w.keypoolrefill(50)
        assert_equal(w.getwalletinfo()["pq_keypoolsize"], 100)

    def test_restore_finds_later_addresses(self, miner):
        self.log.info("Back up after the first P2MR address, then use addresses 15, 30 and 45")
        node = self.nodes[0]
        node.createwallet("src")
        src = node.get_wallet_rpc("src")
        addresses = [src.getnewaddress()]
        backup = os.path.join(self.options.tmpdir, "src_first_address.dat")
        src.backupwallet(backup)
        addresses += [src.getnewaddress() for _ in range(45)]
        assert all(a.startswith(P2MR_PREFIX) for a in addresses)
        for index in (15, 30, 45):
            self.pay(miner, addresses[index], 1)
        assert_equal(src.getbalance(), 3)

        self.log.info("restorewallet rescans and derives keys ahead as it finds used ones: the full balance appears")
        res = node.restorewallet("restored", backup)
        assert "warnings" not in res
        restored = node.get_wallet_rpc("restored")
        assert_equal(restored.getbalance(), 3)
        for index in (15, 30, 45):
            assert restored.getaddressinfo(addresses[index])["ismine"]
        # The next new address does not reuse one that was found used.
        assert restored.getnewaddress() not in addresses[:46]

    def test_restore_locked(self, miner):
        self.log.info("An encrypted wallet restored while locked warns that it could not derive keys ahead")
        node = self.nodes[0]
        node.createwallet(wallet_name="enc", passphrase="pass")
        enc = node.get_wallet_rpc("enc")
        enc.walletpassphrase("pass", 600)
        addresses = [enc.getnewaddress()]
        backup = os.path.join(self.options.tmpdir, "enc_first_address.dat")
        enc.backupwallet(backup)
        addresses += [enc.getnewaddress() for _ in range(30)]
        enc.walletlock()
        for index in (15, 30):
            self.pay(miner, addresses[index], 1)
        assert_equal(enc.getbalance(), 2)

        res = node.restorewallet("enc_restored", backup)
        assert any("post-quantum keys" in w for w in res["warnings"]), res
        restored = node.get_wallet_rpc("enc_restored")
        # Index 15 is within the keys stored in the backup; index 30 is not, and the locked wallet could not
        # derive further.
        assert_equal(restored.getbalance(), 1)

        self.log.info("After unlocking, rescanblockchain derives the keys and finds the rest")
        restored.walletpassphrase("pass", 600)
        restored.rescanblockchain()
        assert_equal(restored.getbalance(), 2)


if __name__ == '__main__':
    PQBackupTest().main()
