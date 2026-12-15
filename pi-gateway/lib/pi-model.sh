#!/bin/bash
# K7 gateway: adapt the setup to the Raspberry Pi model.
#   pi-model.sh notes     print what this model needs (dongles, power, OS)
#   pi-model.sh apply     make the config.txt changes this model needs
# K7_PI_MODEL can override the detected model string (for testing).
set -euo pipefail

MODEL="${K7_PI_MODEL:-$(tr -d '\0' </proc/device-tree/model 2>/dev/null || echo unknown)}"
CONFIG_TXT=/boot/firmware/config.txt
[ -f "$CONFIG_TXT" ] || CONFIG_TXT=/boot/config.txt

# family: pi1 | pi2 | pi3 | pi3plus | pi4 | pi5 | zero | zerow | zero2w | other
family() {
    case "$MODEL" in
        *"Pi 5"*)                     echo pi5 ;;
        *"Pi 4"*|*"Compute Module 4"*) echo pi4 ;;
        *"Pi 3 Model B Plus"*|*"Pi 3 Model A Plus"*) echo pi3plus ;;
        *"Pi 3"*)                     echo pi3 ;;
        *"Pi 2"*)                     echo pi2 ;;
        *"Zero 2 W"*)                 echo zero2w ;;
        *"Zero W"*)                   echo zerow ;;
        *"Zero"*)                     echo zero ;;
        *"Raspberry Pi Model"*|*"Raspberry Pi Compute Module Rev"*) echo pi1 ;;
        *)                            echo other ;;
    esac
}

builtin_wifi() {
    case "$(family)" in pi3|pi3plus|pi4|pi5|zerow|zero2w) return 0 ;; *) return 1 ;; esac
}

notes() {
    local f; f=$(family)
    echo "Model: $MODEL"
    if builtin_wifi; then
        echo "  - Built-in WiFi: it can serve one lamp, so one USB dongle is enough for two lamps."
        echo "    Use its MAC (interface wlan0, driver brcmfmac) for one lamp in gateway.conf."
    else
        echo "  - No built-in WiFi: one USB dongle per lamp."
    fi
    case "$f" in
        pi1|pi2)
            echo "  - USB power is limited by default: max_usb_current=1 is added to $CONFIG_TXT"
            echo "    (reboot needed). Use a 2 A power supply, or a powered USB hub."
            echo "  - OS: Raspberry Pi OS Lite (32-bit)." ;;
        pi3|pi3plus)
            echo "  - Ethernet and USB share one link: fine for this use."
            echo "  - OS: Raspberry Pi OS Lite (64-bit or 32-bit). Power supply: 2.5 A." ;;
        pi4)
            echo "  - OS: Raspberry Pi OS Lite (64-bit). Power supply: 3 A USB-C." ;;
        pi5)
            echo "  - OS: Raspberry Pi OS Lite (64-bit). Power supply: 5 A USB-C (27 W)"
            echo "    or set usb_max_current_enable=1 if you use a 3 A supply with dongles." ;;
        zero|zerow|zero2w)
            echo "  - No Ethernet port: add a USB Ethernet adapter on the OTG port"
            echo "    (micro USB to USB-A adapter). Dongles then need a USB hub."
            [ "$f" = zero2w ] && echo "  - OS: Raspberry Pi OS Lite (64-bit)." || echo "  - OS: Raspberry Pi OS Lite (32-bit)." ;;
        *)
            echo "  - Unknown model: the gateway should work on any Debian-based Linux with"
            echo "    iproute2, iw and wpa_supplicant." ;;
    esac
}

# Make the config.txt changes this model needs. Prints "reboot" if one is needed.
apply() {
    case "$(family)" in
        pi1|pi2)
            [ -f "$CONFIG_TXT" ] || return 0
            if ! grep -qE '^\s*max_usb_current\s*=\s*1' "$CONFIG_TXT"; then
                printf '\n# K7 gateway: more USB current for the WiFi dongles\nmax_usb_current=1\n' >>"$CONFIG_TXT"
                echo reboot
            fi ;;
    esac
}

case "${1:-notes}" in
    notes)   notes ;;
    apply)   apply ;;
    family)  family ;;
    builtin) builtin_wifi && echo yes || echo no ;;
    *) echo "usage: $0 notes|apply|family|builtin" >&2; exit 1 ;;
esac
