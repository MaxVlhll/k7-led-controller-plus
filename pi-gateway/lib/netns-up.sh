#!/bin/bash
# K7 gateway: put one WiFi dongle in its own network namespace for one lamp.
#
# Both lamps use the same addresses (lamp 192.168.4.1, controller 192.168.4.200),
# so each lamp's WiFi lives in a separate namespace (k7-<lamp>). A veth pair links
# the namespace to the Pi (10.77.<n>.1 on the Pi, 10.77.<n>.2 in the namespace).
set -euo pipefail

LAMP="$1"
# shellcheck disable=SC1090
source "/etc/k7-gateway/${LAMP}.env"

log() { echo "[k7-${LAMP}] $*"; }

# Interface with the given MAC in the current namespace (prints its name)
iface_by_mac() {
    local mac="${1,,}" d
    for d in /sys/class/net/*; do
        [ -e "$d/address" ] || continue
        if [ "$(cat "$d/address")" = "$mac" ]; then basename "$d"; return 0; fi
    done
    return 1
}

ip netns add "$NS" 2>/dev/null || true
ip -n "$NS" link set lo up

# 1. Move the dongle's radio (phy) into the namespace, unless it is already there.
if ! ip netns exec "$NS" bash -c "$(declare -f iface_by_mac); iface_by_mac '$MAC'" >/dev/null 2>&1; then
    iface=$(iface_by_mac "$MAC") || { log "dongle $MAC not found, is it plugged in?"; exit 1; }
    phy=$(cat "/sys/class/net/${iface}/phy80211/name")
    log "moving ${iface} (${phy}) into ${NS}"
    ip link set "$iface" down || true
    iw phy "$phy" set netns name "$NS"
fi

# 2. Wait for it to appear in the namespace and give it a stable name.
for _ in $(seq 1 20); do
    inner=$(ip netns exec "$NS" bash -c "$(declare -f iface_by_mac); iface_by_mac '$MAC'" 2>/dev/null) && break
    sleep 0.5
done
[ -n "${inner:-}" ] || { log "dongle did not appear in ${NS}"; exit 1; }
if [ "$inner" != "$WIFI_IF" ]; then
    ip -n "$NS" link set "$inner" down
    ip -n "$NS" link set "$inner" name "$WIFI_IF"
fi
rfkill unblock wifi 2>/dev/null || true
ip -n "$NS" addr flush dev "$WIFI_IF"
ip -n "$NS" addr add "$WIFI_IP" dev "$WIFI_IF"
ip -n "$NS" link set "$WIFI_IF" up
# Built-in Raspberry Pi WiFi (brcmfmac) drops links with power saving on
ip netns exec "$NS" iw dev "$WIFI_IF" set power_save off 2>/dev/null || true

# 3. veth link between the Pi and the namespace.
if ! ip link show "$VETH" >/dev/null 2>&1; then
    ip link add "$VETH" type veth peer name veth-ns netns "$NS"
fi
ip addr replace "${VETH_HOST}/30" dev "$VETH"
ip link set "$VETH" up
ip -n "$NS" addr replace "${VETH_NS}/30" dev veth-ns
ip -n "$NS" link set veth-ns up

log "ready: ${WIFI_IF} in ${NS}, controller reachable through ${VETH_NS}"
