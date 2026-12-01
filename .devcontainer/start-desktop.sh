#!/usr/bin/env bash
set -euo pipefail

workspace_dir="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/.." && pwd)"
vnc_dir="$HOME/.vnc"
mkdir -p "$vnc_dir"

for command in tigervncserver curl; do
  if ! command -v "$command" >/dev/null 2>&1; then
    echo "Required desktop command '$command' is missing; rebuild the Codespace container." >&2
    exit 1
  fi
done

if [[ ! -x /usr/share/novnc/utils/novnc_proxy ]]; then
  echo "noVNC proxy not found at /usr/share/novnc/utils/novnc_proxy; rebuild the Codespace container." >&2
  exit 1
fi

cat > "$vnc_dir/xstartup" <<'EOF'
#!/bin/sh
unset SESSION_MANAGER
unset DBUS_SESSION_BUS_ADDRESS
exec dbus-launch --exit-with-session startxfce4
EOF
chmod +x "$vnc_dir/xstartup"

# Remove stale X lock files left behind by a stopped Codespace session.
display_lock=/tmp/.X1-lock
display_socket=/tmp/.X11-unix/X1
if [[ -f "$display_lock" ]]; then
  lock_pid="$(tr -dc '0-9' < "$display_lock")"
  if [[ -n "$lock_pid" ]] && ! kill -0 "$lock_pid" 2>/dev/null; then
    rm -f "$display_lock" "$display_socket"
  fi
fi

if ! pgrep -f '[X]tigervnc.*:1' >/dev/null; then
  tigervncserver :1 \
    -geometry 1600x900 \
    -depth 24 \
    -localhost yes \
    -rfbport 5901 \
    -SecurityTypes None \
    -xstartup "$vnc_dir/xstartup"
fi

if ! pgrep -f '[n]ovnc_proxy.*6080' >/dev/null; then
  nohup /usr/share/novnc/utils/novnc_proxy \
    --listen 6080 \
    --vnc localhost:5901 \
    > "$HOME/.novnc.log" 2>&1 &
fi

vnc_backend_is_ready() {
  timeout 3 bash -c '
    exec 3<>/dev/tcp/127.0.0.1/5901
    IFS= read -r -N 12 banner <&3
    [[ "$banner" == RFB* ]]
  ' >/dev/null 2>&1
}

for attempt in {1..30}; do
  if curl --fail --silent http://127.0.0.1:6080/vnc.html >/dev/null \
    && vnc_backend_is_ready; then
    echo "Desktop ready: open the forwarded port 6080 (noVNC)."
    exit 0
  fi
  sleep 1
done

if [[ -f "$HOME/.novnc.log" ]]; then
  printf '%s\n' "--- $HOME/.novnc.log ---" >&2
  tail -n 80 "$HOME/.novnc.log" >&2
fi
echo "noVNC or the TigerVNC backend did not become ready." >&2
exit 1
