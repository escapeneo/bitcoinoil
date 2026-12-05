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
- The secret is derived from the wallet's master key: a descriptor backup (listdescriptors true, then
  importdescriptors into a blank wallet) restores the P2MR coins, also on index 30. Wallets without a master key,
  imported secrets and wallets encrypted after they got the keys keep the backup warning.
"""
from decimal import Decimal
import os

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
        self.log.info("Back up two wallets before they have any post-quantum keys (before activation)")
        early_backups = {}
        for name, passphrase in (("early", None), ("early_enc", "pass")):
            node.createwallet(wallet_name=name, passphrase=passphrase)
            assert_equal(node.get_wallet_rpc(name).getwalletinfo()["pq_keys"], False)
            early_backups[name] = os.path.join(self.options.tmpdir, name + ".dat")
            node.get_wallet_rpc(name).backupwallet(early_backups[name])
        self.generate(node, PQ_HEIGHT + 10)
        early_secrets = {}
        for name in early_backups:
            w = node.get_wallet_rpc(name)
            if name == "early_enc":
                w.walletpassphrase("pass", 600)
            for _ in range(2):
                address = w.getnewaddress()
                assert address.startswith(P2MR_PREFIX)
                self.pay(miner, address, 1)
            assert_equal(w.getwalletinfo()["pq_secret_from_master"], True)
            early_secrets[name] = w.exportpqsecret()["secret"]

        self.test_lookahead()
        self.test_restore_finds_later_addresses(miner)
        self.test_restore_locked(miner)
        self.test_backup_warnings()
        self.test_export_import()
        self.test_restore_from_descriptors(miner)
        self.test_encryption_keeps_secret()
        self.test_restore_encrypted_after_keys(miner)
        self.test_restore_early_backup(early_backups, early_secrets)

    def test_restore_early_backup(self, backups, secrets):
        self.log.info("A backup taken before the wallet had post-quantum keys restores them, on another node")
        node1 = self.nodes[1]
        node1.restorewallet("early_restored", backups["early"])
        restored = node1.get_wallet_rpc("early_restored")
        # The keys are derived from the master key before the rescan of the load, which finds the P2MR coins.
        assert_equal(restored.getbalance(), 2)
        assert_equal(restored.exportpqsecret()["secret"], secrets["early"])
        self.log.info("Encrypted: the load cannot derive them; it warns and asks for a rescan")
        res = node1.restorewallet("early_enc_restored", backups["early_enc"])
        assert any("no post-quantum keys yet" in w for w in res["warnings"]), res
        restored = node1.get_wallet_rpc("early_enc_restored")
        info = restored.getwalletinfo()
        assert_equal(info["pq_keys"], False)
        assert_equal(info["pq_rescan_needed"], True)
        self.log.info("Few blocks since PQHeight: the first unlock derives the keys and rescans them")
        restored.walletpassphrase("pass", 600)
        assert "pq_rescan_needed" not in restored.getwalletinfo()
        assert_equal(restored.getbalance(), 2)
        assert_equal(restored.exportpqsecret()["secret"], secrets["early_enc"])
        assert_equal(restored.exportpqsecret()["receive_index"], 2)

        self.log.info("Many blocks since PQHeight: the unlock derives the keys; no P2MR address before a rescan")
        self.generate(self.nodes[0], 720)
        node1.restorewallet("early_enc_restored2", backups["early_enc"])
        restored = node1.get_wallet_rpc("early_enc_restored2")
        assert_equal(restored.getwalletinfo()["pq_rescan_needed"], True)
        restored.walletpassphrase("pass", 600)
        info = restored.getwalletinfo()
        assert_equal(info["pq_keys"], True)
        assert_equal(info["pq_rescan_needed"], True)
        assert_raises_rpc_error(None, "rescanblockchain %d" % PQ_HEIGHT, restored.getnewaddress)
        assert_raises_rpc_error(None, "rescanblockchain %d" % PQ_HEIGHT, restored.getrawchangeaddress)
        self.log.info("A rescan that starts after PQHeight does not count; one from PQHeight does")
        restored.rescanblockchain(PQ_HEIGHT + 1)
        assert_equal(restored.getwalletinfo()["pq_rescan_needed"], True)
        restored.rescanblockchain(PQ_HEIGHT)
        assert "pq_rescan_needed" not in restored.getwalletinfo()
        assert_equal(restored.getbalance(), 2)
        # The used indexes 0 and 1 were found: the next address is index 2.
        assert_equal(restored.exportpqsecret()["receive_index"], 2)
        restored.getnewaddress()
        assert_equal(restored.exportpqsecret()["receive_index"], 3)

        self.log.info("A wallet encrypted at creation gets its keys then, and is never asked for a rescan")
        node1.createwallet(wallet_name="new_encrypted", passphrase="pass")
        w = node1.get_wallet_rpc("new_encrypted")
        info = w.getwalletinfo()
        assert_equal(info["pq_keys"], True)
        assert "pq_rescan_needed" not in info
        w.walletpassphrase("pass", 600)
        assert w.getnewaddress().startswith(P2MR_PREFIX)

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

    def test_backup_warnings(self):
        self.log.info("Wallets with post-quantum keys say how to back them up")
        node = self.nodes[0]
        node.createwallet("plain")
        plain = node.get_wallet_rpc("plain")
        info = plain.getwalletinfo()
        assert_equal(info["pq_keys"], False)
        assert "pq_backup_warning" not in info
        assert "warning" not in plain.listdescriptors()

        self.log.info("A secret derived from the wallet's master key needs no extra backup")
        src = node.get_wallet_rpc("src")
        info = src.getwalletinfo()
        assert_equal(info["pq_keys"], True)
        assert_equal(info["pq_secret_from_master"], True)
        assert "pq_backup_warning" not in info
        assert "warning" not in src.listdescriptors()
        assert "warning" not in src.listdescriptors(True)
        # dumpwallet only supports legacy wallets; for a descriptor wallet it points to the right command.
        assert_raises_rpc_error(-4, "listdescriptors true", src.dumpwallet, os.path.join(self.options.tmpdir, "dump.txt"))

        self.log.info("A wallet without a master key gets a random secret, and the warnings")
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
        # An imported secret is not derived from this wallet's master key: the backup warning applies.
        assert_equal(info["pq_secret_from_master"], False)
        assert "exportpqsecret" in info["pq_backup_warning"]
        assert_equal(imported.exportpqsecret(), exported)

        self.log.info("Without the indexes, the rescan still finds every coin by deriving ahead")
        node.createwallet("imported_no_index")
        imported2 = node.get_wallet_rpc("imported_no_index")
        imported2.importpqsecret(exported["secret"])
        assert_equal(imported2.getbalance(), 3)

        self.log.info("Into an encrypted wallet only while it is unlocked")
        node.createwallet(wallet_name="imported_enc", passphrase="pass")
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
        self.log.info("Descriptor backup: P2MR coins come back after importdescriptors into a new wallet")
        node1 = self.nodes[1]  # default lookahead (100)
        node1.createwallet("seeded")
        seeded = node1.get_wallet_rpc("seeded")
        addresses = [seeded.getnewaddress() for _ in range(31)]
        assert all(a.startswith(P2MR_PREFIX) for a in addresses)
        self.pay(miner, addresses[30], 1)  # index 30: found through the lookahead, not through stored indexes
        self.pay(miner, addresses[2], 2)
        assert_equal(seeded.getbalance(), 3)
        assert_equal(seeded.getwalletinfo()["pq_secret_from_master"], True)
        exported = seeded.exportpqsecret()

        assert "warning" not in seeded.listdescriptors(True)
        requests = self.descriptor_requests(seeded)
        node1.createwallet(wallet_name="from_descriptors", blank=True)
        restored = node1.get_wallet_rpc("from_descriptors")
        assert all(r["success"] for r in restored.importdescriptors(requests))
        assert_equal(restored.getbalance(), 3)
        info = restored.getwalletinfo()
        assert_equal(info["pq_keys"], True)
        assert_equal(info["pq_secret_from_master"], True)
        assert "pq_backup_warning" not in info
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
        # importdescriptors derived keys from the new (active) master: not the ones that hold the coin.
        info = restored.getwalletinfo()
        assert_equal(info["pq_keys"], True)
        assert_equal(info["pq_secret_from_master"], True)
        assert_equal(restored.getbalance(), 0)
        self.log.info("importpqsecret replaces the unused derived secret")
        restored.importpqsecret(exported["secret"], exported["receive_index"], exported["change_index"], True, exported["fingerprint"])
        assert_equal(restored.getbalance(), 1)
        assert_equal(restored.exportpqsecret()["secret"], exported["secret"])
        info = restored.getwalletinfo()
        assert_equal(info["pq_secret_from_master"], False)
        assert "exportpqsecret" in info["pq_backup_warning"]

        self.log.info("A derived secret that has received coins is never replaced")
        node.createwallet("used_derived")
        used = node.get_wallet_rpc("used_derived")
        self.pay(miner, used.getnewaddress(), 1)
        assert_raises_rpc_error(-4, "different post-quantum secret", used.importpqsecret, exported["secret"])
        self.log.info("...nor one that only found its keys used on chain (next indexes moved by the rescan)")
        node.createwallet(wallet_name="used_restored", blank=True)
        used_restored = node.get_wallet_rpc("used_restored")
        assert all(r["success"] for r in used_restored.importdescriptors(self.descriptor_requests(used)))
        assert_equal(used_restored.getbalance(), 1)
        assert_raises_rpc_error(-4, "different post-quantum secret", used_restored.importpqsecret, exported["secret"])

    def test_encryption_keeps_secret(self):
        self.log.info("encryptwallet keeps the post-quantum secret and warns: it is no longer derived from the new seed")
        node = self.nodes[0]
        node.createwallet("encrypt_later")
        w = node.get_wallet_rpc("encrypt_later")
        address = w.getnewaddress()
        before = w.exportpqsecret()
        assert_equal(w.getwalletinfo()["pq_secret_from_master"], True)
        result = w.encryptwallet("pass")
        assert "post-quantum keys were NOT replaced" in result
        w.walletpassphrase("pass", 600)
        assert_equal(w.exportpqsecret(), before)
        assert w.getaddressinfo(address)["ismine"]
        info = w.getwalletinfo()
        assert_equal(info["pq_secret_from_master"], False)
        assert "exportpqsecret" in info["pq_backup_warning"]
        assert "exportpqsecret" in w.listdescriptors(True)["warning"]

        self.log.info("encryptwallet derives unused post-quantum keys again from the new master key")
        node.createwallet("encrypt_unused")
        w = node.get_wallet_rpc("encrypt_unused")
        w.keypoolrefill()  # creates the post-quantum keys from the master key, hands out no address
        before = w.exportpqsecret()
        assert_equal((before["receive_index"], before["change_index"]), (0, 0))
        assert_equal(w.getwalletinfo()["pq_secret_from_master"], True)
        result = w.encryptwallet("pass")
        assert "post-quantum" not in result
        info = w.getwalletinfo()
        assert_equal(info["pq_keys"], True)
        assert_equal(info["pq_secret_from_master"], True)
        assert "pq_backup_warning" not in info
        w.walletpassphrase("pass", 600)
        after = w.exportpqsecret()
        assert before["secret"] != after["secret"]
        assert before["fingerprint"] != after["fingerprint"]
        assert "warning" not in w.listdescriptors(True)
        self.log.info("...so a backup of the new master key restores them")
        node.createwallet(wallet_name="encrypt_unused_restored", blank=True)
        restored = node.get_wallet_rpc("encrypt_unused_restored")
        assert all(r["success"] for r in restored.importdescriptors(self.descriptor_requests(w)))
        assert_equal(restored.exportpqsecret()["secret"], after["secret"])
        self.log.info("...and a payment to the first address after encryption is seen by the restored wallet")
        miner = node.get_wallet_rpc(self.default_wallet_name)
        address = w.getnewaddress()
        assert_equal(restored.getnewaddress(), address)
        self.pay(miner, address, 1)
        assert_equal(w.getbalance(), 1)
        assert_equal(restored.getbalance(), 1)

        self.log.info("A wallet encrypted at creation derives its post-quantum keys from its (only) master key")
        node.createwallet(wallet_name="encrypted_at_creation", passphrase="pass")
        w = node.get_wallet_rpc("encrypted_at_creation")
        w.walletpassphrase("pass", 600)
        w.getnewaddress()
        assert_equal(w.getwalletinfo()["pq_secret_from_master"], True)


if __name__ == '__main__':
    PQBackupTest().main()
