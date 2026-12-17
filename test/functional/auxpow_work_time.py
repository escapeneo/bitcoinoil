#!/usr/bin/env python3
# Copyright (c) 2026 The BitcoinOil Core developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Merge-mining work is renewed after 20 minutes, even with an empty mempool.

On mainnet, pools mined hours-old work because nothing changed in the mempool.
The block then carried the time at which the work was first created, and ASERT
lowered the difficulty one block late. Work must not change more often than
needed: YIIMP submits the newest hash with a proof for an older one.

Where the ASERT half-life is shorter than 20 minutes (testnet: 2 minutes), work is
renewed after one half-life, but not more often than the block interval. Older
work can still be submitted while the tip does not change."""
import os
import sys

from test_framework.test_framework import BitcoinOilTestFramework
from test_framework.util import assert_equal, assert_raises_rpc_error

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..', '..', 'contrib', 'auxpow'))
from activation_regtest import solve_aux  # noqa: E402

ACTIVATION = 432
SHORT_HALF_LIFE = 600  # above regtest's 6-minute block interval, below 20 minutes


class AuxpowWorkTimeTest(BitcoinOilTestFramework):
    def add_options(self, parser):
        self.add_wallet_options(parser)

    def set_test_params(self):
        self.setup_clean_chain = True
        self.num_nodes = 2
        # MWEB activates at the ASERT height as well. The second node is a chain of its own with a short half-life.
        self.extra_args = [[f'-asertheight={ACTIVATION}'],
                           [f'-asertheight={ACTIVATION}', f'-aserthalflife={SHORT_HALF_LIFE}']]

    def setup_network(self):
        self.setup_nodes()  # not connected: the two nodes have different difficulty rules

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()

    def submit(self, work, node=None):
        node = node or self.nodes[0]
        proof = solve_aux(work['hash'], int.from_bytes(bytes.fromhex(work['_target']), 'little'))
        assert_equal(node.submitauxblock(work['hash'], proof), True)
        return node.getblockheader(work['hash'])['time']

    def run_test(self):
        node = self.nodes[0]
        addr, addr2 = node.getnewaddress(), node.getnewaddress()
        self.generate(node, ACTIVATION + 2, sync_fun=self.no_op)
        now = node.getblockheader(node.getbestblockhash())['time'] + 100
        node.setmocktime(now)

        self.log.info("Work stays the same for 20 minutes, then is renewed without any mempool change")
        work = node.createauxblock(addr)
        node.setmocktime(now + 30)
        other = node.createauxblock(addr2)  # the age counts for each script
        for wait in (30, 600, 1200):
            node.setmocktime(now + wait)
            assert_equal(node.createauxblock(addr)['hash'], work['hash'])
            assert_equal(node.createauxblock(addr2)['hash'], other['hash'])
        now += 1201
        node.setmocktime(now)
        new = node.createauxblock(addr)
        assert new['hash'] != work['hash']
        assert_equal(new['bits'], work['bits'])
        assert_equal(node.createauxblock(addr)['hash'], new['hash'])
        assert_equal(node.createauxblock(addr2)['hash'], other['hash'])
        node.setmocktime(now + 30)
        assert node.createauxblock(addr2)['hash'] != other['hash']
        assert_equal(node.createauxblock(addr)['hash'], new['hash'])

        self.log.info("New transactions do not renew it earlier, and are included at the next renewal")
        txid = node.sendtoaddress(node.getnewaddress(), 1)
        for wait in (61, 600, 1200):
            node.setmocktime(now + wait)
            assert_equal(node.createauxblock(addr)['hash'], new['hash'])
        now += 1201
        node.setmocktime(now)
        renewed = node.createauxblock(addr)['hash']
        assert renewed != new['hash']
        assert_equal(node.createauxblock(addr)['hash'], renewed)

        self.log.info("The same holds for getauxblock")
        g1 = node.getauxblock()['hash']
        node.setmocktime(now + 600)
        assert_equal(node.getauxblock()['hash'], g1)
        now += 1201
        node.setmocktime(now)
        assert node.getauxblock()['hash'] != g1

        self.log.info("A block found after a long wait carries a recent time")
        now += 4000
        node.setmocktime(now)
        assert_equal(self.submit(node.createauxblock(addr)), now)
        assert txid in node.getblock(node.getbestblockhash())['tx']

        self.log.info("Older work can be submitted while the tip does not change")
        work = node.createauxblock(addr)
        node.setmocktime(now + 1300)
        assert node.createauxblock(addr)['hash'] != work['hash']
        node.setmocktime(now + 5000)
        new = node.createauxblock(addr)
        assert_equal(new['bits'], work['bits'])  # ASERT bits depend on the tip only
        assert_equal(self.submit(work), now)
        assert 'mweb' in node.getblock(work['hash'], 2)

        self.log.info("Work for the old tip is dropped")
        node.createauxblock(addr)
        assert_raises_rpc_error(-8, "block hash unknown", node.submitauxblock, new['hash'], '00')

        self.test_short_half_life()

    def test_short_half_life(self):
        node = self.nodes[1]
        addr, addr2 = node.getnewaddress(), node.getnewaddress()

        self.log.info("Short half-life, before ASERT: still 20 minutes")
        self.generate(node, 10, sync_fun=self.no_op)
        now = node.getblockheader(node.getbestblockhash())['time'] + 100
        node.setmocktime(now)
        work = node.createauxblock(addr)
        node.setmocktime(now + 1200)
        assert_equal(node.createauxblock(addr)['hash'], work['hash'])
        node.setmocktime(now + 1201)
        assert node.createauxblock(addr)['hash'] != work['hash']
        node.setmocktime(0)

        self.log.info("Short half-life, with ASERT: work is renewed after one half-life")
        self.generate(node, ACTIVATION + 2 - node.getblockcount(), sync_fun=self.no_op)
        now = node.getblockheader(node.getbestblockhash())['time'] + 100
        node.setmocktime(now)
        work = node.createauxblock(addr)
        node.setmocktime(now + 30)
        other = node.createauxblock(addr2)
        g1 = node.getauxblock()['hash']
        for wait in (30, 361, SHORT_HALF_LIFE):
            node.setmocktime(now + wait)
            assert_equal(node.createauxblock(addr)['hash'], work['hash'])
            assert_equal(node.createauxblock(addr2)['hash'], other['hash'])
        node.setmocktime(now + SHORT_HALF_LIFE + 1)
        new = node.createauxblock(addr)
        assert new['hash'] != work['hash']
        assert_equal(new['bits'], work['bits'])
        assert_equal(new['previousblockhash'], work['previousblockhash'])
        assert_equal(node.createauxblock(addr2)['hash'], other['hash'])  # 30 s younger
        node.setmocktime(now + SHORT_HALF_LIFE + 31)
        assert node.createauxblock(addr2)['hash'] != other['hash']
        assert node.getauxblock()['hash'] != g1
        assert_equal(node.createauxblock(addr)['hash'], new['hash'])

        self.log.info("Short half-life: every piece of older work can be submitted until the tip changes")
        now += 10 * SHORT_HALF_LIFE
        node.setmocktime(now)
        newest = node.createauxblock(addr)
        assert newest['hash'] not in (work['hash'], new['hash'])
        tip = node.getbestblockhash()
        # A proof for the oldest hash, as a stratum server whose parent job is not rebuilt yet submits it.
        assert_equal(self.submit(work, node), now - 10 * SHORT_HALF_LIFE)
        assert_equal(node.getbestblockhash(), work['hash'])
        assert_equal(node.getblockheader(work['hash'])['previousblockhash'], tip)

        self.log.info("Short half-life: a block found after a long wait carries a recent time")
        now += 5000
        node.setmocktime(now)
        fresh = node.createauxblock(addr)
        assert_equal(self.submit(fresh, node), now)
        node.createauxblock(addr)
        assert_raises_rpc_error(-8, "block hash unknown", node.submitauxblock, newest['hash'], '00')


if __name__ == '__main__':
    AuxpowWorkTimeTest().main()
