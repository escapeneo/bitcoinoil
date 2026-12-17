# Post-quantum upgrade (BTCOIL-PQ-001): test kit

Test material for the P2MR / SLH-DSA upgrade. On regtest the stages are shortened with `-pqheight`, `-pqphaseadelay` and `-pqecoffdelay`, so no long mining is needed.

- [pq-regtest-walkthrough.sh](pq-regtest-walkthrough.sh): crosses all three stages in about 120 blocks, in under a minute.
- [POOL-TEST-GUIDE.md](POOL-TEST-GUIDE.md): for pool operators (YIIMP, merge mining, payouts).
- [NODE-EXPLORER-TEST-GUIDE.md](NODE-EXPLORER-TEST-GUIDE.md): for node, explorer and ElectrumX operators.
- [TESTNET-REHEARSAL.md](TESTNET-REHEARSAL.md): the fixed testnet schedule (1-minute blocks, genesis to switch-off in about 2 h 15 min), rehearsed with real blocks by pools and node operators.

Please report results as comments on https://github.com/escapeneo/bitcoinoil/pull/27.
