#!/usr/bin/env python3
# Copyright (c) 2026 The BitcoinOil developers
# Distributed under the MIT software license, see the accompanying
# file COPYING or http://www.opensource.org/licenses/mit-license.php.
"""Test `listdescriptors true` on a descriptor wallet with MWEB descriptors after it is loaded again.

A wallet stores its descriptors in their public form. For mweb(...) that form
holds the scan secret as a WIF key, while the wallet keeps only the master
private key. Before the fix, printing the private form of a reloaded mweb(...)
descriptor looked up the scan secret in the wallet's keys, did not find it, and
`listdescriptors true` failed with "Can't get descriptor string" for plain and
encrypted wallets alike.

The test checks that:
  - `listdescriptors true` works after unloadwallet/loadwallet, plain and encrypted,
    and prints the same descriptors before and after the reload
  - a watch-only MWEB wallet still cannot print private descriptors
  - the private descriptors it prints restore the same wallet (same descriptors, same addresses)
  - a wallet restored from `backupwallet` prints the same descriptors
"""
import os

from test_framework.test_framework import BitcoinOilTestFramework
from test_framework.util import (
    assert_equal,
    assert_raises_rpc_error,
)


def mweb_descs(listing):
    return [d for d in listing['descriptors'] if d['desc'].startswith('mweb(')]


class MWEBListDescriptorsReloadTest(BitcoinOilTestFramework):
    def add_options(self, parser):
        self.add_wallet_options(parser, legacy=False)

    def set_test_params(self):
        self.num_nodes = 1
        self.setup_clean_chain = True
        self.wallet_names = []

    def skip_test_if_missing_module(self):
        self.skip_if_no_wallet()
        self.skip_if_no_sqlite()

    def reload(self, name):
        node = self.nodes[0]
        node.unloadwallet(name)
        node.loadwallet(name)
        return node.get_wallet_rpc(name)

    def run_test(self):
        node = self.nodes[0]

        self.log.info("Plain wallet: listdescriptors true after reload")
        node.createwallet(wallet_name="plain", descriptors=True)
        wallet = node.get_wallet_rpc("plain")
        public_before = wallet.listdescriptors()
        assert len(mweb_descs(public_before)) == 2
        private_before = wallet.listdescriptors(True)
        wallet = self.reload("plain")
        assert_equal(public_before, wallet.listdescriptors())
        private_plain = wallet.listdescriptors(True)
        # The private export does not change when the wallet is loaded again.
        assert_equal(private_before, private_plain)
        assert_equal(len(private_plain['descriptors']), len(public_before['descriptors']))
        assert_equal(len(mweb_descs(private_plain)), 2)

        self.log.info("Encrypted wallet: listdescriptors true after reload")
        node.createwallet(wallet_name="enc", descriptors=True)
        wallet = node.get_wallet_rpc("enc")
        wallet.encryptwallet("pass")
        wallet.walletpassphrase("pass", 600)
        private_before = wallet.listdescriptors(True)
        public_before = wallet.listdescriptors()
        wallet = self.reload("enc")
        assert_equal(public_before, wallet.listdescriptors())
        assert_raises_rpc_error(-13, "Please enter the wallet passphrase with walletpassphrase first.", wallet.listdescriptors, True)
        wallet.walletpassphrase("pass", 600)
        private_enc = wallet.listdescriptors(True)
        assert_equal(len(private_enc['descriptors']), len(public_before['descriptors']))
        assert_equal(len(mweb_descs(private_enc)), 2)
        assert_equal(private_before, private_enc)
        # Reloading again prints the same private descriptors.
        wallet = self.reload("enc")
        wallet.walletpassphrase("pass", 600)
        assert_equal(private_enc, wallet.listdescriptors(True))

        self.log.info("A watch-only MWEB wallet still has no private descriptors to print")
        node.createwallet(wallet_name="watch", disable_private_keys=True, descriptors=True)
        watch = node.get_wallet_rpc("watch")
        result = watch.importdescriptors([{'desc': d['desc'], 'timestamp': d['timestamp']} for d in mweb_descs(public_before)])
        assert all(r['success'] for r in result), result
        assert_raises_rpc_error(-4, "Can't get descriptor string", watch.listdescriptors, True)
        watch = self.reload("watch")
        assert_raises_rpc_error(-4, "Can't get descriptor string", watch.listdescriptors, True)

        self.log.info("The private descriptors restore the same wallet")
        node.createwallet(wallet_name="restored", blank=True, descriptors=True)
        restored = node.get_wallet_rpc("restored")
        requests = []
        for d in private_enc['descriptors']:
            req = {'desc': d['desc'], 'timestamp': d['timestamp'], 'active': d['active']}
            if 'internal' in d:
                req['internal'] = d['internal']
            if 'range' in d:
                req['range'] = d['range']
                req['next_index'] = d['next_index']
            requests.append(req)
        result = restored.importdescriptors(requests)
        assert all(r['success'] for r in result), result
        original_descs = sorted(d['desc'] for d in wallet.listdescriptors()['descriptors'])
        restored_descs = sorted(d['desc'] for d in restored.listdescriptors()['descriptors'])
        assert_equal(original_descs, restored_descs)
        for address_type in ['mweb', 'bech32']:
            assert_equal(wallet.getnewaddress(address_type=address_type), restored.getnewaddress(address_type=address_type))
            assert_equal(wallet.getrawchangeaddress(address_type=address_type), restored.getrawchangeaddress(address_type=address_type))
        restored_private = sorted(d['desc'] for d in restored.listdescriptors(True)['descriptors'])
        assert_equal(sorted(d['desc'] for d in private_enc['descriptors']), restored_private)

        self.log.info("backupwallet / restorewallet keep the descriptors")
        backup = os.path.join(self.options.tmpdir, "enc.bak")
        wallet.backupwallet(backup)
        node.restorewallet("enc_backup", backup)
        from_backup = node.get_wallet_rpc("enc_backup")
        assert_equal(wallet.listdescriptors()['descriptors'], from_backup.listdescriptors()['descriptors'])
        from_backup.walletpassphrase("pass", 600)
        assert_equal(wallet.listdescriptors(True)['descriptors'], from_backup.listdescriptors(True)['descriptors'])


if __name__ == '__main__':
    MWEBListDescriptorsReloadTest().main()
