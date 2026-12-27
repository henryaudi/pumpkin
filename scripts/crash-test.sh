#!/usr/bin/env bash
#
# crash-test.sh - kills pumpkin-server while clients write, then checks what it recovers.
#
# Usage:   scripts/crash-test.sh [rounds] [clients] [port]
# Env:     PUMPKIN_BIN  directory with pumpkin-server and pumpkin-cli (default ./build/debug/apps)
# Exit:    0 nothing lost, 1 wrong data after a crash, 2 could not run
#
# Starts its own server on a temporary directory, so it never touches real data. It covers a
# crash of the server, not a power cut: the OS still writes out what the server gave it.

set -u

ROUNDS="${1:-5}"
CLIENTS="${2:-4}"
PORT="${3:-7399}"
BIN="${PUMPKIN_BIN:-./build/debug/apps}"
REQUESTS=50000  # per client and round: more than a client can finish before the kill
KEYS=100        # per client: few keys, so they are overwritten and deleted many times

TMP="$(mktemp -d)"
SERVER_PID=""
bad=0
trap '[[ -n "$SERVER_PID" ]] && kill -9 "$SERVER_PID" 2> /dev/null; rm -rf "$TMP"' EXIT

cli() { "$BIN/pumpkin-cli" --port "$PORT" "$@" 2> /dev/null; }

start_server() {  # start_server <data directory> <fsync mode>
    local i
    "$BIN/pumpkin-server" --port "$PORT" --dir "$1" --fsync "$2" --loglevel warn \
        > /dev/null 2>> "$TMP/server.log" &
    SERVER_PID=$!
    for ((i = 0; i < 100; i++)); do
        cli PING > /dev/null && return
        kill -0 "$SERVER_PID" 2> /dev/null || break
        sleep 0.1
    done
    echo "the server did not start:" >&2
    cat "$TMP/server.log" >&2
    exit 2
}

stop_server() {  # stop_server <signal>
    kill "-$1" "$SERVER_PID"
    wait "$SERVER_PID" 2> /dev/null
    SERVER_PID=""
}

requests() {  # requests <round> <client>: SETs, with a DEL every 5th line
    awk -v p="$1:$2" -v n="$REQUESTS" -v k="$KEYS" 'BEGIN {
        for (i = 1; i <= n; i++) {
            if (i % 5 == 0) print "DEL " p ":" (i * 7 + 1) % k  # a key set earlier
            else            print "SET " p ":" i % k " v" i
        }
    }'
}

state_after() {  # state_after <count> <file>: every key once the first <count> requests have run
    awk -v n="$1" -v k="$KEYS" '
        NR == 1 { split($2, part, ":"); p = part[1] ":" part[2] }
        NR > n  { exit }
        $1 == "SET" { value[$2] = $3 }
        $1 == "DEL" { delete value[$2] }
        END {
            for (i = 0; i < k; i++) {
                key = p ":" i
                print key, ((key in value) ? "\"" value[key] "\"" : "(nil)")
            }
        }' "$2"
}

state_on_server() {  # state_on_server <round> <client>: the same list, read with GET
    local i
    for ((i = 0; i < KEYS; i++)); do echo "$1:$2:$i"; done > "$TMP/keys"
    sed 's/^/GET /' "$TMP/keys" | cli | paste -d ' ' "$TMP/keys" -
}

check_client() {  # check_client <round> <client> <number of confirmed requests>
    # The request running at the kill may or may not be saved, so two states are right
    state_after "$3" "$TMP/in-$1-$2" > "$TMP/want"
    state_after "$(($3 + 1))" "$TMP/in-$1-$2" > "$TMP/want-next"
    state_on_server "$1" "$2" > "$TMP/got"
    if ! cmp -s "$TMP/want" "$TMP/got" && ! cmp -s "$TMP/want-next" "$TMP/got"; then
        bad=$((bad + 1))
        echo "  FAIL  round $1, client $2: wrong data after $3 confirmed requests"
        diff "$TMP/want" "$TMP/got" | head -5 | sed 's/^/          /'
    fi
}

crash_rounds() {  # crash_rounds <fsync mode>
    local dir="$TMP/data-$1" round r c confirmed total=0 before=$bad
    mkdir "$dir"
    for ((round = 1; round <= ROUNDS; round++)); do
        for ((c = 0; c < CLIENTS; c++)); do requests "$round" "$c" > "$TMP/in-$round-$c"; done

        # Kill the server while every client is writing
        start_server "$dir" "$1"
        local pids=()
        for ((c = 0; c < CLIENTS; c++)); do
            cli < "$TMP/in-$round-$c" > "$TMP/out-$round-$c" &
            pids+=($!)
        done
        sleep "0.$((RANDOM % 7 + 2))"
        stop_server KILL
        wait "${pids[@]}"

        # Restart, and check this round and every round before it
        start_server "$dir" "$1"
        for ((r = 1; r <= round; r++)); do
            for ((c = 0; c < CLIENTS; c++)); do
                confirmed="$(grep -cE '^(OK|\(integer\) [01])$' "$TMP/out-$r-$c")"
                [[ "$r" -eq "$round" ]] && total=$((total + confirmed))
                if [[ "$confirmed" -eq 0 || "$confirmed" -eq "$REQUESTS" ]]; then
                    echo "client $c was not writing when the server was killed; try again" >&2
                    exit 2
                fi
                check_client "$r" "$c" "$confirmed"
            done
        done
        stop_server TERM
    done
    [[ "$bad" -eq "$before" ]] &&
        echo "  ok    --fsync $1: $ROUNDS crashes, $total confirmed requests, none lost"
}

cut_off_write() {  # the last record is half written, as if the server died in the middle of it
    local dir="$TMP/data-cut" log="$TMP/data-cut/pumpkin.wal" size got
    mkdir "$dir"
    start_server "$dir" always
    cli SET first 1 > /dev/null
    cli SET second 2 > /dev/null
    stop_server TERM
    size="$(wc -c < "$log")"
    head -c "$((size - 3))" "$log" > "$TMP/cut" && cat "$TMP/cut" > "$log"

    start_server "$dir" always
    got="$(printf 'GET first\nGET second\nSET third 3\n' | cli | tr '\n' ' ')"
    stop_server TERM
    start_server "$dir" always  # the log must still be good after the repair
    got+="$(printf 'GET first\nGET third\n' | cli | tr '\n' ' ')"
    stop_server TERM

    if [[ "$got" == '"1" (nil) OK "1" "3" ' ]]; then
        echo "  ok    a half-written record is dropped, the rest is kept"
    else
        bad=$((bad + 1))
        echo "  FAIL  a half-written record: got $got"
    fi
}

# ---- preflight --------------------------------------------------------------
if [[ ! -x "$BIN/pumpkin-server" || ! -x "$BIN/pumpkin-cli" ]]; then
    echo "pumpkin-server or pumpkin-cli not found in $BIN (build first, or set PUMPKIN_BIN)" >&2
    exit 2
fi
if cli PING > /dev/null; then
    echo "port $PORT is already in use; pass another one" >&2
    exit 2
fi

echo "Crash test: $CLIENTS clients, $ROUNDS crashes per sync mode, port $PORT"
for mode in always everysec no; do
    crash_rounds "$mode"
done
cut_off_write

echo
if [[ "$bad" -eq 0 ]]; then
    echo "passed"
else
    echo "failed: $bad"
    exit 1
fi
