# slhdsa-c (vendored)

FIPS 205 SLH-DSA implementation by the slhdsa-c project (originally by Markku-Juhani O. Saarinen).

- Upstream: https://github.com/slh-dsa/slhdsa-c
- Commit: 2b111e076a3bf0b6041651cf8746acf5ade56cc7 (2025-06-15)
- Licence: Apache-2.0 OR ISC OR MIT (see LICENSE)

Only the files needed for the SHA-2 parameter sets are included (no SHAKE, no pre-hash variants).
BitcoinOil uses SLH-DSA-SHA2-128s only, through `crypto/slhdsa.h`.

Local changes (BitcoinOil), both in `slh_dsa.c`:

- the unused `#include "test/my_dbg.h"` line was removed;
- BTCOIL-PQ-001: `slh_keygen_internal`, `slh_keygen`, `slh_sign_internal` and `slh_sign` wipe their secret key
  context (`slh_var_t`, holding SK.seed and SK.prf) before returning, with `slh_btco_cleanse` (a memset through
  a volatile function pointer plus a compiler barrier, as `support/cleanse.cpp`). Marked "BitcoinOil local
  patch" in the source. Intermediate values in the stack frames of the inner functions (WOTS+ chains, FORS
  leaves) are not wiped.

Cross-checked against OpenSSL 3.6.5: deterministic signatures are byte-identical (see `src/test/slhdsa_tests.cpp`).
