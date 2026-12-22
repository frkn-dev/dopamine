# Domain-based split tunneling on iOS (fake-IP plan)

Status: planned, NOT started. Approved direction: full DNS-proxy path (variant 1),
falling back to Xray-native domain routing if the entitlement is refused.

## Why

Presets route by IP, resolved once at connect. Leaks are silent and unacceptable in
include mode ("only these services via VPN"): a missing subdomain
(`api.openai.com` absent from the `chatgpt` preset while `openai.com` is present),
a rotated CDN address, or any IPv6 flow exits with the real IP and the user is not
told. In `chatgpt`'s preset the tunnel carried addresses for 5 domains while the
API call went direct.

Exclude mode is safer (a missed domain goes through the VPN, not around it), but
`sharedCdn` filtering (vpnconnection.cpp, `isSharedCdnHost`) silently drops
everything for chatgpt / x / discord / tiktok — 100% of their addresses are
Cloudflare/Fastly, so "excluded" services keep using the tunnel.

## Measured facts (do not re-derive)

- Entitlement `dns-proxy` is NOT in the project: `client/ios/networkextension/FRKNNetworkExtension.entitlements`
  and `client/ios/app/main.entitlements` list only `packet-tunnel-provider`.
- Xray core on iOS is already userspace: `client/3rd-prebuilt/3rd-prebuilt/xray/HevSocks5Tunnel.xcframework/ios-arm64`.
  hev-socks5-tunnel hands a SOCKS5 hostname to Xray when it can obtain one, so Xray
  `routing` with `domain:` needs no `NEDNSProxyProvider`.
- Primary protocol is AmneziaWG, so Xray-native routing alone does not cover the
  main path — that is the whole reason the DNS-proxy path exists.
- Preset catalogue: `POST /v1/split_presets` (AGW envelope, tester `dev/agw_test.py`
  in `frkn-services`). 22 presets, 1535 entries, 129 resolvable hostnames.
- All presets resolved at once: 217 addresses -> 204 routes after collapsing.
  Healthy size for NetworkExtension.
- Subdomain coverage gap is the actual leak: `chatgpt` preset lists
  `chatgpt.com, openai.com, oaistatic.com, files.oaiusercontent.com, chat.com`;
  `api.openai.com`, `auth.openai.com`, `chatgpt.livekit.cloud`, `ingest.sentry.io`
  are absent and resolve to different addresses.

## Phases

### Phase 0 — prove Apple allows it (2-3 days) — DO THIS FIRST
1. Add `dns-proxy` to `com.apple.developer.networking.networkextension` in BOTH
   entitlements files.
2. Re-issue the provisioning profile (`xcodebuild -allowProvisioningUpdates`).
3. Build a minimal `NEDNSProxyProvider` that passes DNS through unchanged.
4. Upload to TestFlight; confirm it is not rejected.
5. Confirm DNS actually traverses the provider (device console log).

If refused: the whole path is closed, switch to Xray-native routing and state
plainly that AmneziaWG stays IP-based.

### Phase 1 — DNS interception + fake-IP (1 week)
- `NEDNSProxyProvider` answers from a `198.18.0.0/15` fake pool, keeps
  `fake-IP -> domain`, forwards the real query through the tunnel (Amnezia DNS).
- `NEPacketTunnelProvider` sees a packet to a fake-IP, looks the domain up.
- `setTunnelNetworkSettings` keeps `198.18.0.0/15` inside the tunnel at all times.
- Verify: `nslookup chatgpt.com` under the tunnel returns `198.18.x.x`.

### Phase 2 — route by domain (1 week) — riskiest
- Xray servers: pass the hostname into `routing.rules` as `domain:`.
- AWG servers: resolve the *requested* domain on demand and add the address to
  `allowedIPs`. This is the real win — resolve what was actually asked for
  instead of 129 presets at connect and hoping.
- Verify: `api.openai.com` is not in the preset but matches the `openai.com`
  suffix and must go through the VPN.

### Phase 3 — failure policy (3-4 days)
Decide explicitly, do not leave to chance: unknown domain in include mode goes
through the VPN (default-deny, may over-capture) or around it (leak). This is a
product decision, not a code detail.

### Phase 4 — retire the connect-time resolver (2 days)
`vpnconnection.cpp` stops resolving presets at connect; that work moves into the
DNS proxy. The old path stays as the fallback for platforms without a proxy
(Android, Windows, Linux, Android TV).

## Risks

High:
1. App Review: `NEDNSProxyProvider` is a sensitive entitlement for VPN apps.
2. AmneziaWG + fake-IP: `amneziawg-go` is IP-based; on-demand resolution is the
   cheap route, patching the native tun path is the expensive one.
3. DoH/DoT inside apps (ChatGPT, Chrome, Firefox) bypasses our proxy entirely —
   those queries are invisible, so the decision falls back to IP. Cannot be fully
   fixed.

Medium:
4. `sharedCdn` filtering becomes unnecessary once routing is by domain, but
   removing it changes exclude-mode behaviour.
5. IPv6 is a separate branch and currently out of scope.
6. Battery: DNS proxy + fake-IP is constant background work.

## Unknowns

- Whether `dns-proxy` survives review — only a TestFlight upload answers this.
- Whether the bundled `amneziawg-go` handles fake-IP without a patch (sources not read).
- DNS query rate under an active ChatGPT session (sizes the fake pool).

## Interim state (what ships until this lands)

Direction-aware presets are implemented (`client/core/split_preset_policy.h`):
a checked preset follows the direction, only `builtin-ru-vpn` has an intrinsic
side. `client/core/cidr_collapse.h` keeps every A record and folds them into
aligned CIDR blocks. Both are covered by standalone tests.
