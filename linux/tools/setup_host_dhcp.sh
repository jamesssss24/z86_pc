#!/usr/bin/env bash
# Configure NetworkManager shared DHCP (dnsmasq) on a direct-attached Ethernet
# interface so KV260 and ZCU104 always receive deterministic IPs by MAC address.
#
# Usage:
#   sudo ./setup_host_dhcp.sh \
#       --iface <eth-iface> [--conn z86-direct] [--host-ip 192.168.0.1/24] \
#       [--kv260-mac <mac>]  [--kv260-ip 192.168.0.110] \
#       [--zcu104-mac <mac>] [--zcu104-ip 192.168.0.70] \
#       [--host <mac>,<ip>,<name>]...
set -euo pipefail

IFACE=""
CONN="z86-direct"
HOST_IP="192.168.0.1/24"
DHCP_RANGE="192.168.0.150,192.168.0.220,12h"
KV260_MAC=""
KV260_IP="192.168.0.110"
ZCU104_MAC=""
ZCU104_IP="192.168.0.70"
EXTRA_HOSTS=()

usage() {
    sed -n '2,12p' "$0"
    exit "${1:-0}"
}

while [[ $# -gt 0 ]]; do
    case "$1" in
        --iface)      IFACE="$2"; shift 2 ;;
        --conn)       CONN="$2"; shift 2 ;;
        --host-ip)    HOST_IP="$2"; shift 2 ;;
        --dhcp-range) DHCP_RANGE="$2"; shift 2 ;;
        --kv260-mac)  KV260_MAC="$2"; shift 2 ;;
        --kv260-ip)   KV260_IP="$2"; shift 2 ;;
        --zcu104-mac) ZCU104_MAC="$2"; shift 2 ;;
        --zcu104-ip)  ZCU104_IP="$2"; shift 2 ;;
        --host)       EXTRA_HOSTS+=("$2"); shift 2 ;;
        -h|--help)    usage 0 ;;
        *) echo "Unknown option: $1" >&2; usage 2 ;;
    esac
done

[[ -n "$IFACE" ]] || { echo "Specify the Ethernet interface with --iface <ifname>." >&2; usage 2; }
[[ $EUID == 0 ]] || { echo "Run with sudo: sudo $0 $*" >&2; exit 1; }
command -v nmcli >/dev/null || { echo "Missing nmcli (NetworkManager)" >&2; exit 1; }
command -v dnsmasq >/dev/null || { echo "Missing dnsmasq (apt install dnsmasq-base)" >&2; exit 1; }

DNSMASQ_DIR="/etc/NetworkManager/dnsmasq-shared.d"
CONF_FILE="${DNSMASQ_DIR}/z86-boards.conf"

mkdir -p "$DNSMASQ_DIR"

# Remove superseded single-board file if present so dhcp-host entries never conflict.
if [[ -f "${DNSMASQ_DIR}/kv260.conf" ]]; then
    if [[ -z "$KV260_MAC" ]]; then
        KV260_MAC=$(sed -n 's/^dhcp-host=\([^,]*\),.*/\1/p' "${DNSMASQ_DIR}/kv260.conf" | head -n1 || true)
    fi
    rm -f "${DNSMASQ_DIR}/kv260.conf"
fi

# Preserve any previously saved MACs if re-running to update one board.
if [[ -z "$KV260_MAC" && -f "$CONF_FILE" ]]; then
    KV260_MAC=$(sed -n 's/^dhcp-host=\([^,]*\),.*,kria.*/\1/p' "$CONF_FILE" | head -n1 || true)
fi
if [[ -z "$ZCU104_MAC" && -f "$CONF_FILE" ]]; then
    ZCU104_MAC=$(sed -n 's/^dhcp-host=\([^,]*\),.*,zcu104.*/\1/p' "$CONF_FILE" | head -n1 || true)
fi

{
    echo "# Managed by linux/tools/setup_host_dhcp.sh"
    echo "# Static per-MAC DHCP leases + dynamic fallback pool for direct-attached FPGA boards."
    echo "dhcp-range=${DHCP_RANGE}"
    if [[ -n "$KV260_MAC" ]]; then
        echo "dhcp-host=${KV260_MAC},${KV260_IP},kria,infinite"
    fi
    if [[ -n "$ZCU104_MAC" ]]; then
        echo "dhcp-host=${ZCU104_MAC},${ZCU104_IP},zcu104,infinite"
    fi
    for entry in "${EXTRA_HOSTS[@]}"; do
        echo "dhcp-host=${entry},infinite"
    done
} > "$CONF_FILE"
chmod 0644 "$CONF_FILE"

echo "Wrote ${CONF_FILE}:"
sed 's/^/  /' "$CONF_FILE"

# Configure the NetworkManager connection on $IFACE as ipv4.method=shared (runs dnsmasq + NAT).
if nmcli -t -f NAME con show | grep -Fxq "$CONN"; then
    nmcli con mod "$CONN" \
        connection.interface-name "$IFACE" \
        connection.autoconnect yes \
        connection.autoconnect-priority 10 \
        ipv4.method shared \
        ipv4.addresses "$HOST_IP" \
        ipv4.never-default yes
else
    nmcli con add type ethernet ifname "$IFACE" con-name "$CONN" \
        autoconnect yes \
        ipv4.method shared \
        ipv4.addresses "$HOST_IP" \
        ipv4.never-default yes
    nmcli con mod "$CONN" connection.autoconnect-priority 10
fi

# Restart connection so NetworkManager reloads dnsmasq-shared.d/*.conf cleanly.
nmcli con down "$CONN" >/dev/null 2>&1 || true
nmcli con up "$CONN"

# Ensure /etc/hosts entries exist for kria and zcu104.
ensure_host() {
    local ip="$1" name="$2"
    if grep -Eq "^[[:space:]]*[0-9.]+[[:space:]]+.*\b${name}\b" /etc/hosts; then
        sed -i -E "s#^[[:space:]]*[0-9.]+([[:space:]]+${name}([[:space:]]|\$))#${ip}\1#" /etc/hosts
    else
        printf '%-15s %s\n' "$ip" "$name" >> /etc/hosts
    fi
}
ensure_host "$KV260_IP" "kria"
ensure_host "$ZCU104_IP" "zcu104"

echo ""
echo "Active interface & dnsmasq status:"
ip -br addr show dev "$IFACE"
pgrep -af "dnsmasq.*${IFACE}" || echo "WARNING: dnsmasq not seen on ${IFACE} yet"
echo ""
echo "To inspect leases (and find an unknown board's MAC after plugging it in):"
echo "  cat /var/lib/NetworkManager/dnsmasq-${IFACE}.leases"
echo "Then pin ZCU104's MAC with:"
echo "  sudo $0 --zcu104-mac <MAC>"
