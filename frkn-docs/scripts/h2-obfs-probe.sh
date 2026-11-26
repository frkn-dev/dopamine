#!/bin/bash
# Stand for the hysteria2 + obfs question: does xray-core apply the salamander UDP
# finalmask, and does it interop with a real hysteria2 server that has obfs on?
#
# Prints a 4-row matrix. The expected result is:
#   plain server + no mask   -> OK    (baseline: the transport itself)
#   obfs  server + mask      -> OK    (the mask is applied and the server accepts it)
#   obfs  server + no mask   -> FAIL  (proves the mask is what makes it work)
#   plain server + mask      -> FAIL  (proves the mask is not silently ignored)
#
# Requirements: hysteria binary, xray binary, openssl, python3, curl.
#   curl -sL -o /tmp/hysteria https://github.com/apernet/hysteria/releases/latest/download/hysteria-linux-amd64
#   curl -sL -o /tmp/xray.zip https://github.com/XTLS/Xray-core/releases/latest/download/Xray-linux-64.zip && unzip -o /tmp/xray.zip -d /tmp/xray
#
# Note: Xray >= 26.7 removed tlsSettings.allowInsecure, so the self-signed cert is
# pinned with pinnedPeerCertSha256 (hex sha256 of the DER certificate).
set -uo pipefail

HY=${HY:-/tmp/hysteria}
XR=${XR:-/tmp/xray/xray}
D=${D:-/tmp/h2obfs}
PSK=${PSK:-obfspassword123}
AUTH=${AUTH:-testpass}

[ -x "$HY" ] || { echo "hysteria binary not found at $HY"; exit 1; }
[ -x "$XR" ] || { echo "xray binary not found at $XR"; exit 1; }

rm -rf "$D" && mkdir -p "$D/www"
echo "hello-through-hysteria2" > "$D/www/index.html"

openssl req -x509 -newkey rsa:2048 -keyout "$D/key.pem" -out "$D/cert.pem" -days 1 -nodes \
  -subj "/CN=test.local" >/dev/null 2>&1
PIN=$(openssl x509 -in "$D/cert.pem" -outform der | sha256sum | awk '{print $1}')

cat > "$D/hy-obfs.yaml" <<YAML
listen: 127.0.0.1:18443
tls: {cert: $D/cert.pem, key: $D/key.pem}
auth: {type: password, password: $AUTH}
obfs:
  type: salamander
  salamander: {password: $PSK}
YAML
cat > "$D/hy-plain.yaml" <<YAML
listen: 127.0.0.1:18444
tls: {cert: $D/cert.pem, key: $D/key.pem}
auth: {type: password, password: $AUTH}
YAML

python3 - "$D" "$PIN" "$PSK" "$AUTH" <<'PY'
import json, sys, pathlib
D, PIN, PSK, AUTH = sys.argv[1:5]
mask = {"udp": [{"type": "salamander", "settings": {"password": PSK}}]}
def cfg(port, target, use_mask):
    stream = {"network": "hysteria", "security": "tls",
              "tlsSettings": {"serverName": "test.local", "alpn": ["h3"],
                              "pinnedPeerCertSha256": PIN},
              "hysteriaSettings": {"version": 2, "auth": AUTH}}
    if use_mask:
        stream["finalmask"] = mask
    return {"log": {"loglevel": "warning"},
            "inbounds": [{"listen": "127.0.0.1", "port": port, "protocol": "socks",
                          "settings": {"auth": "noauth", "udp": True}}],
            "outbounds": [{"protocol": "hysteria",
                           "settings": {"version": 2, "address": "127.0.0.1", "port": target},
                           "streamSettings": stream}]}
for port, target, m, name in [(11400, 18444, False, "plain-nomask"),
                              (11401, 18443, True,  "obfs-mask"),
                              (11402, 18443, False, "obfs-nomask"),
                              (11403, 18444, True,  "plain-mask")]:
    pathlib.Path(f"{D}/{name}.json").write_text(json.dumps(cfg(port, target, m), indent=2))
PY

python3 -m http.server 18080 --bind 127.0.0.1 --directory "$D/www" >/dev/null 2>&1 & HTTP=$!
"$HY" server -c "$D/hy-obfs.yaml"  >"$D/hy-obfs.log"  2>&1 & HY1=$!
"$HY" server -c "$D/hy-plain.yaml" >"$D/hy-plain.log" 2>&1 & HY2=$!
sleep 3
"$XR" run -c "$D/plain-nomask.json" >"$D/log-plain-nomask.txt" 2>&1 & X1=$!
"$XR" run -c "$D/obfs-mask.json"    >"$D/log-obfs-mask.txt"    2>&1 & X2=$!
"$XR" run -c "$D/obfs-nomask.json"  >"$D/log-obfs-nomask.txt"  2>&1 & X3=$!
"$XR" run -c "$D/plain-mask.json"   >"$D/log-plain-mask.txt"   2>&1 & X4=$!
sleep 4

probe() {
  local name=$1 port=$2 out
  out=$(curl -s -m 10 --socks5 127.0.0.1:$port http://127.0.0.1:18080/ 2>&1)
  [ "$out" = "hello-through-hysteria2" ] && echo "  $name -> OK" || echo "  $name -> FAIL"
}

echo "=== matrix (xray $("$XR" version 2>/dev/null | head -1)) ==="
probe "plain server + no mask " 11400
probe "obfs  server + mask    " 11401
probe "obfs  server + no mask " 11402
probe "plain server + mask    " 11403

kill $X1 $X2 $X3 $X4 $HY1 $HY2 $HTTP 2>/dev/null
wait 2>/dev/null
