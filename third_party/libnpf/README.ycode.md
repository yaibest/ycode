# libnpf in ycode

libnpf 0.9.28 (MIT), vendored from the author's repository at the commit in `UPSTREAM-COMMIT`, for the remote
environments reached directly and through the platform (`docs/design/remote/transport.md`, plan 09 step 2). Pinned to
this version: the platform (`ycode-platform`) speaks its protocol (`docs/protocol/`, `docs/design/` here are that
contract).

What is here: `CMakeLists.txt`, `cmake/`, `include/`, `src/`, `third_party/anliu` (MIT), `third_party/mbedtls`
(Apache-2.0) and its config, `docs/protocol` and `docs/design`, `tests/fuzz` and `tests/unit` (for the fuzz targets and
the cross-language vectors the platform's tests use). Left out: its examples, bindings, API tests, and its own
Monocypher -- ycode's (`third_party/monocypher`, 4.0.3; libnpf had 4.0.2, the same interface) is used, one copy in the
program.

## Patches (`patches/`)

- `0001-embedded-build.patch`: built inside another project (`add_subdirectory`), it defines `npf_target_options`
  itself and turns `NPF_PEERS` on by default, as a top-level build does (the two problems of embedding noted in plan 09
  step 2), and says its version; it uses the parent's `monocypher` target when there is one.

- `0002-sig-via-vpn-at-once.patch`: with a VPN holding the default route libnpf binds its sockets around it; a server
  it then cannot reach at once (loopback, a LAN or Tailscale address, one reachable through the VPN only) made it retry
  the same way for ever, as only a failure *after* connecting flipped `sig_via_vpn`. Failing at once now flips it too
  (found by ycode-platform's end-to-end test on a machine with a VPN; worth sending upstream).

- `tests/CMakeLists.txt` is ycode's own (upstream's builds its API tests, not vendored): only `tests/fuzz`, for
  `tools/fuzz.sh npf` (`tests/fuzz/npf/CMakeLists.txt`: libnpf embedded as ycode does, its tests and sanitizers on, in `build-npf-fuzz`).

## How ycode builds it

`CMakeLists.txt` (root): `YCODE_NPF` (on); `monocypher` an alias of `ycode_monocypher`; `NPF_BUILD_LIB`,
`NPF_BUILD_TESTS`, `NPF_BUILD_EXAMPLES` off; `add_subdirectory(third_party/libnpf EXCLUDE_FROM_ALL)`; `ycode` and
`ycoded` link `npf_common`. Only `src/core/remote/host.c` (the host's helper process) and `src/ui/link_npf.c` (the
window's link) include `npf.h`; libnpf never runs in the core's process.

## Updating

The platform first supports the new version, then a ycode with it ships (docs/design/remote/platform.md). Copy the
same parts, apply the patches again, update `UPSTREAM-COMMIT` and this file.
