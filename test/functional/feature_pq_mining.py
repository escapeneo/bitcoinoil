#!/usr/bin/env python3
# Copyright (c) 2026 The BitcoinOil developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""BTCOIL-PQ-001: mining RPCs across the post-quantum stages.

- createauxblock refuses a P2MR payout address below PQHeight and a classical one from Phase A, judged by the
  height of the block it builds.
- getblocktemplate reports the stage heights and whether the coinbase must be P2MR (from Phase A).
- getauxblock pays the type of address the block being built needs. A locked wallet that could not pay new
  post-quantum addresses is warned before PQHeight, pays a classical address of its own from PQHeight until
  Phase A (the classical fallback), and is told what to do when it fails from Phase A.
- createauxblock and getauxblock blocks include witness (P2MR) spends: after the switch-off nothing else confirms.

Stages on this regtest chain: PQHeight 120, Phase A 125, EC switch-off 140.
"""
import os
import sys

from test_framework.segwit_addr import encode_segwit_address
from test_framework.test_framework import BitcoinOilTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'contrib', 'auxpow'))
from activation_regtest import solve_aux  # noqa: E402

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
        self.test_getblocktemplate()
        self.test_getauxblock()
        self.test_auxpow_blocks_include_witness_spends()
        self.test_getauxblock_locked_wallet_runs_low()

    def test_getblocktemplate(self):
        node = self.nodes[0]
        self.log.info("getblocktemplate reports the stages; the coinbase must be P2MR from Phase A")
        assert_equal(node.getblockcount(), PHASE_A - 1)
        tmpl = node.getblocktemplate({"rules": ["mweb", "segwit"]})
        assert_equal(tmpl["height"], PHASE_A)
        assert_equal(tmpl["pq_coinbase_must_be_p2mr"], True)
        assert_equal(tmpl["pq_p2mr_active"], True)
        assert_equal((tmpl["pq_height"], tmpl["pq_phase_a_height"], tmpl["pq_ec_off_height"]), (PQ_HEIGHT, PHASE_A, EC_OFF))
        block = node.getbestblockhash()
        node.invalidateblock(block)
        tmpl = node.getblocktemplate({"rules": ["mweb", "segwit"]})
        assert_equal(tmpl["height"], PHASE_A - 1)
        assert_equal(tmpl["pq_coinbase_must_be_p2mr"], False)
        node.reconsiderblock(block)
        assert_equal(node.getblockcount(), PHASE_A - 1)

    def test_createauxblock(self):
        node = self.nodes[0]
        self.log.info("createauxblock below PQHeight: P2MR payout refused, classical accepted")
        self.mine_to(PQ_HEIGHT - 2, self.legacy)  # the template is for block PQ_HEIGHT - 1
        assert_raises_rpc_error(-5, "below the post-quantum activation height", node.createauxblock, self.p2mr)
        assert_equal(node.createauxblock(self.legacy)["height"], PQ_HEIGHT - 1)
        tmpl = node.getblocktemplate({"rules": ["mweb", "segwit"]})
        assert_equal((tmpl["height"], tmpl["pq_p2mr_active"]), (PQ_HEIGHT - 1, False))

        self.log.info("createauxblock from PQHeight up to Phase A: both accepted")
        self.mine_to(PQ_HEIGHT - 1, self.legacy)
        assert_equal(node.createauxblock(self.p2mr)["height"], PQ_HEIGHT)
        assert_equal(node.createauxblock(self.legacy)["height"], PQ_HEIGHT)
        tmpl = node.getblocktemplate({"rules": ["mweb", "segwit"]})
        assert_equal((tmpl["height"], tmpl["pq_p2mr_active"]), (PQ_HEIGHT, True))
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

    def mine_getauxblock(self, wallet):
        """Merge-mine one block through getauxblock; return the scriptPubKey type of its coinbase payout."""
        node = self.nodes[0]
        work = wallet.getauxblock()
        proof = solve_aux(work["hash"], int.from_bytes(bytes.fromhex(work["_target"]), "little"))
        assert_equal(wallet.getauxblock(work["hash"], proof), True)
        assert_equal(node.getbestblockhash(), work["hash"])
        return node.getblock(work["hash"], 2)["tx"][0]["vout"][0]["scriptPubKey"]["type"]

    def test_getauxblock(self):
        node = self.nodes[0]
        self.log.info("getauxblock before PQHeight: a locked wallet without post-quantum keys is warned")
        tip = node.getblockcount()
        old_111 = node.getblockhash(111)
        node.invalidateblock(old_111)
        assert_equal(node.getblockcount(), 110)
        node.createwallet(wallet_name="pool", passphrase="pass")
        pool = node.get_wallet_rpc("pool")
        with node.assert_debug_log(["getauxblock: From block 120", "no post-quantum keys yet"]):
            work = pool.getauxblock()
        assert_equal(work["height"], 111)
        assert "unlock" in work["warning"].lower() and "keypoolrefill" in work["warning"], work
        assert "createauxblock" in work["warning"]
        assert f"Until block {PHASE_A} (Phase A) it then pays a classical address" in work["warning"], work
        assert "getauxblock fails unless the wallet has post-quantum keys" in work["warning"], work
        assert_equal(self.mine_getauxblock(pool), "witness_v0_keyhash")

        self.log.info("keypoolrefill creates the post-quantum keys ahead of the upgrade; the warning goes away")
        assert_raises_rpc_error(-13, "walletpassphrase", pool.keypoolrefill)
        pool.walletpassphrase("pass", 600)
        pool.keypoolrefill()
        assert_equal(pool.getwalletinfo()["pq_keys"], True)
        pool.walletlock()
        assert "warning" not in pool.getauxblock()
        assert_raises_rpc_error(-4, "not available before block", pool.getnewaddress, "", "p2mr")  # keys, no address

        node.createwallet(wallet_name="pool2", passphrase="pass")
        pool2 = node.get_wallet_rpc("pool2")
        self.mine_to(PQ_HEIGHT - 1, self.legacy)

        self.log.info("The prepared locked wallet pays the first post-quantum block to a new P2MR address")
        assert "warning" not in pool.getauxblock()
        assert_equal(self.mine_getauxblock(pool), "witness_v2_p2mr")
        assert_equal(self.mine_getauxblock(pool), "witness_v2_p2mr")

        self.log.info("A payout address counts as paid only when a block pays it, also when submitted with submitauxblock")
        def solve(work):
            return solve_aux(work["hash"], int.from_bytes(bytes.fromhex(work["_target"]), "little"))
        def payout_address():
            return node.getblock(node.getbestblockhash(), 2)["tx"][0]["vout"][0]["scriptPubKey"]["address"]
        pool.getauxblock()
        keys_left = pool.getwalletinfo()["pq_keypoolsize"]
        other = node.createauxblock(self.p2mr)
        assert_equal(pool.getauxblock(other["hash"], solve(other)), True)  # an unrelated block
        work = pool.getauxblock()  # a template on the new tip, paying the same (unpaid) address
        assert_equal(pool.getwalletinfo()["pq_keypoolsize"], keys_left)
        assert_equal(node.submitauxblock(work["hash"], solve(work)), True)
        paid = payout_address()
        assert pool.getaddressinfo(paid)["ismine"]
        assert_equal(self.mine_getauxblock(pool), "witness_v2_p2mr")
        assert payout_address() != paid  # the next block pays a new address
        assert pool.getaddressinfo(payout_address())["ismine"]
        assert_equal(pool.getwalletinfo()["pq_keypoolsize"], keys_left - 1)

        self.log.info("After a reorg below PQHeight the payout is classical again")
        node.invalidateblock(node.getblockhash(PQ_HEIGHT - 1))  # the next block is below PQHeight again
        assert_equal(self.mine_getauxblock(pool), "witness_v0_keyhash")

        self.log.info("An unencrypted wallet without post-quantum keys gets them from getauxblock at PQHeight and pays P2MR")
        node.createwallet(wallet_name="pool_plain")
        plain = node.get_wallet_rpc("pool_plain")
        assert_equal(plain.getwalletinfo()["pq_keys"], False)
        assert_equal(node.getblockcount(), PQ_HEIGHT - 1)
        with node.assert_debug_log(["Created post-quantum (P2MR) keys"], unexpected_msgs=["pays a classical address of this wallet"]):
            work = plain.getauxblock()
        self.log.info("...and the job of the call that created them says to back the wallet up; later jobs do not")
        assert "created the post-quantum (P2MR) keys of this wallet" in work["warning"], work
        assert "backupwallet" in work["warning"] and "exportpqsecret" in work["warning"], work
        assert "warning" not in plain.getauxblock()
        assert "backupwallet" in plain.getwalletinfo()["pq_backup_warning"]
        assert_equal(self.mine_getauxblock(plain), "witness_v2_p2mr")
        assert_equal(plain.getwalletinfo()["pq_keys"], True)
        assert plain.getaddressinfo(payout_address())["ismine"]
        node.invalidateblock(node.getbestblockhash())  # back below PQHeight for the locked wallet below
        assert_equal(node.getblockcount(), PQ_HEIGHT - 1)

        self.log.info("From PQHeight until Phase A a locked wallet without post-quantum keys pays classical keys")
        assert_equal(node.getblockcount(), PQ_HEIGHT - 1)
        assert_equal(pool2.getwalletinfo()["pq_keys"], False)
        payouts = set()
        with node.assert_debug_log(["pays a classical address of this wallet", f"From block {PHASE_A} (Phase A)"]):
            while node.getblockcount() < PHASE_A - 1:
                work = pool2.getauxblock()
                assert "Phase A" in work["warning"], work
                assert_equal(self.mine_getauxblock(pool2), "witness_v0_keyhash")
                payouts.add(node.getblock(node.getbestblockhash(), 2)["tx"][0]["vout"][0]["scriptPubKey"]["address"])
        assert_equal(len(payouts), PHASE_A - PQ_HEIGHT)  # a new key for each block found, as before PQHeight
        for address in payouts:
            assert pool2.getaddressinfo(address)["ismine"]
        self.log.info("From Phase A it fails with what to do")
        assert_raises_rpc_error(-12, "Phase A", pool2.getauxblock)
        assert_raises_rpc_error(-12, "Unlock the wallet (walletpassphrase) and run keypoolrefill", pool2.getauxblock)
        assert_raises_rpc_error(-12, "createauxblock and a fixed P2MR address", pool2.getauxblock)

        self.log.info("Back to the longer chain")
        node.invalidateblock(node.getblockhash(PQ_HEIGHT))  # this branch becomes shorter than the old one
        node.reconsiderblock(old_111)
        assert_equal(node.getblockcount(), tip)

    def test_auxpow_blocks_include_witness_spends(self):
        self.log.info("Merge-mined blocks include P2MR spends (after the switch-off nothing else can confirm)")
        node = self.nodes[0]
        w = node.get_wallet_rpc(self.default_wallet_name)
        pq = w.getnewaddress()
        w.sendtoaddress(pq, 10)
        self.mine_to(EC_OFF, pq)  # the next block is past the switch-off
        spend = w.sendtoaddress(self.p2mr, 1)
        assert_equal(node.getrawmempool(), [spend])
        work = node.createauxblock(self.p2mr)
        proof = solve_aux(work["hash"], int.from_bytes(bytes.fromhex(work["_target"]), "little"))
        assert_equal(node.submitauxblock(work["hash"], proof), True)
        assert_equal(w.gettransaction(spend)["confirmations"], 1)
        spend = w.sendtoaddress(self.p2mr, 1)
        assert_equal(self.mine_getauxblock(node.get_wallet_rpc("pool")), "witness_v2_p2mr")
        assert_equal(w.gettransaction(spend)["confirmations"], 1)
        assert_equal(node.getrawmempool(), [])

    def test_getauxblock_locked_wallet_runs_low(self):
        self.log.info("From Phase A a locked wallet is warned before its post-quantum addresses run out")
        node = self.nodes[0]
        self.restart_node(0, extra_args=self.extra_args[0] + ["-pqkeypool=12"])
        assert node.getblockcount() >= PHASE_A
        # Created with a passphrase past PQHeight: 12 post-quantum addresses derived ahead, then locked.
        node.createwallet(wallet_name="pool_low", passphrase="pass")
        low = node.get_wallet_rpc("pool_low")
        assert_equal(low.getwalletinfo()["pq_keypoolsize"], 24)  # receive and change
        for _ in range(2):  # 11, then 10 addresses left: no warning yet
            assert "warning" not in low.getauxblock()
            assert_equal(self.mine_getauxblock(low), "witness_v2_p2mr")
        with node.assert_debug_log(["only 9 post-quantum addresses derived ahead", "this node mines no block"]):
            work = low.getauxblock()
        assert "only 9 post-quantum addresses derived ahead" in work["warning"], work
        assert "when none is left getauxblock fails" in work["warning"], work
        assert "keypoolrefill" in work["warning"] and "createauxblock" in work["warning"], work
        assert "classical address" not in work["warning"], work  # no fallback from Phase A
        for _ in range(10):  # the 3rd to the 12th address
            assert "warning" in low.getauxblock()
            assert_equal(self.mine_getauxblock(low), "witness_v2_p2mr")
        self.log.info("...then getauxblock fails until the wallet is unlocked, which derives more")
        assert_raises_rpc_error(-12, "no post-quantum addresses left", low.getauxblock)
        low.walletpassphrase("pass", 600)
        low.walletlock()
        assert "warning" not in low.getauxblock()
        assert_equal(self.mine_getauxblock(low), "witness_v2_p2mr")


if __name__ == '__main__':
    PQMiningTest().main()
