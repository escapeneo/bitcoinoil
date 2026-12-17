#!/usr/bin/env python3
# Copyright (c) 2026 The BitcoinOil developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""BTCOIL-PQ-001 edge cases: reorganisations across each stage boundary, the mempool at each boundary,
damaged post-quantum wallet records, and wallets without private keys. At the switch-off, a P2MR spend
through a plain tapscript leaf (valid until then) must leave the mempool, or no block could be built.
The blocks just below PQHeight may not create P2MR outputs (guard window, pq-output-premature).

Stages on this regtest chain: PQHeight 300, Phase A 305, EC switch-off 312.
Ported from the Shibacoin post-quantum work.
"""
from decimal import Decimal
import hashlib
import os
import shutil
import sqlite3
import struct

from test_framework.messages import COIN, COutPoint, CTransaction, CTxIn, CTxInWitness, CTxOut, ser_string_vector
from test_framework.psbt import PSBT, PSBT_IN_FINAL_SCRIPTSIG, PSBT_IN_FINAL_SCRIPTWITNESS, PSBT_IN_NON_WITNESS_UTXO, PSBT_IN_WITNESS_UTXO
from test_framework.segwit_addr import encode_segwit_address
from test_framework.test_framework import BitcoinOilTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error

PQ_HEIGHT = 300
PHASE_A = 305
EC_OFF = 312
P2MR_PREFIX = "rbtco1z"
RAW_FEE = Decimal("0.01")


def tagged_hash(tag, data):
    t = hashlib.sha256(tag.encode()).digest()
    return hashlib.sha256(t + t + data).digest()


def db_key(name, *ints):
    return bytes([len(name)]) + name.encode() + b"".join(struct.pack("<I", i) for i in ints)


class PQEdgeTest(BitcoinOilTestFramework):
    def add_options(self, parser):
        self.add_wallet_options(parser)

    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 1
        self.extra_args = [[f"-pqheight={PQ_HEIGHT}", f"-pqphaseadelay={PHASE_A - PQ_HEIGHT}",
                            f"-pqecoffdelay={EC_OFF - PQ_HEIGHT}", "-fallbackfee=0.0002", "-txindex=1"]]

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def mine(self, node, n, address):
        return self.generatetoaddress(node, n, address, sync_fun=self.no_op)

    def spend(self, node, utxo, dest):
        raw = node.createrawtransaction([{"txid": utxo["txid"], "vout": utxo["vout"]}], [{dest: utxo["amount"] - RAW_FEE}])
        signed = node.signrawtransactionwithwallet(raw)
        assert signed["complete"], signed
        return signed["hex"]

    def abandoned(self, node, txid):
        return any(d.get("abandoned", False) for d in node.gettransaction(txid)["details"])

    def is_p2mr(self, node, txid, vout):
        return node.getrawtransaction(txid, True)["vout"][vout]["scriptPubKey"]["hex"].startswith("5220")

    def run_test(self):
        node = self.nodes[0]
        legacy = node.getnewaddress()
        self.mine(node, PQ_HEIGHT - 2, legacy)  # 298
        self.log.info("getdeploymentinfo reports the three post-quantum stages like buried deployments")
        deployments = node.getdeploymentinfo()["deployments"]
        assert_equal(deployments["pq"], {"type": "buried", "active": False, "height": PQ_HEIGHT})
        assert_equal(deployments["pq_phase_a"], {"type": "buried", "active": False, "height": PHASE_A})
        assert_equal(deployments["pq_ec_off"], {"type": "buried", "active": False, "height": EC_OFF})
        self.log.info("Guard window below PQHeight: no block may create a P2MR output")
        foreign_p2mr = encode_segwit_address("rbtco", 2, b"\x09" * 32)
        coin = node.listunspent()[0]
        early_hex = self.spend(node, coin, foreign_p2mr)
        assert_raises_rpc_error(-26, "p2mr-not-active", node.sendrawtransaction, early_hex)
        assert_raises_rpc_error(-25, "pq-output-premature", node.rpc.generateblock, legacy, [early_hex])
        assert_raises_rpc_error(None, "pq-output-premature", node.rpc.generateblock, foreign_p2mr, [])
        assert_equal(node.getblockcount(), PQ_HEIGHT - 2)
        self.mine(node, 1, legacy)  # 299: the next block is the first post-quantum one
        pq = node.getnewaddress()
        assert pq.startswith(P2MR_PREFIX)
        utxos = sorted(node.listunspent(), key=lambda u: u["confirmations"], reverse=True)

        self.log.info("Reorganisation across PQHeight")
        pay_hex = self.spend(node, utxos[0], pq)
        pay = node.sendrawtransaction(pay_hex)
        self.mine(node, 1, legacy)  # 300
        spend_hex = self.spend(node, {"txid": pay, "vout": 0, "amount": utxos[0]["amount"] - RAW_FEE}, pq)
        spend = node.sendrawtransaction(spend_hex)
        self.mine(node, 1, legacy)  # 301
        assert_equal(node.gettransaction(spend)["confirmations"], 1)
        old_299 = node.getblockhash(PQ_HEIGHT - 1)
        with node.assert_debug_log(expected_msgs=["Post-quantum stage boundary at height 300", "(no script verified)"]):
            node.invalidateblock(old_299)
        assert_equal(node.getblockcount(), PQ_HEIGHT - 2)
        self.log.info("Below PQHeight again: nothing that pays or spends P2MR is left in the mempool")
        assert_equal(node.getrawmempool(), [])
        assert_raises_rpc_error(-26, "p2mr-not-active", node.sendrawtransaction, pay_hex)
        assert_equal(node.gettransaction(pay)["confirmations"], 0)
        self.log.info("A different chain crosses PQHeight; the same transactions confirm on it")
        self.mine(node, 1, node.getnewaddress())  # 299'
        assert node.getblockhash(PQ_HEIGHT - 1) != old_299
        assert_equal(node.sendrawtransaction(pay_hex), pay)
        self.mine(node, 1, legacy)  # 300'
        assert_equal(node.sendrawtransaction(spend_hex), spend)
        self.mine(node, 1, legacy)  # 301'
        assert_equal(node.gettransaction(pay)["confirmations"], 2)
        assert_equal(node.gettransaction(spend)["confirmations"], 1)
        self.log.info("Going back to the first chain is refused cleanly and changes nothing")
        node.reconsiderblock(old_299)
        assert_equal(node.gettransaction(spend)["confirmations"], 1)

        self.log.info("Phase A boundary: a transaction with a classical output leaves the mempool; a migration stays")
        # A second wallet that is not loaded when the boundary passes.
        node.createwallet("late")
        late = node.get_wallet_rpc("late")
        node.get_wallet_rpc(self.default_wallet_name).sendtoaddress(late.getnewaddress(), 5)
        node.unloadwallet("late")
        self.mine(node, PHASE_A - 2 - node.getblockcount(), legacy)  # 303
        node.loadwallet("late")
        late_tx = late.sendtoaddress(legacy, 1)  # a classical output: invalid from Phase A
        node.unloadwallet("late")
        utxos = [u for u in node.listunspent() if not self.is_p2mr(node, u["txid"], u["vout"]) and u["spendable"]]
        to_legacy_hex = self.spend(node, utxos[0], legacy)
        to_legacy = node.sendrawtransaction(to_legacy_hex)
        to_pq = node.sendrawtransaction(self.spend(node, utxos[1], pq))
        mining = node.getnewaddress()
        assert mining.startswith(P2MR_PREFIX)
        # A parent confirmed in the last block before Phase A; its child waits in the mempool.
        parent_hex = self.spend(node, utxos[2], pq)
        with node.assert_debug_log(expected_msgs=["Post-quantum stage boundary at height 305", "(no script verified)"]):
            parent = self.generateblock(node, mining, [parent_hex], sync_fun=self.no_op)["hash"]  # 304: the next block is Phase A
        parent = node.getblock(parent)["tx"][1]
        assert_equal(node.getrawmempool(), [to_pq])
        child = node.sendrawtransaction(self.spend(node, {"txid": parent, "vout": 0, "amount": utxos[2]["amount"] - RAW_FEE}, pq))
        assert_raises_rpc_error(-26, "pq-output-not-p2mr", node.sendrawtransaction, to_legacy_hex)
        self.log.info("A wallet loaded after the boundary abandons its transaction that the stage made invalid")
        node.loadwallet("late")
        assert any(d.get("abandoned", False) for d in late.gettransaction(late_tx)["details"])
        node.unloadwallet("late")
        self.log.info("The wallet abandons it, so that its coin is available again")
        node.syncwithvalidationinterfacequeue()
        assert self.abandoned(node, to_legacy)
        assert not self.abandoned(node, to_pq)
        assert any(u["txid"] == utxos[0]["txid"] and u["vout"] == utxos[0]["vout"] for u in node.listunspent())
        self.log.info("Reorganised below Phase A, the transaction is valid again")
        node.invalidateblock(node.getblockhash(PHASE_A - 1))
        self.log.info("...and the child of a transaction of the disconnected block stays in the mempool with its parent")
        assert_equal(sorted(node.getrawmempool()), sorted([to_pq, parent, child]))
        assert_equal(node.sendrawtransaction(to_legacy_hex), to_legacy)
        self.mine(node, 1, mining)  # 304'
        assert_equal(node.gettransaction(to_legacy)["confirmations"], 1)

        self.log.info("EC switch-off boundary: a classical spend leaves the mempool")
        # A P2MR output whose tree has a plain tapscript leaf (OP_TRUE) next to an unused branch. Before the
        # switch-off a spend through that leaf is valid; after it only the SLH-DSA leaf may be used.
        leaf_script = bytes([0x51])
        leaf = tagged_hash("TapLeaf", bytes([0xc0, len(leaf_script)]) + leaf_script)
        sibling = b"\x07" * 32
        root = tagged_hash("TapBranch", b"".join(sorted([leaf, sibling])))
        tapleaf_spk = bytes.fromhex("5220") + root
        tapleaf_fund = node.sendtoaddress(encode_segwit_address("rbtco", 2, root), 1)
        tapleaf_fund2 = node.sendtoaddress(encode_segwit_address("rbtco", 2, root), 1)  # for the PSBT check below
        tapleaf_fund3 = node.sendtoaddress(encode_segwit_address("rbtco", 2, root), 1)  # for the auto-abandon check
        self.mine(node, EC_OFF - 2 - node.getblockcount(), mining)  # 310
        fund_vout = [o["n"] for o in node.getrawtransaction(tapleaf_fund, True)["vout"] if o["scriptPubKey"]["hex"] == tapleaf_spk.hex()][0]
        tx = CTransaction()
        tx.vin = [CTxIn(COutPoint(int(tapleaf_fund, 16), fund_vout))]
        tx.vout = [CTxOut(int(Decimal("0.999") * COIN), tapleaf_spk)]
        tx.wit.vtxinwit = [CTxInWitness()]
        tx.wit.vtxinwit[0].scriptWitness.stack = [leaf_script, bytes([0xc1]) + sibling]
        tx.rehash()
        tapleaf_spend_hex = tx.serialize().hex()
        tapleaf_spend = node.sendrawtransaction(tapleaf_spend_hex)
        # A wallet that receives a script-leaf spend whose parent it does not have: auto-abandon must judge the
        # input through the node (findCoins) and the shared classifier.
        node.createwallet("leafrx")
        leafrx = node.get_wallet_rpc("leafrx")
        leafrx_addr = leafrx.getnewaddress()
        fund3_vout = [o["n"] for o in node.getrawtransaction(tapleaf_fund3, True)["vout"] if o["scriptPubKey"]["hex"] == tapleaf_spk.hex()][0]
        tx3 = CTransaction()
        tx3.vin = [CTxIn(COutPoint(int(tapleaf_fund3, 16), fund3_vout))]
        tx3.vout = [CTxOut(int(Decimal("0.999") * COIN), bytes.fromhex(leafrx.getaddressinfo(leafrx_addr)["scriptPubKey"]))]
        tx3.wit.vtxinwit = [CTxInWitness()]
        tx3.wit.vtxinwit[0].scriptWitness.stack = [leaf_script, bytes([0xc1]) + sibling]
        tx3.rehash()
        leafrx_tx = node.sendrawtransaction(tx3.serialize().hex())
        assert_equal(leafrx.gettransaction(leafrx_tx)["confirmations"], 0)
        node.unloadwallet("leafrx")
        utxos = [u for u in node.listunspent() if not self.is_p2mr(node, u["txid"], u["vout"]) and u["spendable"]]
        migrate_hex = self.spend(node, utxos[0], pq)
        migrate = node.sendrawtransaction(migrate_hex)
        pq_utxos = [u for u in node.listunspent() if self.is_p2mr(node, u["txid"], u["vout"]) and u["spendable"]]
        pq_spend = node.sendrawtransaction(self.spend(node, pq_utxos[0], pq))
        assert tapleaf_spend in node.getrawmempool()
        with node.assert_debug_log(expected_msgs=["Post-quantum stage boundary at height 312", "(scripts of P2MR spends verified)"]):
            self.generateblock(node, mining, [], sync_fun=self.no_op)  # 311, empty: the next block has EC switched off
        # The SLH-DSA spend stays. The tapscript-leaf spend also spends P2MR, but fails the scripts of the next
        # block: left in the mempool it would make every block template invalid.
        assert_equal(node.getrawmempool(), [pq_spend])
        assert_raises_rpc_error(-26, "post-quantum", node.sendrawtransaction, tapleaf_spend_hex)
        node.syncwithvalidationinterfacequeue()
        assert self.abandoned(node, migrate)  # a classical spend: its coin is frozen, but no longer marked spent
        assert not self.abandoned(node, pq_spend)
        assert any(u["txid"] == utxos[0]["txid"] and u["vout"] == utxos[0]["vout"] for u in node.listunspent())
        self.log.info("A wallet without the parent abandons a received script-leaf spend")
        with node.assert_debug_log(expected_msgs=[f"Transaction {leafrx_tx} can no longer confirm under the post-quantum rules"]):
            node.loadwallet("leafrx")
        node.unloadwallet("leafrx")
        self.log.info("Templates are still valid after the switch-off (getblocktemplate, createauxblock)")
        node.getblocktemplate({"rules": ["segwit", "mweb"]})
        node.createauxblock(mining)
        assert_raises_rpc_error(-26, "secp256k1 signatures are disabled", node.sendrawtransaction, migrate_hex)
        self.log.info("A block past the switch-off that contains it is invalid")
        assert_raises_rpc_error(-25, "", node.rpc.generateblock, mining, [migrate_hex])
        assert_equal(node.getblockcount(), EC_OFF - 1)
        self.log.info("Reorganised below the switch-off, the migration is valid again and confirms")
        node.invalidateblock(node.getblockhash(EC_OFF - 1))
        assert_equal(node.sendrawtransaction(migrate_hex), migrate)
        self.mine(node, 1, mining)  # 311'
        assert_equal(node.gettransaction(migrate)["confirmations"], 1)
        self.mine(node, 2, mining)  # 312, 313
        assert_equal(node.getblockcount(), EC_OFF + 1)
        self.log.info("getdeploymentinfo: all three stages active; an earlier block gives its own view")
        deployments = node.getdeploymentinfo()["deployments"]
        assert_equal(deployments["pq"], {"type": "buried", "active": True, "height": PQ_HEIGHT})
        assert_equal(deployments["pq_phase_a"], {"type": "buried", "active": True, "height": PHASE_A})
        assert_equal(deployments["pq_ec_off"], {"type": "buried", "active": True, "height": EC_OFF})
        at = node.getdeploymentinfo(node.getblockhash(PQ_HEIGHT - 1))["deployments"]  # next block is PQHeight
        assert_equal((at["pq"]["active"], at["pq_phase_a"]["active"], at["pq_ec_off"]["active"]), (True, False, False))
        at = node.getdeploymentinfo(node.getblockhash(EC_OFF - 2))["deployments"]
        assert_equal((at["pq"]["active"], at["pq_phase_a"]["active"], at["pq_ec_off"]["active"]), (True, True, False))
        self.log.info("P2MR coins are spent normally after all of it")
        final = node.sendtoaddress(pq, 1)
        self.mine(node, 1, mining)
        assert_equal(node.gettransaction(final)["confirmations"], 1)

        self.log.info("After the switch-off a PSBT that spends a classical output is never complete")
        frozen = [u for u in node.listunspent() if not self.is_p2mr(node, u["txid"], u["vout"])][0]
        psbt = node.createpsbt([{"txid": frozen["txid"], "vout": frozen["vout"]}], [{pq: frozen["amount"] - RAW_FEE}])
        processed = node.walletprocesspsbt(psbt)
        assert_equal(processed["complete"], False)
        finalized = node.finalizepsbt(processed["psbt"])
        assert_equal(finalized["complete"], False)
        assert "frozen" in finalized["error"]
        analysis = node.analyzepsbt(processed["psbt"])
        assert_equal(analysis["next"], "creator")
        assert "frozen" in analysis["error"]
        pq_coin = [u for u in node.listunspent() if self.is_p2mr(node, u["txid"], u["vout"])][0]
        psbt = node.createpsbt([{"txid": pq_coin["txid"], "vout": pq_coin["vout"]}], [{pq: pq_coin["amount"] - RAW_FEE}])
        processed = node.walletprocesspsbt(psbt)
        assert_equal(processed["complete"], True)
        analysis = node.analyzepsbt(processed["psbt"])
        assert_equal(analysis["next"], "extractor")
        assert "error" not in analysis
        finalized = node.finalizepsbt(processed["psbt"])
        assert_equal(finalized["complete"], True)
        assert "error" not in finalized
        self.log.info("...nor one whose input has no UTXO information")
        stripped = PSBT.from_base64(processed["psbt"])
        for m in stripped.i:
            m.map.pop(PSBT_IN_WITNESS_UTXO, None)
            m.map.pop(PSBT_IN_NON_WITNESS_UTXO, None)
        stripped = stripped.to_base64()
        node.createwallet(wallet_name="psbt_other", blank=True)
        other = node.get_wallet_rpc("psbt_other")  # does not know the coin, so cannot add its UTXO
        processed_stripped = other.walletprocesspsbt(stripped)
        assert_equal(processed_stripped["complete"], False)
        assert_equal(node.finalizepsbt(stripped)["complete"], False)
        analysis = node.analyzepsbt(stripped)
        assert_equal(analysis["next"], "updater")
        assert "error" not in analysis
        self.log.info("...and a finalized classical PSBT without UTXO information shows the error, not 'updater'")
        frozen_psbt = PSBT.from_base64(node.get_wallet_rpc(self.default_wallet_name).walletprocesspsbt(node.createpsbt([{"txid": frozen["txid"], "vout": frozen["vout"]}], [{pq: frozen["amount"] - RAW_FEE}]))["psbt"])
        assert PSBT_IN_FINAL_SCRIPTWITNESS in frozen_psbt.i[0].map or PSBT_IN_FINAL_SCRIPTSIG in frozen_psbt.i[0].map
        for m in frozen_psbt.i:
            m.map.pop(PSBT_IN_WITNESS_UTXO, None)
            m.map.pop(PSBT_IN_NON_WITNESS_UTXO, None)
        frozen_b64 = frozen_psbt.to_base64()
        analysis = node.analyzepsbt(frozen_b64)
        assert_equal(analysis["next"], "creator")
        assert "post-quantum switch-off" in analysis["error"]
        assert_equal(node.finalizepsbt(frozen_b64)["complete"], False)
        assert_equal(other.walletprocesspsbt(frozen_b64)["complete"], False)
        self.log.info("...nor one that spends P2MR through a script leaf (finalized before the switch-off)")
        fund_vout2 = [o["n"] for o in node.getrawtransaction(tapleaf_fund2, True)["vout"] if o["scriptPubKey"]["hex"] == tapleaf_spk.hex()][0]
        leaf_psbt = PSBT.from_base64(node.createpsbt([{"txid": tapleaf_fund2, "vout": fund_vout2}], [{pq: Decimal("0.999")}]))
        leaf_psbt.i[0].map[PSBT_IN_WITNESS_UTXO] = CTxOut(COIN, tapleaf_spk).serialize()
        leaf_psbt.i[0].map[PSBT_IN_FINAL_SCRIPTWITNESS] = ser_string_vector([leaf_script, bytes([0xc1]) + sibling])
        leaf_b64 = leaf_psbt.to_base64()
        assert_equal(other.walletprocesspsbt(leaf_b64)["complete"], False)
        leaf_final = node.finalizepsbt(leaf_b64)
        assert_equal(leaf_final["complete"], False)
        assert "script leaf" in leaf_final["error"]
        analysis = node.analyzepsbt(leaf_b64)
        assert_equal(analysis["next"], "creator")
        assert "script leaf" in analysis["error"]
        node.unloadwallet("psbt_other")
        node.sendrawtransaction(finalized["hex"])
        self.mine(node, 1, mining)

        self.log.info("After the switch-off getbalance with minconf counts exactly the P2MR coins that deep")
        for minconf in (1, 5, 9, 12, 15, 20, 40):
            coins = [u for u in node.listunspent(minconf) if self.is_p2mr(node, u["txid"], u["vout"])]
            assert_equal(node.getbalance("*", minconf), sum(u["amount"] for u in coins))

        self.wallets_without_private_keys(node, pq)
        self.locked_wallet_rescan_flag(node, pq)
        if self.is_sqlite_compiled() and self.options.descriptors:
            self.damaged_records(node)
            self.locked_wallet_damaged_key(node)

    def locked_wallet_rescan_flag(self, node, mining):
        self.log.info("A locked wallet that finds a used address at the end of its keys asks for a rescan")
        node.createwallet(wallet_name="lockedscan", passphrase="pass")
        locked = node.get_wallet_rpc("lockedscan")
        locked.walletpassphrase("pass", 600)
        locked.getnewaddress()  # creates the post-quantum keys: indexes 0..100 are stored
        exported = locked.exportpqsecret()
        locked.walletlock()
        # A second wallet with the same secret hands out the address that the locked wallet stores last.
        node.createwallet(wallet_name="lockedscan_twin")
        twin = node.get_wallet_rpc("lockedscan_twin")
        twin.importpqsecret(exported["secret"], 0, 0, False, exported["fingerprint"])
        far = [twin.getnewaddress() for _ in range(exported["receive_index"] + 100)][-1]
        assert "pq_rescan_needed" not in locked.getwalletinfo()
        node.get_wallet_rpc(self.default_wallet_name).sendtoaddress(far, 1)
        self.mine(node, 1, mining)
        assert_equal(locked.getaddressinfo(far)["ismine"], True)
        assert_equal(locked.getwalletinfo()["pq_rescan_needed"], True)
        self.log.info("...and a rescan with the wallet unlocked clears it")
        locked.walletpassphrase("pass", 600)
        locked.rescanblockchain()
        assert "pq_rescan_needed" not in locked.getwalletinfo()
        node.unloadwallet("lockedscan")
        node.unloadwallet("lockedscan_twin")

    def locked_wallet_damaged_key(self, node):
        self.log.info("A locked wallet hands out an address only if its stored keys match their commitment")
        node.createwallet(wallet_name="pqenc", descriptors=True, passphrase="pass")
        w = node.get_wallet_rpc("pqenc")
        w.walletpassphrase("pass", 600)
        w.getnewaddress()
        w.walletlock()
        assert w.getnewaddress().startswith(P2MR_PREFIX)  # locked: the commitment is checked, not the secret
        node.unloadwallet("pqenc")
        wallets = os.path.join(node.datadir, self.chain, "wallets")
        source = os.path.join(wallets, "pqenc", "wallet.dat")
        for name in ("pqenc_ok", "pqenc_bad", "pqenc_rc2", "pqenc_badsecret"):
            os.makedirs(os.path.join(wallets, name))
            shutil.copyfile(source, os.path.join(wallets, name, "wallet.dat"))
        conn = sqlite3.connect(os.path.join(wallets, "pqenc_bad", "wallet.dat"))
        key = db_key("pqkey", 0, 5)  # not handed out yet
        v = bytearray(conn.execute("SELECT value FROM main WHERE key = ?", (key,)).fetchone()[0])
        v[-1] ^= 0x01
        assert_equal(conn.execute("UPDATE main SET value = ? WHERE key = ?", (bytes(v), key)).rowcount, 1)
        conn.commit()
        conn.close()

        node.loadwallet("pqenc_ok")
        expected = node.get_wallet_rpc("pqenc_ok").getnewaddress()
        node.loadwallet("pqenc_bad")
        bad = node.get_wallet_rpc("pqenc_bad")
        assert_raises_rpc_error(None, "Unlock the wallet once", bad.getnewaddress)
        self.log.info("...unlocking repairs the key and records the commitment again")
        bad.walletpassphrase("pass", 600)
        assert_equal(bad.getnewaddress(), expected)
        bad.walletlock()
        node.unloadwallet("pqenc_bad")
        node.loadwallet("pqenc_bad")
        assert_equal(node.get_wallet_rpc("pqenc_bad").getnewaddress(), node.get_wallet_rpc("pqenc_ok").getnewaddress())

        self.log.info("A damaged encrypted secret: the locked wallet hands out no address it could never spend")
        conn = sqlite3.connect(os.path.join(wallets, "pqenc_badsecret", "wallet.dat"))
        key = db_key("pqcsecret")
        v = bytearray(conn.execute("SELECT value FROM main WHERE key = ?", (key,)).fetchone()[0])
        v[-1] ^= 0x01
        assert_equal(conn.execute("UPDATE main SET value = ? WHERE key = ?", (bytes(v), key)).rowcount, 1)
        conn.commit()
        conn.close()
        node.loadwallet("pqenc_badsecret")
        assert_raises_rpc_error(None, "Unlock the wallet once", node.get_wallet_rpc("pqenc_badsecret").getnewaddress)
        node.unloadwallet("pqenc_badsecret")

        self.log.info("A wallet of the rc2 test build (no commitment record) hands out addresses while locked")
        rc2_path = os.path.join(wallets, "pqenc_rc2", "wallet.dat")
        conn = sqlite3.connect(rc2_path)
        assert_equal(conn.execute("DELETE FROM main WHERE key = ?", (db_key("pqkeyshash"),)).rowcount, 1)
        conn.commit()
        conn.close()
        node.loadwallet("pqenc_rc2")
        rc2 = node.get_wallet_rpc("pqenc_rc2")
        assert_equal(rc2.getnewaddress(), expected)
        self.log.info("...and records the commitment when it is unlocked")
        with node.assert_debug_log(expected_msgs=["Recorded the commitment to the post-quantum keys"]):
            rc2.walletpassphrase("pass", 600)
        rc2.walletlock()
        node.unloadwallet("pqenc_rc2")
        conn = sqlite3.connect(rc2_path)
        assert conn.execute("SELECT value FROM main WHERE key = ?", (db_key("pqkeyshash"),)).fetchone() is not None
        conn.close()

    def wallets_without_private_keys(self, node, pq):
        self.log.info("A wallet without private keys cannot create post-quantum keys")
        node.createwallet(wallet_name="watch", disable_private_keys=True)
        watch = node.get_wallet_rpc("watch")
        assert_raises_rpc_error(None, "", watch.getnewaddress, "", "p2mr")
        assert_equal(watch.getwalletinfo()["pq_keys"], False)
        self.log.info("...but it can watch a P2MR address")
        if self.options.descriptors:
            desc = watch.getdescriptorinfo("addr(%s)" % pq)["descriptor"]
            assert_equal(watch.importdescriptors([{"desc": desc, "timestamp": 0}])[0]["success"], True)
        else:
            watch.importaddress(pq, "", True)
        info = watch.getaddressinfo(pq)
        assert info["iswatchonly"] or info["ismine"]
        coins = [u for u in watch.listunspent() if u["address"] == pq]
        assert len(coins) > 0
        raw = node.createrawtransaction([{"txid": coins[0]["txid"], "vout": coins[0]["vout"]}], [{pq: coins[0]["amount"] - RAW_FEE}])
        assert not watch.signrawtransactionwithwallet(raw)["complete"]
        node.unloadwallet("watch")

    def damaged_records(self, node):
        self.log.info("Damaged post-quantum records (sqlite wallets)")
        node.createwallet(wallet_name="pqdb", descriptors=True)
        w = node.get_wallet_rpc("pqdb")
        addresses = [w.getnewaddress() for _ in range(2)]
        assert all(a.startswith(P2MR_PREFIX) for a in addresses)
        node.unloadwallet("pqdb")
        wallets = os.path.join(node.datadir, self.chain, "wallets")
        source = os.path.join(wallets, "pqdb", "wallet.dat")

        def variant(name, statement, args):
            os.makedirs(os.path.join(wallets, name))
            path = os.path.join(wallets, name, "wallet.dat")
            shutil.copyfile(source, path)
            conn = sqlite3.connect(path)
            assert_equal(conn.execute(statement, args).rowcount, 1)
            conn.commit()
            conn.close()

        def value(key):
            conn = sqlite3.connect(source)
            row = conn.execute("SELECT value FROM main WHERE key = ?", (key,)).fetchone()
            conn.close()
            return bytes(row[0])

        def flipped(key):
            v = bytearray(value(key))
            v[-1] ^= 0x01
            return bytes(v)

        delete = "DELETE FROM main WHERE key = ?"
        update = "UPDATE main SET value = ? WHERE key = ?"
        refused = {
            "no_check": (delete, (db_key("pqcheck"),)),
            "no_secret": (delete, (db_key("pqsecret"),)),
            "no_issued_key": (delete, (db_key("pqkey", 0, 1),)),
            "bad_check": (update, (flipped(db_key("pqcheck")), db_key("pqcheck"))),
            "short_secret": (update, (b"\x1f" + value(db_key("pqsecret"))[1:32], db_key("pqsecret"))),
            "short_key": (update, (b"\x1f" + value(db_key("pqkey", 0, 3))[1:32], db_key("pqkey", 0, 3))),
        }
        for name, (statement, args) in refused.items():
            self.log.info("  %s: the wallet does not load" % name)
            variant(name, statement, args)
            assert_raises_rpc_error(-4, "Wallet corrupted", node.loadwallet, name)
            assert name not in node.listwallets()

        self.log.info("  a wrong secret: the wallet loads, hands out no address and signs nothing")
        variant("bad_secret", update, (flipped(db_key("pqsecret")), db_key("pqsecret")))
        node.loadwallet("bad_secret")
        bad = node.get_wallet_rpc("bad_secret")
        assert bad.getaddressinfo(addresses[0])["ismine"]
        assert_raises_rpc_error(None, "does not match its keys", bad.getnewaddress)
        assert_raises_rpc_error(-4, "does not match its check key", bad.exportpqsecret)
        node.unloadwallet("bad_secret")

        self.log.info("  a damaged key that was not handed out yet is repaired from the secret")
        variant("bad_unissued", update, (flipped(db_key("pqkey", 0, 2)), db_key("pqkey", 0, 2)))
        node.loadwallet("pqdb")
        expected = node.get_wallet_rpc("pqdb").getnewaddress()
        node.loadwallet("bad_unissued")
        assert_equal(node.get_wallet_rpc("bad_unissued").getnewaddress(), expected)


if __name__ == '__main__':
    PQEdgeTest().main()
