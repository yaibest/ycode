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

- `0003-udp-relay-unreliable-to-ws.patch`: a UDP relay that answers its binds but loses the session's data (a proxy or
  a VPN passing a little UDP, an ISP dropping much of it) was never found DEAD, its binds kept bringing it back, and
  the session stalled on it. Its bad signs while it carries the session now add up (`path.h`'s `PU_*`: silent while
  relied on 1, the peer silent with data in flight 2 and 1 more when it is still silent 5 s after that was
  told, a 5 s loss window with more
  than 30 % sent again 3, but only while nothing is delivered (AnLiu's `bw_estimate_age_ms` past 5 s, or none and
  no round trip either: a relay's plan rate loses bursts too):
  congestion delivers on at 98 % sent again and WS meets it too; 3 within 60 s: one short stall of a busy peer is not
  enough; and at once when the
  session has been up 5 s with data in flight and not one round trip measured: the handshake's small packets
  passed, the data does not) and make the node's UDP relay unreliable for 10 minutes (doubled after, twice at most; another network clears
  it): its sessions ask for the WS relay (the NAT profile still says UDP: it decides punching too), the session moving with its connections. The
  time left is `npf_node_info.relay_udp_bad_ms`, handed to a new instance by `npf_relay_udp_bad_set` (ycode's window
  makes one per link); `npf_session_info.srtt_ms` is the transport's round trip (the status bar's). Found on a real
  deployment (a Mac behind a proxy's TUN to a relay in Hong Kong, 2026-12-15); worth sending upstream.
  Each bad sign is logged as a warning; the node keeps which signs made it (`npf_node_info.relay_udp_bad_why`,
  `NPF_UDPBAD_*`, and when: `relay_udp_bad_at`); a UDP relay that carried a session 10 minutes without a bad sign
  sets the doubling back (`PU_GOOD_MS`).
  The peer's silence with data in flight counts from the later of its last datagram and the data going in flight
  (`pm_peer_quiet`, as a path's busy silence in `pm_tick`), 2026-12-16: counted from the last datagram alone, a
  session idle a few seconds (the peer with nothing to say) that then sent a request was "the peer silent 7.5 s with
  data in flight" 25 ms after it went, twice, and a working UDP relay was given up (Windows to a Mac through the
  platform's relay; the platform's capture showed every datagram answered). Test: `tests/unit/test_path_health.c`
  `peer_quiet` (added to the patch).

- `0004-test-stats-log.patch`: a test switch, `NPF_TEST_STATS_MS=<ms>` (`testhooks.h`): every so often a log line
  with the session's sending statistics (sent and received, sent again, srtt, cwnd, in flight, pacing, AnLiu's
  bandwidth estimate and its age, the congestion state), for ycode's relay benchmark (docs/testing.md "libnpf 的基准").

- `0005-natprobe-input-only-bind-resp.patch`: while a NAT probe ran, every datagram from a probe server's address
  went to the probe, a valid `BIND_RESP` or not. The platform answers probes on its UDP relay's own port (E1 shares
  the relay's socket, docs/design/remote/platform.md PN1), so the relay's datagrams to the node were lost for the
  probe's duration (up to 2.2 s with the filtering test) at each login and network change. Now only an authenticated
  `BIND_RESP` is the probe's (found by ycode-platform's e2e, 2026-12-17; worth sending upstream).

- `0006-session-end.patch`: `npf_session_end(n, session)`, a session ended here as its peer's going would (its channels
  and media first, then `session` down; the peer and the platform told; a peer kept connected tries again). The API had
  no way to: a host gone without a word (its helper or its machine ended) left the window's session up for AnLiu's
  idle limit, 120 s, and a service asked on it was never answered. ycode's window ends it once 3 pings went
  unanswered (`src/client/link_npf.c`, `NPF_DEAD`; docs/remote.md "重连"). Worth sending upstream.

- `0007-ws-at-once.patch`: the UDP relay unreachable, `pm_decide` waited for a punching round (`PM_WAIT_PUNCH`, up
  to 15 s) and bound the relay once more (`PM_RETRY`) before asking for the WS relay, the session having no path all
  that time. Now a relay that never bound in this session (`npf_pm.udp_up_once`: UDP does not get through here, a
  proxy's TUN) goes to the WS relay at once; one that was up and is lost is bound once more (a NAT's new mapping), with
  no wait for a round; the ports' wait (`PM_WAIT_PORTS`: a hard-side punch holding them) is kept. A WS session has no
  rounds (`call_ws_setup`): the direct path waits for UDP again (`udp_again`). Measured on loopback with the platform's
  UDP relay unreachable (no round coming): connected over WS in 4.0-4.1 s, 6.5-6.8 s before; with a round coming the
  wait was 15 s more. `test_path_decide.c` follows it.

- `0008-udp-bad-confirmed-on-ws.patch`: patch 0003's signs (silent while relied on, the peer silent with data in
  flight) come of a peer gone without a word too: its process ended, its machine asleep, a phone's app killed. Taken
  for the relay's, the node marked its UDP relay unreliable and every session to every peer went to the WS relay for
  10 minutes and more (102windev through ycc.yai.best, 2026-12-17: a window that ended made its host do so, and its
  next sessions bridged UDP and WS slowly). Now the session that saw the signs leaves for the WS relay alone
  (`path_udp.pend_since`, `path_udp_pending` in `pm_check`'s `bad`); the node is marked once the peer answers there
  (`path_udp_bad_seen` from `call_anl_feed`: the relay lost the data after all); a session that ends first drops the
  verdict (`path_udp_bad_drop` in `call_close`).

- `0009-login-calls-at-once.patch`: a key, `login_nat_wait` (default 1, upstream's behaviour). At login
  `node_nat_login` held the hook that starts the calls until a first NAT profile was measured, the whole of a cold
  connect's wait on a phone through ycc.yai.best (1.6 s of 2.6 s, 2026-12-18). With 0 the calls go at once over the
  relay (UDP assumed, `npf_node_write_nat`) and get their candidates when the profile comes (`punch_update` "profile",
  `nat_settled`): the punch moves the session already up to the direct path. ycode's client link sets it
  (`src/client/link_npf.c`'s overrides; docs/mobile.md). Worth sending upstream.

- `tests/CMakeLists.txt` is ycode's own (upstream's builds its API tests, not vendored): `tests/fuzz`, for
  `tools/fuzz.sh npf` (`tests/fuzz/npf/CMakeLists.txt`: libnpf embedded as ycode does, its tests and sanitizers on, in `build-npf-fuzz`),
  and `npf_path_tests` (`tests/path_tests.c`, ycode's): the path manager's unit tests (`unit/test_path_health.c`,
  `unit/test_path_decide.c`, pure on a fake clock), which `tools/fuzz.sh`'s npf target runs first. The rest of
  `tests/unit` does not build here (it needs upstream's build).

## How ycode builds it

`CMakeLists.txt` (root): `YCODE_NPF` (on); `monocypher` an alias of `ycode_monocypher`; `NPF_BUILD_LIB`,
`NPF_BUILD_TESTS`, `NPF_BUILD_EXAMPLES` off; `add_subdirectory(third_party/libnpf EXCLUDE_FROM_ALL)`; `ycode` and
`ycoded` link `npf_common`. Only `src/core/remote/host.c` (the host's helper process) and `src/ui/link_npf.c` (the
window's link) include `npf.h`; libnpf never runs in the core's process.

## Updating

The platform first supports the new version, then a ycode with it ships (docs/design/remote/platform.md). Copy the
same parts, apply the patches again, update `UPSTREAM-COMMIT` and this file.
