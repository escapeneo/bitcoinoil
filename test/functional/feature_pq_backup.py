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
- exportpqsecret / importpqsecret, and the warnings of getwalletinfo, listdescriptors and dumpwallet.
- The secret is random, independent of the wallet's master key: a backup made before the first P2MR key, or a
  descriptor backup (listdescriptors true), does not restore the P2MR coins; importpqsecret does. Every wallet
  with post-quantum keys shows the backup warning.
- A wallet of an earlier test build whose secret was derived from the master key (record pqorigin) still works
  and reports it as a risk (pq_secret_from_master, pq_secret_warning).
"""
from decimal import Decimal
import os
import shutil
import sqlite3

from test_framework.descriptors import descsum_create
from test_framework.messages import hash256
from test_framework.test_framework import BitcoinOilTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error
from test_framework.wallet_util import get_generate_key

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
        self.log.info("Before activation importpqsecret replaces an unused secret")
        self.generate(node, 1)  # out of initial block download
        secrets = {}
        for name in ("pre", "pre_other", "pre_third"):
            node.createwallet(name)
            w = node.get_wallet_rpc(name)
            w.keypoolrefill()  # creates the post-quantum keys (preparation window), hands out no address
            assert_equal(w.getwalletinfo()["pq_keys"], True)
            secrets[name] = w.exportpqsecret()
        pre = node.get_wallet_rpc("pre")
        other = secrets["pre_other"]
        pre.importpqsecret(other["secret"], 0, 0, False, other["fingerprint"])
        assert_equal(pre.exportpqsecret()["secret"], other["secret"])

        self.log.info("Back up two wallets before they have any post-quantum keys (before activation)")
        early_backups = {}
        for name, passphrase in (("early", None), ("early_enc", "pass")):
            node.createwallet(wallet_name=name, passphrase=passphrase)
            assert_equal(node.get_wallet_rpc(name).getwalletinfo()["pq_keys"], False)
            early_backups[name] = os.path.join(self.options.tmpdir, name + ".dat")
            node.get_wallet_rpc(name).backupwallet(early_backups[name])
        ibd = self.prepare_restore_below_pq_height()
        self.generate(node, PQ_HEIGHT + 10, sync_fun=self.no_op)
        self.test_restore_below_pq_height(miner, ibd)
        early_exports = {}
        for name in early_backups:
            w = node.get_wallet_rpc(name)
            if name == "early_enc":
                w.walletpassphrase("pass", 600)
            for _ in range(2):
                address = w.getnewaddress()
                assert address.startswith(P2MR_PREFIX)
                self.pay(miner, address, 1)
            info = w.getwalletinfo()
            assert_equal(info["pq_secret_from_master"], False)
            assert "pq_secret_warning" not in info
            assert "exportpqsecret" in info["pq_backup_warning"]
            early_exports[name] = w.exportpqsecret()

        self.log.info("From activation on a different secret is not replaced, even an unused one, without replace_unused")
        third = secrets["pre_third"]
        assert_raises_rpc_error(-4, "replaced only before activation", pre.importpqsecret, third["secret"], 0, 0, False)
        node.createwallet("post")
        post = node.get_wallet_rpc("post")
        post.keypoolrefill()
        assert_equal(post.exportpqsecret()["receive_index"], 0)
        assert_raises_rpc_error(-4, "replaced only before activation", post.importpqsecret, third["secret"], 0, 0, False)
        assert_raises_rpc_error(-4, "pass replace_unused=true", post.importpqsecret, third["secret"], 0, 0, False)
        self.log.info("...with replace_unused an unused one is replaced; a used one never")
        post.importpqsecret(third["secret"], 0, 0, False, third["fingerprint"], True)
        assert_equal(post.exportpqsecret()["secret"], third["secret"])
        node.createwallet("post_used")
        post_used = node.get_wallet_rpc("post_used")
        post_used.getnewaddress()
        assert_raises_rpc_error(-4, "has been used", post_used.importpqsecret, third["secret"], 0, 0, False, third["fingerprint"], True)
        node.unloadwallet("post_used")
        self.log.info("...but a wallet without post-quantum keys accepts one at any time")
        node.createwallet(wallet_name="post_blank", blank=True)
        post_blank = node.get_wallet_rpc("post_blank")
        assert_raises_rpc_error(-4, "has no available keys", post_blank.getnewaddress)
        post_blank.importpqsecret(third["secret"], 0, 0, False, third["fingerprint"])
        self.log.info("...and from PQHeight hands out post-quantum receive and change addresses without classical keys")
        assert post_blank.getnewaddress().startswith(P2MR_PREFIX)
        assert post_blank.getrawchangeaddress().startswith(P2MR_PREFIX)
        post_blank.keypoolrefill(10)  # no classical pool to fill: not an error
        assert post_blank.getwalletinfo()["pq_keypoolsize"] >= 10
        self.log.info("Counters: import accepts every state the wallet can reach (issuance limit + largest lookahead), not more")
        MAX_NEXT_INDEX = (1 << 30) + 100000
        node.createwallet(wallet_name="post_limit", blank=True)
        assert_raises_rpc_error(-8, f"Invalid address index (0 to {MAX_NEXT_INDEX})", node.get_wallet_rpc("post_limit").importpqsecret, third["secret"], MAX_NEXT_INDEX + 1, 0, False)
        assert_raises_rpc_error(-8, "Invalid address index", node.get_wallet_rpc("post_limit").importpqsecret, third["secret"], 0, MAX_NEXT_INDEX + 1, False)
        self.log.info("...and one import derives at most 1,000,000 keys per account: a mistyped counter fails at once")
        MAX_IMPORT_NEW_KEYS = 1000000
        for receive, change in ((MAX_IMPORT_NEW_KEYS + 1, 0), (0, MAX_IMPORT_NEW_KEYS + 1), (MAX_NEXT_INDEX, MAX_NEXT_INDEX)):
            assert_raises_rpc_error(-4, f"would derive more than {MAX_IMPORT_NEW_KEYS} post-quantum keys", node.get_wallet_rpc("post_limit").importpqsecret, third["secret"], receive, change, False)
        node.unloadwallet("post_limit")

        self.test_lookahead()
        self.test_restore_finds_later_addresses(miner)
        self.test_restore_locked(miner)
        self.test_backup_warnings()
        self.test_export_import()
        self.test_restore_from_descriptors(miner)
        self.test_same_master_different_pq_keys()
        self.test_encryption_keeps_secret()
        self.test_restore_encrypted_after_keys(miner)
        self.test_restore_early_backup(early_backups, early_exports)
        self.test_secret_from_master_of_earlier_build(miner)

    def prepare_restore_below_pq_height(self):
        self.log.info("A locked wallet with a secret, restored on a node below PQHeight (initial sync)")
        node, node1 = self.nodes
        node.createwallet(wallet_name="ibd", passphrase="pass")
        w = node.get_wallet_rpc("ibd")
        w.walletpassphrase("pass", 600)
        w.keypoolrefill()  # the post-quantum keys: LOOKAHEAD (20) per account on this node
        exported = w.exportpqsecret()
        backup = os.path.join(self.options.tmpdir, "ibd.dat")
        w.backupwallet(backup)
        node.unloadwallet("ibd")
        # A copy of the secret that hands out addresses on the synced node.
        node.createwallet(wallet_name="ibd_twin")
        node.get_wallet_rpc("ibd_twin").importpqsecret(exported["secret"], 0, 0, False, exported["fingerprint"])
        self.disconnect_nodes(0, 1)
        node1.restorewallet("ibd_restored", backup)
        assert_equal(node1.getblockcount(), 1)
        return exported

    def test_restore_below_pq_height(self, miner, exported):
        node, node1 = self.nodes
        twin = node.get_wallet_rpc("ibd_twin")
        addresses = [twin.getnewaddress() for _ in range(31)]
        miner.sendtoaddress(addresses[LOOKAHEAD - 1], 1)  # the last key stored in the backup
        miner.sendtoaddress(addresses[30], 2)  # beyond it
        self.generate(node, 1, sync_fun=self.no_op)
        found_height = node.getblockcount()
        self.generate(node, 1, sync_fun=self.no_op)
        self.log.info("...catches up while locked: it sees the payment at its last key and records the need for a rescan")
        self.connect_nodes(0, 1)
        self.sync_blocks()
        restored = node1.get_wallet_rpc("ibd_restored")
        info = restored.getwalletinfo()
        assert_equal(info["pq_rescan_needed"], True)
        assert_equal(info["pq_rescan_from"], PQ_HEIGHT)
        assert_equal(info["pq_rescan_noticed_at"], found_height)
        assert_equal(restored.getbalance(), 1)
        self.log.info("...the record survives a restart, and the load warns")
        self.restart_node(1)
        self.connect_nodes(0, 1)
        res = node1.loadwallet("ibd_restored")
        assert any("rescanblockchain %d" % PQ_HEIGHT in x for x in res["warnings"]), res
        restored = node1.get_wallet_rpc("ibd_restored")
        assert_equal(restored.getwalletinfo()["pq_rescan_noticed_at"], found_height)
        self.log.info("...only a complete rescan from PQHeight or below, unlocked, clears it")
        assert found_height > PQ_HEIGHT + 1
        restored.walletpassphrase("pass", 600)
        restored.rescanblockchain(PQ_HEIGHT + 1)  # starts after PQHeight (though below the noticed block)
        assert_equal(restored.getwalletinfo()["pq_rescan_needed"], True)
        restored.rescanblockchain(PQ_HEIGHT, node1.getblockcount())  # with a stop height
        assert_equal(restored.getwalletinfo()["pq_rescan_needed"], True)
        restored.rescanblockchain(PQ_HEIGHT)
        assert "pq_rescan_needed" not in restored.getwalletinfo()
        assert_equal(restored.getbalance(), 3)
        assert_equal(restored.exportpqsecret()["secret"], exported["secret"])
        node1.unloadwallet("ibd_restored")

    def test_restore_early_backup(self, backups, exports):
        self.log.info("A backup taken before the wallet had post-quantum keys does not contain them")
        node1 = self.nodes[1]
        for name, passphrase in (("early", None), ("early_enc", "pass")):
            node1.restorewallet(name + "_restored", backups[name])
            restored = node1.get_wallet_rpc(name + "_restored")
            info = restored.getwalletinfo()
            assert_equal(info["pq_keys"], False)
            assert "pq_rescan_needed" not in info
            assert_equal(restored.getbalance(), 0)
            self.log.info("...importpqsecret with the export brings the P2MR coins back (%s)" % name)
            if passphrase:
                restored.walletpassphrase(passphrase, 600)
            e = exports[name]
            restored.importpqsecret(e["secret"], e["receive_index"], e["change_index"], True, e["fingerprint"])
            assert_equal(restored.getbalance(), 2)
            assert_equal(restored.exportpqsecret()["secret"], e["secret"])

        self.log.info("A wallet encrypted at creation gets random keys then, and is never asked for a rescan")
        node1.createwallet(wallet_name="new_encrypted", passphrase="pass")
        w = node1.get_wallet_rpc("new_encrypted")
        info = w.getwalletinfo()
        assert_equal(info["pq_keys"], True)
        assert_equal(info["pq_secret_from_master"], False)
        assert "pq_rescan_needed" not in info
        assert w.getnewaddress().startswith(P2MR_PREFIX)  # locked: the stored keys are handed out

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

        self.log.info("A rescan finds a payment beyond the keys that only a later payment extends them to")
        node.createwallet("ooo_src")
        ooo_src = node.get_wallet_rpc("ooo_src")
        handed_out = [ooo_src.getnewaddress() for _ in range(LOOKAHEAD + 6)]
        secret = ooo_src.exportpqsecret()
        start = node.getblockcount() + 1
        self.pay(miner, handed_out[LOOKAHEAD + 5], 5)  # paid first, beyond the keys a restored copy starts with
        self.pay(miner, handed_out[5], 7)  # paid later, within them: the keys are extended past the first one
        node.createwallet(wallet_name="ooo_restored", blank=True)
        ooo_restored = node.get_wallet_rpc("ooo_restored")
        ooo_restored.importpqsecret(secret["secret"], 0, 0, False, secret["fingerprint"])
        with node.assert_debug_log(["scanning again from block"]):
            ooo_restored.rescanblockchain(start)
        assert_equal(ooo_restored.getbalance(), 12)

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

    def test_backup_warnings(self):
        self.log.info("Wallets with post-quantum keys say how to back them up")
        node = self.nodes[0]
        node.createwallet("plain")
        plain = node.get_wallet_rpc("plain")
        info = plain.getwalletinfo()
        assert_equal(info["pq_keys"], False)
        assert "pq_backup_warning" not in info
        assert "warning" not in plain.listdescriptors()

        self.log.info("The random secret is not in the seed or the descriptors: every wallet with keys warns")
        src = node.get_wallet_rpc("src")
        info = src.getwalletinfo()
        assert_equal(info["pq_keys"], True)
        assert_equal(info["pq_secret_from_master"], False)
        assert "exportpqsecret" in info["pq_backup_warning"]
        assert "exportpqsecret" in src.listdescriptors()["warning"]
        assert "exportpqsecret" in src.listdescriptors(True)["warning"]
        # dumpwallet only supports legacy wallets; for a descriptor wallet it points to the right command.
        assert_raises_rpc_error(-4, "exportpqsecret", src.dumpwallet, os.path.join(self.options.tmpdir, "dump.txt"))

        self.log.info("A wallet without a master key gets a random secret too, and the warnings")
        node.createwallet(wallet_name="nomaster", blank=True)
        nomaster = node.get_wallet_rpc("nomaster")
        key = get_generate_key().privkey
        res = nomaster.importdescriptors([{"desc": descsum_create("wpkh(" + key + ")"), "timestamp": "now"}])
        assert res[0]["success"], res
        nomaster.keypoolrefill()  # creates the post-quantum keys (no active descriptor: no address to hand out)
        info = nomaster.getwalletinfo()
        assert_equal(info["pq_keys"], True)
        assert_equal(info["pq_secret_from_master"], False)
        assert "exportpqsecret" in info["pq_backup_warning"]
        assert "exportpqsecret" in nomaster.listdescriptors()["warning"]
        assert "exportpqsecret" in nomaster.listdescriptors(True)["warning"]
        assert_raises_rpc_error(-4, "exportpqsecret", nomaster.dumpwallet, os.path.join(self.options.tmpdir, "dump.txt"))

    def test_export_import(self):
        self.log.info("exportpqsecret needs an unlocked wallet with post-quantum keys")
        node = self.nodes[0]
        assert_raises_rpc_error(-4, "no post-quantum keys", node.get_wallet_rpc("plain").exportpqsecret)
        enc = node.get_wallet_rpc("enc")
        enc.walletlock()
        assert_raises_rpc_error(-13, "walletpassphrase", enc.exportpqsecret)

        src = node.get_wallet_rpc("src")
        exported = src.exportpqsecret()
        assert_equal(len(exported["secret"]), 64)
        assert_equal(exported["receive_index"], 46)
        # The fingerprint is the first 4 bytes of the hash of the check key.
        assert_equal(exported["fingerprint"], hash256(bytes.fromhex(exported["check_pubkey"]))[:4].hex())

        self.log.info("importpqsecret into a new wallet, with the exported indexes: full balance after the rescan")
        node.createwallet("imported")
        imported = node.get_wallet_rpc("imported")
        self.log.info("A fingerprint that does not match the secret is refused before anything is written")
        typo = exported["secret"][:-1] + ("0" if exported["secret"][-1] != "0" else "1")
        assert_raises_rpc_error(-8, "not %s" % exported["fingerprint"], imported.importpqsecret, typo, 0, 0, True, exported["fingerprint"])
        assert_raises_rpc_error(-8, "8 hex characters", imported.importpqsecret, exported["secret"], 0, 0, True, "abc")
        assert_equal(imported.getwalletinfo()["pq_keys"], False)
        imported.importpqsecret(exported["secret"], exported["receive_index"], exported["change_index"], True, exported["fingerprint"].upper())
        assert_equal(imported.getbalance(), 3)
        info = imported.getwalletinfo()
        assert_equal(info["pq_keys"], True)
        assert_equal(info["pq_secret_from_master"], False)
        assert "exportpqsecret" in info["pq_backup_warning"]
        assert_equal(imported.exportpqsecret(), exported)

        self.log.info("Without the indexes, the rescan still finds every coin by deriving ahead")
        node.createwallet("imported_no_index")
        imported2 = node.get_wallet_rpc("imported_no_index")
        imported2.importpqsecret(exported["secret"])
        assert_equal(imported2.getbalance(), 3)

        self.log.info("Into an encrypted wallet only while it is unlocked")
        # Blank: a wallet encrypted at creation past PQHeight gets its own post-quantum keys then.
        node.createwallet(wallet_name="imported_enc", passphrase="pass", blank=True)
        imported_enc = node.get_wallet_rpc("imported_enc")
        assert_raises_rpc_error(-13, "walletpassphrase", imported_enc.importpqsecret, exported["secret"])
        imported_enc.walletpassphrase("pass", 600)
        imported_enc.importpqsecret(exported["secret"], exported["receive_index"], exported["change_index"])
        assert_equal(imported_enc.getbalance(), 3)
        imported_enc.walletlock()
        # The secret is stored encrypted: a locked wallet cannot reveal it.
        assert_raises_rpc_error(-13, "walletpassphrase", imported_enc.exportpqsecret)

        self.log.info("A wallet that has other post-quantum keys refuses a different secret; its own is accepted")
        enc.walletpassphrase("pass", 600)
        assert_raises_rpc_error(-4, "different post-quantum secret", enc.importpqsecret, exported["secret"])
        src.importpqsecret(exported["secret"], 50, 0, False)
        assert_equal(src.exportpqsecret()["receive_index"], 50)
        assert_raises_rpc_error(-8, "hex", src.importpqsecret, "zz")
        assert_raises_rpc_error(-4, "32 bytes", node.get_wallet_rpc("plain").importpqsecret, "00" * 31)

    def test_restore_from_descriptors(self, miner):
        self.log.info("Descriptor backup: the P2MR coins need exportpqsecret too")
        node1 = self.nodes[1]  # default lookahead (100)
        node1.createwallet("seeded")
        seeded = node1.get_wallet_rpc("seeded")
        addresses = [seeded.getnewaddress() for _ in range(31)]
        assert all(a.startswith(P2MR_PREFIX) for a in addresses)
        self.pay(miner, addresses[30], 1)  # index 30: found through the lookahead, not through stored indexes
        self.pay(miner, addresses[2], 2)
        assert_equal(seeded.getbalance(), 3)
        exported = seeded.exportpqsecret()
        assert "exportpqsecret" in seeded.listdescriptors(True)["warning"]

        requests = self.descriptor_requests(seeded)
        node1.createwallet(wallet_name="from_descriptors", blank=True)
        restored = node1.get_wallet_rpc("from_descriptors")
        assert all(r["success"] for r in restored.importdescriptors(requests))
        # The import creates no post-quantum keys: nothing is derived from the imported master key.
        assert_equal(restored.getwalletinfo()["pq_keys"], False)
        assert_equal(restored.getbalance(), 0)
        restored.importpqsecret(exported["secret"], 0, 0, True, exported["fingerprint"])
        assert_equal(restored.getbalance(), 3)
        # The same secret; the next address continues after the last one found in use.
        restored_export = restored.exportpqsecret()
        assert_equal(restored_export["secret"], exported["secret"])
        assert_equal(restored_export["check_pubkey"], exported["check_pubkey"])
        assert_equal(restored_export["receive_index"], 31)
        assert restored.getnewaddress() not in addresses
        self.log.info("...and the restored wallet spends them")
        restored.sendtoaddress(miner.getnewaddress(), 2.5)
        self.generate(self.nodes[0], 1)
        assert restored.getbalance() < Decimal("0.5")

    def test_same_master_different_pq_keys(self):
        self.log.info("Two wallets that import the same xprv as active descriptors get different P2MR addresses")
        node1 = self.nodes[1]
        requests = self.descriptor_requests(node1.get_wallet_rpc("seeded"))
        assert any(r["active"] for r in requests)
        addresses, fingerprints = [], []
        for name in ("same_xprv_a", "same_xprv_b"):
            node1.createwallet(wallet_name=name, blank=True)
            w = node1.get_wallet_rpc(name)
            assert all(r["success"] for r in w.importdescriptors(requests))
            addresses.append(w.getnewaddress())
            info = w.getwalletinfo()
            assert_equal(info["pq_secret_from_master"], False)
            fingerprints.append(w.exportpqsecret()["fingerprint"])
        assert all(a.startswith(P2MR_PREFIX) for a in addresses)
        # ...the post-quantum secret is random: never derived from the imported master key.
        assert addresses[0] != addresses[1]
        assert fingerprints[0] != fingerprints[1]
        assert fingerprints[0] != node1.get_wallet_rpc("seeded").exportpqsecret()["fingerprint"]

    @staticmethod
    def descriptor_requests(wallet):
        requests = []
        for d in wallet.listdescriptors(True)["descriptors"]:
            request = {"desc": d["desc"], "timestamp": d["timestamp"], "active": d["active"]}
            if "internal" in d:
                request["internal"] = d["internal"]
            if "range" in d:
                request["range"] = d["range"]
                request["next_index"] = d["next"]
            requests.append(request)
        return requests

    def test_restore_encrypted_after_keys(self, miner):
        self.log.info("Wallet encrypted after it got post-quantum keys: descriptors + exportpqsecret restore it")
        node = self.nodes[0]
        node.createwallet("enc_after")
        w = node.get_wallet_rpc("enc_after")
        self.pay(miner, w.getnewaddress(), 1)
        w.encryptwallet("pass")
        w.walletpassphrase("pass", 600)
        exported = w.exportpqsecret()
        requests = self.descriptor_requests(w)
        assert_equal(w.getbalance(), 1)

        node.createwallet(wallet_name="enc_after_restored", blank=True)
        restored = node.get_wallet_rpc("enc_after_restored")
        assert all(r["success"] for r in restored.importdescriptors(requests))
        assert_equal(restored.getwalletinfo()["pq_keys"], False)
        assert_equal(restored.getbalance(), 0)
        restored.importpqsecret(exported["secret"], exported["receive_index"], exported["change_index"], True, exported["fingerprint"])
        assert_equal(restored.getbalance(), 1)
        assert_equal(restored.exportpqsecret()["secret"], exported["secret"])
        info = restored.getwalletinfo()
        assert_equal(info["pq_secret_from_master"], False)
        assert "exportpqsecret" in info["pq_backup_warning"]

    def test_encryption_keeps_secret(self):
        self.log.info("encryptwallet keeps the post-quantum secret (encrypted) and warns that it was not replaced")
        node = self.nodes[0]
        for name, use in (("encrypt_later", True), ("encrypt_unused", False)):
            node.createwallet(name)
            w = node.get_wallet_rpc(name)
            if use:
                address = w.getnewaddress()
            else:
                w.keypoolrefill()  # creates the post-quantum keys, hands out no address
            before = w.exportpqsecret()
            result = w.encryptwallet("pass")
            assert "post-quantum keys were NOT replaced" in result
            # The secret is stored encrypted: the locked wallet cannot reveal it.
            assert_raises_rpc_error(-13, "walletpassphrase", w.exportpqsecret)
            # The key commitment was rewritten over the new ciphertext in the encryption's batch: the locked
            # wallet hands out P2MR addresses without asking for an unlock first.
            with node.assert_debug_log(expected_msgs=[], unexpected_msgs=["Unlock the wallet once"]):
                assert w.getnewaddress().startswith(P2MR_PREFIX)
                assert w.getrawchangeaddress().startswith(P2MR_PREFIX)
            w.walletpassphrase("pass", 600)
            assert_equal(w.exportpqsecret()["secret"], before["secret"])
            if use:
                assert w.getaddressinfo(address)["ismine"]
            info = w.getwalletinfo()
            assert_equal(info["pq_secret_from_master"], False)
            assert "exportpqsecret" in info["pq_backup_warning"]
            assert "exportpqsecret" in w.listdescriptors(True)["warning"]
            w.walletlock()
            w.unloadwallet()
            node.loadwallet(name)  # the commitment on disk matches, too
            with node.assert_debug_log(expected_msgs=[], unexpected_msgs=["Unlock the wallet once"]):
                assert w.getnewaddress().startswith(P2MR_PREFIX)

    def test_secret_from_master_of_earlier_build(self, miner):
        if not self.is_sqlite_compiled() or not self.options.descriptors:
            return
        self.log.info("A wallet whose secret an earlier build derived from the master key still works, and warns")
        node = self.nodes[0]
        node.createwallet("derived_old")
        w = node.get_wallet_rpc("derived_old")
        address = w.getnewaddress()
        self.pay(miner, address, 1)
        node.unloadwallet("derived_old")
        # The record "pqorigin" of the earlier builds: origin 1 (descriptor master) and the id of the master key.
        path = os.path.join(node.datadir, self.chain, "wallets", "derived_old", "wallet.dat")
        conn = sqlite3.connect(path)
        conn.execute("INSERT INTO main VALUES (?, ?)", (bytes([8]) + b"pqorigin", bytes([1]) + bytes(range(20))))
        conn.commit()
        conn.close()
        res = node.loadwallet("derived_old")
        assert any("derived from its master private key" in x for x in res.get("warnings", [])), res
        info = w.getwalletinfo()
        assert_equal(info["pq_secret_from_master"], True)
        assert "quantum attacker" in info["pq_secret_warning"]
        assert "exportpqsecret" in info["pq_backup_warning"]
        assert_equal(w.getbalance(), 1)
        assert w.getnewaddress().startswith(P2MR_PREFIX)
        w.sendtoaddress(miner.getnewaddress(), 0.5)
        self.generate(node, 1)
        assert w.getbalance() < Decimal("0.5")


if __name__ == '__main__':
    PQBackupTest().main()
