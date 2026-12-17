#!/usr/bin/env bash
#
# load-test.sh - concurrent clients against a running pumpkin-server.
#
# Usage:   scripts/load-test.sh [clients] [pairs-per-client] [host] [port]
# Env:     PUMPKIN_CLI  path to pumpkin-cli (default ./build/debug/apps/pumpkin-cli)
# Exit:    0 every reply correct, 1 otherwise, 2 server not reachable
#
# Each client sends <pairs> SET+GET pairs over one connection, one request at a time,
# so the rate reflects round-trip latency, not the server's maximum throughput.

set -u

CLIENTS="${1:-10}"
PAIRS="${2:-1000}"
HOST="${3:-127.0.0.1}"
PORT="${4:-7379}"
CLI="${PUMPKIN_CLI:-./build/debug/apps/pumpkin-cli}"
KEY="load:$$"

TMP="$(mktemp -d)"
trap 'rm -rf "$TMP"' EXIT

now() { perl -MTime::HiRes=time -e 'printf "%.3f", time'; }

requests() {  # requests <client id>: the lines one client sends
    local i
    for ((i = 0; i < PAIRS; i++)); do
        printf 'SET %s:%s:%s v%s\n' "$KEY" "$1" "$i" "$i"
        printf 'GET %s:%s:%s\n' "$KEY" "$1" "$i"
    done
}

expected() {  # expected <client id>: the replies that client must get
    local i
    for ((i = 0; i < PAIRS; i++)); do
        printf 'OK\n"v%s"\n' "$i"
    done
}

# ---- preflight --------------------------------------------------------------
if ! "$CLI" --host "$HOST" --port "$PORT" PING > /dev/null 2>&1; then
    echo "no pumpkin-server answering at $HOST:$PORT (or pumpkin-cli missing at $CLI)" >&2
    exit 2
fi

# Build every client's input first, so the timed part is only the network work.
for ((c = 0; c < CLIENTS; c++)); do
    requests "$c" > "$TMP/in-$c"
    expected "$c" > "$TMP/want-$c"
done

echo "Load: $CLIENTS clients x $PAIRS SET+GET pairs against $HOST:$PORT"

# ---- run all clients at once ------------------------------------------------
start="$(now)"
for ((c = 0; c < CLIENTS; c++)); do
    "$CLI" --host "$HOST" --port "$PORT" < "$TMP/in-$c" > "$TMP/got-$c" 2>&1 &
done
wait
end="$(now)"

# ---- verify -----------------------------------------------------------------
bad=0
for ((c = 0; c < CLIENTS; c++)); do
    if ! cmp -s "$TMP/want-$c" "$TMP/got-$c"; then
        bad=$((bad + 1))
        echo "  client $c: wrong replies; first difference:"
        diff "$TMP/want-$c" "$TMP/got-$c" | head -5 | sed 's/^/    /'
    fi
done

total=$((CLIENTS * PAIRS * 2))
awk -v n="$total" -v s="$start" -v e="$end" \
    'BEGIN { t = e - s; printf "  %d requests in %.2f s  (~%.0f req/s)\n", n, t, (t > 0 ? n / t : 0) }'

# ---- cleanup ----------------------------------------------------------------
for ((c = 0; c < CLIENTS; c++)); do
    for ((i = 0; i < PAIRS; i++)); do
        printf 'DEL %s:%s:%s\n' "$KEY" "$c" "$i"
    done
done | "$CLI" --host "$HOST" --port "$PORT" > /dev/null 2>&1

if [[ "$bad" -eq 0 ]]; then
    echo "  all $CLIENTS clients got every reply right"
else
    echo "  $bad of $CLIENTS clients got wrong replies"
    exit 1
fi
