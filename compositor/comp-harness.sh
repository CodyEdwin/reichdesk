#!/bin/bash
# comp-harness — developer harness for reich-comp (not part of the session).
#
# Runs the compositor on a private runtime dir, starts the desktop clients and
# wayvnc on 127.0.0.1:5902 so the frame can be checked over RFB. Stops previous
# instances through PID files because a plain chroot has no mounted /proc.
#
#   comp-harness.sh start|stop
#
# Requires the compositor and clients in /usr/local/bin (the rootfs layout).
set -u

COMP=${REICH_COMP:-/usr/local/bin/reich-comp}
RUN=${REICH_COMP_RUNTIME:-${XDG_RUNTIME_DIR:-$HOME/.run-comp}}
STATE=${REICH_COMP_STATE:-/tmp/reich-comp-harness}
LOG=${REICH_COMP_LOG:-/tmp/reich-comp.log}
VNC_LOG=${REICH_COMP_VNC_LOG:-/tmp/wayvnc-comp.log}
PORT=${REICH_COMP_PORT:-5901}
SOCKET=${REICH_COMP_SOCKET:-wayland-comp}

mkdir -p "$STATE"

stop() {
    for f in vnc.pid comp.pid; do
        if [ -f "$STATE/$f" ]; then
            kill "$(cat "$STATE/$f")" 2>>/tmp/reich-comp-harness.log
            rm -f "$STATE/$f"
        fi
    done
    echo "reich-comp harness: stopped"
}

start() {
    stop >/dev/null
    rm -rf "$RUN"
    mkdir -p "$RUN"
    chmod 700 "$RUN"
    export XDG_RUNTIME_DIR="$RUN"
    export WLR_RENDERER=pixman

    "$COMP" "$SOCKET" >"$LOG" 2>&1 &
    echo $! >"$STATE/comp.pid"

    for _ in $(seq 1 40); do
        [ -S "$RUN/$SOCKET" ] && break
        sleep 0.1
    done
    if [ ! -S "$RUN/$SOCKET" ]; then
        echo "reich-comp harness: no Wayland socket (see $LOG)" >&2
        stop >/dev/null
        return 1
    fi

    export WAYLAND_DISPLAY="$SOCKET"
    export GDK_BACKEND=wayland
    export LD_PRELOAD=/usr/lib/libgtk4-layer-shell.so
    if [ -x /usr/local/bin/reich-bg ]; then
        /usr/local/bin/reich-bg >/tmp/reich-bg.log 2>&1 &
    fi
    if [ -x /usr/local/bin/reich-shell ]; then
        /usr/local/bin/reich-shell >/tmp/reich-shell.log 2>&1 &
    fi
    unset LD_PRELOAD
    if [ -x /usr/bin/foot ] && [ -e /dev/ptmx ] && [ -d /dev/pts ]; then
        /usr/bin/foot >/tmp/foot.log 2>&1 &
    fi

    wayvnc -r 127.0.0.1 "$PORT" >"$VNC_LOG" 2>&1 &
    echo $! >"$STATE/vnc.pid"

    sleep 2
    echo "reich-comp harness: $SOCKET, vnc 127.0.0.1:$PORT"
}

case "${1:-start}" in
    start) start ;;
    stop) stop ;;
    *) echo "usage: $0 start|stop" >&2; exit 1 ;;
esac
