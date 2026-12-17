#!/usr/bin/env python3
# Copyright (c) 2026 The BitcoinOil developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""BTCOIL-PQ-001: signrawtransactionwithkey and combinerawtransaction with post-quantum (P2MR) inputs.

A transaction can spend a P2MR coin, signed by the wallet that holds its key, together with a classical coin
whose key is held elsewhere. The raw-transaction RPCs must keep the P2MR witness (the classical signer cannot
rebuild it) and judge completeness by the rules of the next block: after the switch-off a classical input is
never complete, however well it is signed.

Stages on this regtest chain: PQHeight 300, Phase A 305, EC switch-off 312.
Ported from the Pepecoin post-quantum work.
"""
from decimal import Decimal

from test_framework.messages import tx_from_hex
from test_framework.test_framework import BitcoinOilTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error
from test_framework.wallet_util import get_generate_key

PQ_HEIGHT = 300
PHASE_A = 305
EC_OFF = 312
P2MR_PREFIX = "rbtco1z"
SIG_SIZE = 7856


class PQRawSignTest(BitcoinOilTestFramework):
    def add_options(self, parser):
        self.add_wallet_options(parser)

    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 1
        self.extra_args = [[f"-pqheight={PQ_HEIGHT}", f"-pqphaseadelay={PHASE_A - PQ_HEIGHT}",
                            f"-pqecoffdelay={EC_OFF - PQ_HEIGHT}", "-pqkeypool=4", "-fallbackfee=0.0002"]]

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def coin(self, wallet, txid, address):
        tx = self.nodes[0].decoderawtransaction(wallet.gettransaction(txid)["hex"])
        vout = next(o for o in tx["vout"] if o["scriptPubKey"].get("address") == address)
        return {"txid": txid, "vout": vout["n"], "scriptPubKey": vout["scriptPubKey"]["hex"], "amount": vout["value"]}

    def run_test(self):
        node = self.nodes[0]
        w = node.get_wallet_rpc(self.default_wallet_name)
        # Classical (P2PKH) coins whose keys are not in the wallet (they are given to signrawtransactionwithkey).
        classical_keys = [get_generate_key() for _ in range(2)]
        legacy = [k.p2pkh_addr for k in classical_keys]
        keys = [k.privkey for k in classical_keys]
        mining = w.getnewaddress("", "bech32")
        self.generate(node, 1)
        assert_raises_rpc_error(-4, "not available before block", w.getrawchangeaddress, "p2mr")
        self.generatetoaddress(node, PQ_HEIGHT, mining)
        assert w.getrawchangeaddress("p2mr").startswith(P2MR_PREFIX)
        assert w.getrawchangeaddress("bech32").startswith(P2MR_PREFIX)  # every new change address is post-quantum
        p2mr = w.getnewaddress()
        assert p2mr.startswith(P2MR_PREFIX), p2mr
        txid_p2mr = w.sendtoaddress(p2mr, 10)
        txid_l0 = w.sendtoaddress(legacy[0], 10)
        txid_l1 = w.sendtoaddress(legacy[1], 10)
        self.generatetoaddress(node, 1, mining)
        pq_coin = self.coin(w, txid_p2mr, p2mr)
        classical = [self.coin(w, txid_l0, legacy[0]), self.coin(w, txid_l1, legacy[1])]

        self.log.info("A P2MR input signed by the wallet and a classical input signed with signrawtransactionwithkey")
        dest = w.getnewaddress()
        raw = node.createrawtransaction([{"txid": c["txid"], "vout": c["vout"]} for c in (pq_coin, classical[0])], [{dest: Decimal("19.9")}])
        by_wallet = w.signrawtransactionwithwallet(raw)
        assert not by_wallet["complete"]  # the classical input is not the wallet's
        pq_witness = node.decoderawtransaction(by_wallet["hex"])["vin"][0]["txinwitness"]
        assert_equal(len(pq_witness[0]) // 2, SIG_SIZE)
        signed = node.signrawtransactionwithkey(by_wallet["hex"], [keys[0]], [pq_coin, classical[0]])
        assert_equal(node.decoderawtransaction(signed["hex"])["vin"][0].get("txinwitness"), pq_witness)
        assert "errors" not in signed, signed
        assert_equal(signed["complete"], True)

        self.log.info("combinerawtransaction keeps the P2MR witness and merges the classical signature")
        by_key = node.signrawtransactionwithkey(raw, [keys[0]], [pq_coin, classical[0]])
        assert not by_key["complete"]
        assert any("not signed" in e["error"] for e in by_key["errors"]), by_key
        combined = node.combinerawtransaction([by_key["hex"], by_wallet["hex"]])
        assert_equal(node.decoderawtransaction(combined)["vin"][0].get("txinwitness"), pq_witness)
        assert_equal(combined, signed["hex"])
        self.log.info("...and prefers a P2MR witness that verifies over one that does not, in any order")
        bad_tx = tx_from_hex(by_wallet["hex"])
        sig = bytearray(bad_tx.wit.vtxinwit[0].scriptWitness.stack[0])
        sig[0] ^= 1
        bad_tx.wit.vtxinwit[0].scriptWitness.stack[0] = bytes(sig)
        bad = bad_tx.serialize().hex()
        assert_equal(node.combinerawtransaction([bad, by_key["hex"], by_wallet["hex"]]), signed["hex"])
        assert_equal(node.combinerawtransaction([by_key["hex"], bad, by_wallet["hex"]]), signed["hex"])

        self.log.info("A P2MR witness that fails is reported as failing, not as unchecked")
        node.createwallet(wallet_name="other")
        other = node.get_wallet_rpc("other")
        for res in (node.signrawtransactionwithkey(bad, [keys[0]], [pq_coin, classical[0]]),
                    other.signrawtransactionwithwallet(bad, [pq_coin, classical[0]])):
            assert not res["complete"]
            err = next(e["error"] for e in res["errors"] if e["vout"] == pq_coin["vout"] and e["txid"] == pq_coin["txid"])
            assert "not checked" not in err and "not signed" not in err, err

        self.log.info("With an input amount unknown, a P2MR input cannot be checked: said so")
        no_amount = dict(classical[0])
        del no_amount["amount"]
        res = node.signrawtransactionwithkey(by_wallet["hex"], [keys[0]], [pq_coin, no_amount])
        assert not res["complete"]
        assert any("amount of every input must be known" in e["error"] for e in res["errors"]), res

        self.log.info("After activation a classical input keeps the classical signer's message")
        raw_c = node.createrawtransaction([{"txid": classical[1]["txid"], "vout": classical[1]["vout"]}], [{dest: Decimal("9.9")}])
        res = node.signrawtransactionwithkey(raw_c, [keys[0]], [classical[1]])  # not its key
        assert_equal(res["complete"], False)
        assert "possibly missing key" in res["errors"][0]["error"], res
        assert_equal(node.testmempoolaccept([combined])[0]["allowed"], True)
        node.sendrawtransaction(combined)
        self.generatetoaddress(node, 1, w.getnewaddress())

        self.log.info("After the switch-off a classical input is not complete, however well it is signed")
        self.generatetoaddress(node, EC_OFF - 1 - node.getblockcount(), w.getnewaddress())
        raw = node.createrawtransaction([{"txid": classical[1]["txid"], "vout": classical[1]["vout"]}], [{dest: Decimal("9.9")}])
        before = node.signrawtransactionwithkey(raw, [keys[1]], [classical[1]])  # the next block is EC_OFF
        assert_equal(before["complete"], False)
        assert_equal(len(before["errors"]), 1)
        assert_equal(node.testmempoolaccept([before["hex"]])[0]["allowed"], False)
        wrong_key = node.signrawtransactionwithkey(raw, [keys[0]], [classical[1]])
        assert_equal(wrong_key["complete"], False)
        assert "missing key" not in wrong_key["errors"][0]["error"], wrong_key  # it cannot be spent at all
        last = node.getblockhash(EC_OFF - 1)
        node.invalidateblock(last)  # the next block is EC_OFF - 1 again
        assert_equal(node.signrawtransactionwithkey(raw, [keys[1]], [classical[1]])["complete"], True)
        node.reconsiderblock(last)
        assert_equal(node.getblockcount(), EC_OFF - 1)


if __name__ == '__main__':
    PQRawSignTest().main()
