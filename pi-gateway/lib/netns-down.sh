#!/bin/bash
# K7 gateway: tear down one lamp's namespace. The WiFi radio returns to the Pi.
set -uo pipefail
LAMP="$1"
# shellcheck disable=SC1090
source "/etc/k7-gateway/${LAMP}.env"
ip link del "$VETH" 2>/dev/null
ip netns del "$NS" 2>/dev/null
exit 0
