# slhdsa-c (vendored)

FIPS 205 SLH-DSA implementation by the slhdsa-c project (originally by Markku-Juhani O. Saarinen).

- Upstream: https://github.com/slh-dsa/slhdsa-c
- Commit: 2b111e076a3bf0b6041651cf8746acf5ade56cc7 (2025-06-15)
- Licence: Apache-2.0 OR ISC OR MIT (see LICENSE)

Only the files needed for the SHA-2 parameter sets are included (no SHAKE, no pre-hash variants).
BitcoinOil uses SLH-DSA-SHA2-128s only, through `crypto/slhdsa.h`.

Local changes (BitcoinOil), marked "BitcoinOil local patch" in the source:

- `slh_dsa.c`: the unused `#include "test/my_dbg.h"` line was removed;
- `slh_dsa.c`, BTCOIL-PQ-001: `slh_keygen_internal`, `slh_keygen`, `slh_sign_internal` and `slh_sign` wipe their secret key
  context (`slh_var_t`, holding SK.seed and SK.prf) before returning, with `slh_btco_cleanse` (a memset through
  a volatile function pointer plus a compiler barrier, as `support/cleanse.cpp`). Marked "BitcoinOil local
  patch" in the source. Intermediate values in the stack frames of the inner functions (WOTS+ chains, FORS
  leaves) are not wiped.
- `slh_dsa.c`: both verification entry points (`slh_verify`, `slh_verify_internal`) check the signature length
  before reading the signature (the node checks it too, but the C functions must not depend on that);
  `slh_keygen` checks the random generator's result (0 on success) and returns -1 with zeroed keys if it fails.
- `slh_sha2.c`: `sha2_256_prf` (which hashes SK.seed), `sha2_256_tl` and `sha2_256_chain` (whose input may be a
  private FORS or WOTS+ value) wipe their hash contexts and chain state before returning.
- `sha2_api.h`: the byte counts (`len`) of the SHA-256 and SHA-512 contexts are `uint64_t`, also on 32-bit
  platforms (a `size_t` count wraps after 4 GiB there).
- `sha2_256.c`, `sha2_512.c`: `sha2_256_update` and `sha2_512_update` return at once for an empty message
  (`m` may be NULL; `memcpy` from NULL is undefined even for 0 bytes). Output unchanged.
- `slh_sha2.c`: `sha2_256_chain` with `s == 0` copies `x` to `tmp` only if they are different buffers
  (`sha2_256_wots_chain` calls it with `tmp == x`; overlapping `memcpy` is undefined). Output unchanged.
- `slh_sha2.c`, BTCOIL-PQ-001: `sha2_256_prf_msg` and `sha2_512_prf_msg` (HMAC keyed with SK.prf) wipe their
  key pad, inner digest and hash state before returning, with `slh_sha2_btco_cleanse` (same technique). The
  `slh_var_t` wipe does not reach these locals. Output unchanged (ACVP and OpenSSL vectors in the unit tests).
- `plat_local.h`: `#error` if the compiler does not define `__BYTE_ORDER__`, `__ORDER_BIG_ENDIAN__` and
  `__ORDER_LITTLE_ENDIAN__`. An undefined macro is 0 in `#if`, which would select the big-endian path on a
  little-endian target and silently change every hash. MSVC does not define them; `build_msvc` is not a supported
  BitcoinOil build (it compiles neither these C files nor MWEB's `libmw`), Windows releases use MinGW.

Cross-checked against OpenSSL 3.6.5: deterministic signatures are byte-identical (see `src/test/slhdsa_tests.cpp`).
