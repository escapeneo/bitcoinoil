#!/usr/bin/env python3
# Copyright (c) 2026 The BitcoinOil developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""BTCOIL-PQ-001 end to end with the wallet: migrate coins to post-quantum (P2MR) addresses and spend them.

Stages on this regtest chain: PQHeight 110, Phase A 115, EC switch-off 120.
"""
from decimal import Decimal

from test_framework.segwit_addr import encode_segwit_address
from test_framework.test_framework import BitcoinOilTestFramework
from test_framework.util import assert_equal, assert_greater_than, assert_raises_rpc_error

PQ_HEIGHT = 110
PHASE_A = 115
EC_OFF = 120
P2MR_PREFIX = "rbtco1z"


class PQWalletTest(BitcoinOilTestFramework):
    def add_options(self, parser):
        self.add_wallet_options(parser)

    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        args = [f"-pqheight={PQ_HEIGHT}", f"-pqphaseadelay={PHASE_A - PQ_HEIGHT}", f"-pqecoffdelay={EC_OFF - PQ_HEIGHT}",
                "-whitelist=noban@127.0.0.1", "-fallbackfee=0.0002", "-txindex=1"]
        self.extra_args = [args, args]

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def is_p2mr(self, node, txid, vout):
        spk = node.getrawtransaction(txid, True)["vout"][vout]["scriptPubKey"]
        return spk["hex"].startswith("5220") and len(spk["hex"]) == 68

    def run_test(self):
        node, other = self.nodes
        legacy = node.getnewaddress()
        assert not legacy.startswith(P2MR_PREFIX)
        self.generatetoaddress(node, 105, legacy)
        assert_equal(node.getblockcount(), 105)

        self.log.info("Before activation: the wallet refuses to create a P2MR address, and paying one is refused")
        assert_raises_rpc_error(-4, f"not available before block {PQ_HEIGHT}", node.getnewaddress, "", "p2mr")
        assert_equal(node.getwalletinfo()["pq_keys"], False)  # nothing was created
        # Someone else's P2MR address (the wallet cannot create one yet).
        foreign_pq = encode_segwit_address("rbtco", 2, bytes(range(32)))
        assert_raises_rpc_error(-6, "cannot be paid before the post-quantum upgrade activates", node.sendtoaddress, foreign_pq, 1)
        assert_equal(node.getrawmempool(), [])
        self.log.info("The same holds for outputs the wallet adds itself: custom change and sendall")
        raw = node.createrawtransaction([], [{legacy: 1}])
        assert_raises_rpc_error(-4, "cannot be paid before the post-quantum upgrade activates", node.fundrawtransaction, raw, {"changeAddress": foreign_pq})
        assert_raises_rpc_error(-4, "cannot be paid before the post-quantum upgrade activates", node.sendall, [foreign_pq])

        assert "classical" not in node.getbalances()["mine"]  # nothing to report before the upgrade

        self.log.info("At PQHeight new addresses and change are P2MR")
        self.generatetoaddress(node, PQ_HEIGHT - 2 - node.getblockcount(), legacy)
        assert_raises_rpc_error(-4, f"the next block is {PQ_HEIGHT - 1}", node.getnewaddress, "", "p2mr")
        self.generatetoaddress(node, 1, legacy)  # the next block is the first post-quantum one
        pq_early = node.getnewaddress("", "p2mr")
        assert pq_early.startswith(P2MR_PREFIX)
        assert node.getaddressinfo(pq_early)["ismine"]
        assert_equal(other.getwalletinfo()["pq_keys"], False)
        assert_equal(node.getwalletinfo()["pq_keys"], True)  # the downgrade guard is set and reported
        self.log.info("Holding post-quantum keys does not break classical PSBT signing")
        psbt = node.walletcreatefundedpsbt([], [{legacy: 1}])["psbt"]
        assert node.walletprocesspsbt(psbt)["complete"]
        self.log.info("The wallet reports what is still to migrate, and how long is left")
        mine = node.getbalances()["mine"]
        assert_equal(mine["classical"], mine["trusted"] + mine["immature"])
        assert_equal(mine["classical_immature"], mine["immature"])  # newly mined, cannot be moved yet
        assert_equal(mine["frozen"], 0)
        assert_equal(mine["classical_switchoff_height"], EC_OFF)
        assert_equal(mine["classical_blocks_left"], EC_OFF - PQ_HEIGHT)
        pq1 = node.getnewaddress()
        assert pq1.startswith(P2MR_PREFIX)
        assert node.getrawchangeaddress().startswith(P2MR_PREFIX)
        txid = node.sendtoaddress(pq1, 10)
        tx = node.getrawtransaction(txid, True)
        assert_equal(len(tx["vout"]), 2)
        for i in range(2):
            assert self.is_p2mr(node, txid, i)  # the payment and the change
            assert_equal(tx["vout"][i]["scriptPubKey"]["type"], "witness_v2_p2mr")
        self.sync_mempools()
        self.generatetoaddress(node, 1, legacy)  # 110
        assert_equal(node.gettransaction(txid)["confirmations"], 1)

        self.log.info("Spend a P2MR output: raw transaction signed by the wallet")
        utxo = next(u for u in node.listunspent() if u["txid"] == txid and u["amount"] == Decimal("10"))
        assert utxo["spendable"] and utxo["solvable"]
        dest = other.getnewaddress()
        assert dest.startswith(P2MR_PREFIX)
        raw = node.createrawtransaction([{"txid": utxo["txid"], "vout": utxo["vout"]}], [{dest: Decimal("9.99")}])
        self.log.info("A previous output given without its amount cannot be signed for")
        spk = node.getrawtransaction(utxo["txid"], True)["vout"][utxo["vout"]]["scriptPubKey"]["hex"]
        no_amount = node.signrawtransactionwithwallet(raw, [{"txid": utxo["txid"], "vout": utxo["vout"], "scriptPubKey": spk}])
        assert not no_amount["complete"]
        assert "amount of every input" in no_amount["errors"][0]["error"]
        single = node.signrawtransactionwithwallet(raw, [], "SINGLE")
        assert not single["complete"]
        assert "DEFAULT/ALL" in single["errors"][0]["error"]
        signed = node.signrawtransactionwithwallet(raw)
        assert signed["complete"], signed
        decoded = node.decoderawtransaction(signed["hex"])
        assert_equal(len(bytes.fromhex(decoded["vin"][0]["txinwitness"][0])), 7856)  # SLH-DSA-SHA2-128s signature
        spend_txid = node.sendrawtransaction(signed["hex"])
        self.sync_mempools()
        self.generatetoaddress(node, 1, legacy)  # 111
        assert_equal(other.getbalance(), Decimal("9.99"))

        self.log.info("Spend through coin selection: P2MR and legacy inputs in one transaction")
        txid2 = node.sendtoaddress(pq1, 20)
        self.sync_mempools()
        self.log.info("The other wallet spends its P2MR coin with sendtoaddress (fee estimated for the large witness)")
        back = other.sendtoaddress(node.getnewaddress(), Decimal("5"))
        fee = -other.gettransaction(back)["fee"]
        assert_greater_than(fee, Decimal("0.0003"))  # about 2 kvB at 0.0002/kvB
        self.sync_mempools()
        self.generatetoaddress(node, PHASE_A - 1 - node.getblockcount(), legacy)  # 114
        assert_equal(other.gettransaction(back)["confirmations"] > 0, True)

        self.log.info("Phase A: every new output must be P2MR, including the coinbase")
        assert_raises_rpc_error(-6, "can only be sent to post-quantum", node.sendtoaddress, legacy, 1)
        assert_raises_rpc_error(-1, "pq-output-not-p2mr", node.rpc.generatetoaddress, 1, legacy)
        mining_addr = node.getnewaddress()
        self.generatetoaddress(node, 1, mining_addr)  # 115
        self.log.info("getauxblock pays the coinbase to a wallet P2MR address, so merge mining keeps working")
        aux = node.getauxblock()
        assert_equal(aux["chainid"], 0x0B0C)
        assert "hash" in aux
        self.log.info("Legacy coins can still be moved into P2MR (the migration)")
        migrate = node.sendtoaddress(node.getnewaddress(), 30)
        self.sync_mempools()
        self.generatetoaddress(node, 1, mining_addr)
        assert_equal(node.gettransaction(migrate)["confirmations"], 1)

        self.log.info("Wallet encryption: locked wallets cannot sign P2MR inputs, unlocked ones can")
        node.encryptwallet("pass")
        utxo = next(u for u in node.listunspent() if self.is_p2mr(node, u["txid"], u["vout"]) and u["amount"] >= 1)
        raw = node.createrawtransaction([{"txid": utxo["txid"], "vout": utxo["vout"]}], [{pq1: utxo["amount"] - Decimal("0.01")}])
        assert_raises_rpc_error(-13, "Please enter the wallet passphrase", node.signrawtransactionwithwallet, raw)
        node.walletpassphrase("pass", 600)
        signed = node.signrawtransactionwithwallet(raw)
        assert signed["complete"], signed
        node.sendrawtransaction(signed["hex"])
        self.sync_mempools()

        self.log.info("Restart: keys, addresses and balances survive, also while locked")
        balance_before = node.getbalance()
        self.restart_node(0)
        self.connect_nodes(0, 1)
        assert node.getaddressinfo(pq1)["ismine"]
        assert node.getaddressinfo(pq_early)["ismine"]
        assert_equal(node.getbalance(), balance_before)
        assert node.getnewaddress().startswith(P2MR_PREFIX)  # from the stored lookahead, wallet locked
        node.walletpassphrase("pass", 600)

        self.log.info("A backup made now restores the post-quantum keys: same addresses, same balance")
        backup = self.nodes[1].datadir + "/pq-backup.dat" if isinstance(self.nodes[1].datadir, str) else str(self.nodes[1].datadir / "pq-backup.dat")
        node.backupwallet(backup)
        other.restorewallet("restored", backup)
        restored = other.get_wallet_rpc("restored")
        assert_equal(restored.getwalletinfo()["pq_keys"], True)
        assert restored.getaddressinfo(pq1)["ismine"]
        assert restored.getaddressinfo(pq_early)["ismine"]
        assert_equal(restored.getbalance(), node.getbalance())
        other.unloadwallet("restored")
        other = other.get_wallet_rpc(self.default_wallet_name)

        self.log.info("EC switch-off: legacy coins are frozen, P2MR coins keep working")
        self.generatetoaddress(node, EC_OFF - 1 - node.getblockcount(), mining_addr)  # 119
        legacy_utxos = [u for u in node.listunspent() if not self.is_p2mr(node, u["txid"], u["vout"])]
        assert_greater_than(len(legacy_utxos), 0)
        assert all(not u["spendable"] for u in legacy_utxos)
        u = legacy_utxos[0]
        raw = node.createrawtransaction([{"txid": u["txid"], "vout": u["vout"]}], [{pq1: u["amount"] - Decimal("0.01")}])
        frozen = node.signrawtransactionwithwallet(raw)
        assert_equal(frozen["complete"], False)  # the signature is there, but the coin cannot be spent
        assert_equal(len(frozen["errors"]), 1)
        assert_equal(frozen["errors"][0]["vout"], u["vout"])
        assert f"This coin is frozen: classical (ECDSA/Schnorr) outputs cannot be spent from block {EC_OFF}" in frozen["errors"][0]["error"]
        assert_raises_rpc_error(-26, "secp256k1 signatures are disabled", node.sendrawtransaction, frozen["hex"])
        self.log.info("A transaction mixing a P2MR input and a frozen one is incomplete; the error names the frozen input")
        pq_u = [x for x in node.listunspent() if x["spendable"]][0]
        raw = node.createrawtransaction([{"txid": pq_u["txid"], "vout": pq_u["vout"]}, {"txid": u["txid"], "vout": u["vout"]}],
                                        [{pq1: pq_u["amount"] + u["amount"] - Decimal("0.1")}])
        mixed = node.signrawtransactionwithwallet(raw)
        assert_equal(mixed["complete"], False)
        assert_equal([e["txid"] for e in mixed["errors"]], [u["txid"]])
        final = node.sendtoaddress(other.getnewaddress(), 3)  # coin selection uses P2MR coins only
        for vin in node.getrawtransaction(final, True)["vin"]:
            assert self.is_p2mr(node, vin["txid"], vin["vout"])
        self.sync_mempools()
        self.generatetoaddress(node, 2, mining_addr)  # 120, 121
        assert_equal(node.gettransaction(final)["confirmations"], 2)
        self.log.info("Frozen coins are reported on their own and are in no other balance")
        mine = node.getbalances()["mine"]
        assert_greater_than(mine["frozen"], 0)
        assert_equal(mine["classical"], 0)
        assert_equal(mine["classical_immature"], 0)
        assert_equal(mine["classical_blocks_left"], 0)
        spendable = [u for u in node.listunspent() if u["spendable"]]
        assert all(self.is_p2mr(node, u["txid"], u["vout"]) for u in spendable)
        assert_equal(mine["trusted"], sum(u["amount"] for u in spendable))
        assert_equal(node.getbalance(), mine["trusted"])
        frozen_utxos = [u for u in node.listunspent() if not u["spendable"]]
        # The regtest schedule is too short for the last classical coinbases to mature: frozen also holds those.
        assert_greater_than(mine["frozen"] + Decimal("0.00000001"), sum(u["amount"] for u in frozen_utxos))
        assert_raises_rpc_error(-6, "frozen by the post-quantum upgrade", node.sendtoaddress, pq1, mine["trusted"] + 1)
        assert_equal(other.getblockcount(), 121)


if __name__ == '__main__':
    PQWalletTest().main()
