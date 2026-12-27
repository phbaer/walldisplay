#!/bin/bash
# Run the trial in the emulator against a WireGuard server. Every step uses one
# container with its own network, so the host's network stays untouched.
#
#   run.sh build     build the trial with fresh throwaway keys
#   run.sh short     clock unset/set, transfer, 20 s outage, server restart (2.5 min)
#   run.sh long      outage beyond the 180 s session lifetime (5 min)
#
# "short" and "long" can run at the same time. The host needs the wireguard
# kernel module.
set -eu
if [ "${2:-}" != inside ]; then
    root=$(cd "$(dirname "$0")/../.." && pwd)
    exec docker run --rm --init --cap-add NET_ADMIN -v "$root:/work" espressif/idf:v6.1.1 \
        bash /work/experiments/wireguard/run.sh "${1:-build}" inside "$(id -u):$(id -g)"
fi

step=$1 owner=$3
{ apt-get update -qq && apt-get install -y -qq wireguard-tools iproute2; } >/dev/null 2>&1
trap 'chown -R "$owner" /work/experiments/wireguard' EXIT
git config --global --add safe.directory '*'
cd /work/experiments/wireguard
export IDF_TARGET=esp32s3
mkdir -p build

if [ "$step" = build ]; then
    server=$(wg genkey); panel=$(wg genkey); shared=$(wg genpsk)
    printf 'server=%s\npanel=%s\nshared=%s\n' "$server" "$panel" "$shared" > build/keys.env
    cat > build/keys.h <<K
#define PANEL_PRIVATE_KEY "$panel"
#define PRESHARED_KEY "$shared"
#define SERVER_PUBLIC_KEY "$(echo "$server" | wg pubkey)"
K
    idf.py -B build/idf -D SDKCONFIG=build/sdkconfig build > build/build.log 2>&1 \
        || { grep -E "error|Error" build/build.log | head -20; exit 1; }
    grep "binary size" build/build.log
    exit
fi

. build/keys.env
log=build/$step.log
say() { echo "$(date +%T) === $*"; }
start_server() {
    ip link add wg0 type wireguard
    wg set wg0 listen-port 51820 private-key <(echo "$server") \
        peer "$(echo "$panel" | wg pubkey)" preshared-key <(echo "$shared") allowed-ips 10.99.0.2/32
    ip address add 10.99.0.1/24 dev wg0
    ip link set wg0 up
}
ip address add 192.168.77.1/32 dev lo
start_server
# Answer only on the tunnel, so that a request outside it cannot succeed.
python3 -c '
import socket, threading
s = socket.create_server(("192.168.77.1", 7000))
def serve(c, a):
    if a[0] == "10.99.0.2":
        try:
            while (d := c.recv(65536)): c.sendall(d)
        except OSError: pass
    c.close()
while True:
    threading.Thread(target=serve, args=s.accept(), daemon=True).start()' &

boot() {
    say "boot"
    timeout "$1" idf.py -B build/idf -D SDKCONFIG=build/sdkconfig qemu --flash-file /tmp/flash.bin \
        < /dev/null 2>&1 | while IFS= read -r line; do echo "$(date +%T) $line"; done >> "$log" || true
}
(cd build/idf && python -m esptool --chip esp32s3 merge-bin --output /tmp/flash.bin --pad-to-size 4MB @flash_args) >/dev/null
: > "$log"
(tail -F "$log" 2>/dev/null | grep --line-buffered -E "RESULT|MEM|LINK|tunnel up|Clock|panic|Guru|abort|overflow| E \(" | grep --line-buffered -vE "mac_filter|esp_eth_ioctl|multicast filter") &

if [ "$step" = short ]; then
    boot 20
    boot 110 & sleep 50
    say "server unreachable for 20 s"; ip link set wg0 down; sleep 20; ip link set wg0 up; sleep 15
    say "server restarted, session lost"; ip link del wg0; start_server; sleep 25
else
    boot 330 & sleep 45
    say "server unreachable for 200 s"; ip link set wg0 down; sleep 200; ip link set wg0 up; sleep 60
fi
wg show wg0 transfer | cut -f2-
say "done"
