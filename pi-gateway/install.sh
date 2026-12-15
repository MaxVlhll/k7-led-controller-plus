#!/bin/bash
# K7 Controller Plus — install the Raspberry Pi gateway.
# Run on the Pi from this folder:  sudo ./install.sh
# Run again after editing /etc/k7-gateway/gateway.conf to apply the changes.
set -euo pipefail

if [ "$(id -u)" -ne 0 ]; then echo "Run with sudo: sudo ./install.sh"; exit 1; fi
HERE="$(cd "$(dirname "$0")" && pwd)"
LIB=/usr/local/lib/k7-gateway
ETC=/etc/k7-gateway

echo "==> Packages"
apt-get update -qq
apt-get install -y -qq socat iw wpasupplicant rfkill python3 >/dev/null

echo "==> Files"
install -d "$LIB" "$ETC"
install -m 755 "$HERE/lib/netns-up.sh" "$HERE/lib/netns-down.sh" "$HERE/lib/pi-model.sh" "$LIB/"
install -m 755 "$HERE/k7_gateway.py" "$LIB/"
ln -sf "$LIB/k7_gateway.py" /usr/local/bin/k7-gateway
install -m 644 "$HERE"/systemd/*.service /etc/systemd/system/
systemctl daemon-reload

echo "==> Raspberry Pi model"
"$LIB/pi-model.sh" notes
NEEDS_REBOOT=$("$LIB/pi-model.sh" apply)

if [ ! -f "$ETC/gateway.conf" ]; then
    install -m 600 "$HERE/gateway.conf.example" "$ETC/gateway.conf"
    echo
    echo "Created $ETC/gateway.conf. WiFi dongles found on this Pi:"
    python3 "$LIB/k7_gateway.py" wifi
    echo
    if [ "$NEEDS_REBOOT" = reboot ]; then
        echo "USB power setting changed: reboot the Pi (sudo reboot) before plugging in all dongles."
    fi
    echo "Next: sudo nano $ETC/gateway.conf (MAC of each dongle, lamp WiFi names),"
    echo "then run sudo ./install.sh again."
    exit 0
fi

echo "==> Configuration"
python3 "$LIB/k7_gateway.py" render
python3 "$LIB/k7_gateway.py" check || echo "Warning: a dongle listed in gateway.conf is missing; that lamp will stay offline until it is plugged in."

COUNTRY=$(python3 -c "import configparser as c;p=c.ConfigParser(inline_comment_prefixes=(';',));p.read('$ETC/gateway.conf');print(p.get('gateway','country',fallback='FR'))")
TZ_NAME=$(python3 -c "import configparser as c;p=c.ConfigParser(inline_comment_prefixes=(';',));p.read('$ETC/gateway.conf');print(p.get('gateway','timezone',fallback='Europe/Paris'))")
command -v raspi-config >/dev/null && raspi-config nonint do_wifi_country "$COUNTRY" || iw reg set "$COUNTRY" || true
rfkill unblock wifi || true
timedatectl set-timezone "$TZ_NAME" || true
timedatectl set-ntp true || true
# Dongles are now listed as unmanaged for NetworkManager (if it is installed)
systemctl reload NetworkManager 2>/dev/null || true

echo "==> Services"
LAMPS=$(for f in "$ETC"/*.env; do [ -e "$f" ] && basename "$f" .env; done)
# Stop services of lamps that were removed from the config
for unit in $(systemctl list-units --all --plain --no-legend 'k7-lamp@*.service' | awk '{print $1}'); do
    name=${unit#k7-lamp@}; name=${name%.service}
    if ! echo "$LAMPS" | grep -qx "$name"; then
        systemctl disable --now "k7-expose@$name" "k7-relay@$name" "k7-lamp@$name" || true
    fi
done
for name in $LAMPS; do
    [ -f "$ETC/$name.wpa.conf" ] || continue
    systemctl enable -q "k7-lamp@$name" "k7-relay@$name" "k7-expose@$name"
    systemctl restart "k7-lamp@$name"
    systemctl restart "k7-relay@$name" "k7-expose@$name"
done
systemctl enable -q k7-gateway
systemctl restart k7-gateway

IP=$(hostname -I | awk '{print $1}')
echo
echo "Done. Status page: http://$IP:$(python3 -c "import configparser as c;p=c.ConfigParser(inline_comment_prefixes=(';',));p.read('$ETC/gateway.conf');print(p.get('gateway','status_port',fallback='8080'))")"
for name in $LAMPS; do
    port=$(grep '^LAN_PORT=' "$ETC/$name.env" | cut -d= -f2)
    echo "  $name: http://$IP:$port"
done
echo "Logs: journalctl -u 'k7-*' -f"
if [ "$NEEDS_REBOOT" = reboot ]; then
    echo "USB power setting changed: reboot the Pi now (sudo reboot)."
fi
