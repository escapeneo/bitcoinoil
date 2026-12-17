#!/usr/bin/env python3
# Copyright (c) 2026 The BitcoinOil developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""BTCOIL-PQ-001: PSBT with post-quantum (P2MR) inputs: one wallet, mixed with classical inputs, and two wallets.

Ported from the Shibacoin post-quantum work.
"""
from decimal import Decimal

from test_framework.test_framework import BitcoinOilTestFramework
from test_framework.util import assert_equal

PQ_HEIGHT = 110
P2MR_PREFIX = "rbtco1z"
SLHDSA_SIG_SIZE = 7856
FEE = Decimal("0.01")


class PQPSBTTest(BitcoinOilTestFramework):
    def add_options(self, parser):
        self.add_wallet_options(parser)

    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        args = [f"-pqheight={PQ_HEIGHT}", "-pqphaseadelay=1000", "-pqecoffdelay=2000",
                "-whitelist=noban@127.0.0.1", "-fallbackfee=0.0002", "-txindex=1"]
        self.extra_args = [args, args]

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def p2mr_utxo(self, node, txid):
        return next(u for u in node.listunspent() if u["txid"] == txid and u["amount"] == 10 and u["address"].startswith(P2MR_PREFIX))

    def finalize_and_send(self, node, psbt, pq_inputs):
        final = node.finalizepsbt(psbt)
        assert final["complete"], final
        decoded = node.decoderawtransaction(final["hex"])
        for i in pq_inputs:
            assert_equal(len(bytes.fromhex(decoded["vin"][i]["txinwitness"][0])), SLHDSA_SIG_SIZE)
        txid = node.sendrawtransaction(final["hex"])
        self.sync_mempools()
        self.generatetoaddress(node, 1, self.legacy)
        assert_equal(node.getrawtransaction(txid, True)["confirmations"], 1)
        return txid

    def run_test(self):
        node, other = self.nodes
        self.legacy = node.getnewaddress()
        self.generatetoaddress(node, PQ_HEIGHT - 1, self.legacy)
        legacy_utxo = node.listunspent()[0]
        # Keep it out of coin selection, so the funding payments below cannot spend it.
        assert node.lockunspent(False, [{"txid": legacy_utxo["txid"], "vout": legacy_utxo["vout"]}])
        pq = node.getnewaddress()
        assert pq.startswith(P2MR_PREFIX)
        funding = [node.sendtoaddress(pq, 10) for _ in range(4)]
        other_pq = other.getnewaddress()
        node.sendtoaddress(other_pq, 10)
        self.sync_mempools()
        self.generatetoaddress(node, 1, self.legacy)

        self.log.info("The wallet funds, signs and finalizes a PSBT that spends a P2MR coin")
        u = self.p2mr_utxo(node, funding[0])
        psbt = node.walletcreatefundedpsbt([{"txid": u["txid"], "vout": u["vout"]}], [{other_pq: 3}], 0, {"add_inputs": False})["psbt"]
        assert not node.finalizepsbt(psbt)["complete"]
        processed = node.walletprocesspsbt(psbt)
        assert processed["complete"], processed
        assert_equal(node.walletprocesspsbt(processed["psbt"])["psbt"], processed["psbt"])  # signing twice changes nothing
        self.finalize_and_send(node, processed["psbt"], [0])

        self.log.info("Signing can be declined, and only SIGHASH DEFAULT/ALL exists for a post-quantum input")
        u = self.p2mr_utxo(node, funding[1])
        psbt = node.createpsbt([{"txid": u["txid"], "vout": u["vout"]}], [{pq: Decimal("10") - FEE}])
        assert not node.walletprocesspsbt(psbt, False)["complete"]
        assert not node.walletprocesspsbt(psbt, True, "SINGLE")["complete"]
        processed = node.walletprocesspsbt(psbt)
        assert processed["complete"]
        self.finalize_and_send(node, processed["psbt"], [0])

        self.log.info("A classical and a post-quantum input in one PSBT")
        u = self.p2mr_utxo(node, funding[2])
        psbt = node.createpsbt([{"txid": legacy_utxo["txid"], "vout": legacy_utxo["vout"]}, {"txid": u["txid"], "vout": u["vout"]}],
                               [{pq: legacy_utxo["amount"] + Decimal("10") - FEE}])
        processed = node.walletprocesspsbt(psbt)
        assert processed["complete"], processed
        self.finalize_and_send(node, processed["psbt"], [1])

        self.log.info("Two wallets, one P2MR input each")
        u = self.p2mr_utxo(node, funding[3])
        # A coin of the other wallet that this wallet has never seen: the other wallet pays itself.
        hop = other.sendtoaddress(other.getnewaddress(), 5)
        self.sync_mempools()
        self.generatetoaddress(node, 1, self.legacy)
        o = next(x for x in other.listunspent() if x["txid"] == hop and x["amount"] == 5)
        psbt = node.createpsbt([{"txid": u["txid"], "vout": u["vout"]}, {"txid": o["txid"], "vout": o["vout"]}], [{pq: Decimal("15") - 2 * FEE}])
        self.log.info("Without the other wallet's previous output nothing can be signed")
        blind = node.walletprocesspsbt(psbt)
        assert not blind["complete"]
        assert "final_scriptwitness" not in node.decodepsbt(blind["psbt"])["inputs"][0]
        self.log.info("utxoupdatepsbt adds it; then each wallet signs its own input")
        updated = node.utxoupdatepsbt(psbt)
        first = node.walletprocesspsbt(updated)
        assert not first["complete"]
        assert "final_scriptwitness" in node.decodepsbt(first["psbt"])["inputs"][0]
        second = other.walletprocesspsbt(updated)
        assert not second["complete"]
        assert "final_scriptwitness" in node.decodepsbt(second["psbt"])["inputs"][1]
        combined = node.combinepsbt([first["psbt"], second["psbt"]])
        self.finalize_and_send(node, combined, [0, 1])

        self.log.info("A locked wallet leaves the P2MR input unsigned")
        coin = next(x for x in node.listunspent() if x["address"].startswith(P2MR_PREFIX))
        psbt = node.createpsbt([{"txid": coin["txid"], "vout": coin["vout"]}], [{pq: coin["amount"] - FEE}])
        node.encryptwallet("pass")
        try:
            assert not node.walletprocesspsbt(psbt)["complete"]
        except Exception as e:
            assert "passphrase" in str(e), e
        node.walletpassphrase("pass", 600)
        processed = node.walletprocesspsbt(psbt)
        assert processed["complete"]
        self.finalize_and_send(node, processed["psbt"], [0])


if __name__ == '__main__':
    PQPSBTTest().main()
