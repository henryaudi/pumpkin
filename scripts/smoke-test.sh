#!/usr/bin/env bash
#
# smoke-test.sh - functional checks against a running pumpkin-server.
#
# Usage:   scripts/smoke-test.sh [host] [port]
# Env:     PUMPKIN_CLI  path to pumpkin-cli (default ./build/debug/apps/pumpkin-cli)
# Exit:    0 all passed, 1 some failed, 2 server not reachable

set -u

HOST="${1:-127.0.0.1}"
PORT="${2:-7379}"
CLI="${PUMPKIN_CLI:-./build/debug/apps/pumpkin-cli}"
KEY="smoke:$$"  # unique to this run, so we never touch real data

pass=0
fail=0

report() {  # report <description> <expected> <actual>
    if [[ "$3" == "$2" ]]; then
        pass=$((pass + 1))
        printf '  ok    %s\n' "$1"
    else
        fail=$((fail + 1))
        printf '  FAIL  %s\n' "$1"
        printf '        expected: %s\n' "$2" | sed '2,$s/^/                  /'
        printf '        actual:   %s\n' "$3" | sed '2,$s/^/                  /'
    fi
}

check() {  # check <description> <expected> <request words...>
    local desc="$1" expected="$2"
    shift 2
    report "$desc" "$expected" "$("$CLI" --host "$HOST" --port "$PORT" "$@" 2>&1)"
}

check_pipe() {  # check_pipe <description> <expected> <lines, \n separated>
    report "$1" "$2" "$(printf '%b' "$3" | "$CLI" --host "$HOST" --port "$PORT" 2>&1)"
}

check_wire() {  # check_wire <description> <expected> <raw bytes, \r\n allowed>
    report "$1" "$2" "$(printf '%b' "$3" | nc -w 1 "$HOST" "$PORT")"
}

# ---- preflight --------------------------------------------------------------
if [[ ! -x "$CLI" ]]; then
    echo "pumpkin-cli not found at $CLI (build first, or set PUMPKIN_CLI)" >&2
    exit 2
fi
if ! "$CLI" --host "$HOST" --port "$PORT" PING > /dev/null 2>&1; then
    echo "no pumpkin-server answering at $HOST:$PORT" >&2
    exit 2
fi
echo "Testing pumpkin-server at $HOST:$PORT (keys: $KEY:*)"

# ---- PING -------------------------------------------------------------------
echo "PING"
check "PING replies PONG"                  "PONG"                              PING
check "request name is case-insensitive"   "PONG"                              ping
check "PING with an argument is rejected"  "(error) PING takes no arguments"   PING extra

# ---- SET / GET --------------------------------------------------------------
echo "SET / GET"
check "SET stores a value"                 "OK"            SET "$KEY:name" pumpkin
check "GET returns it"                     '"pumpkin"'     GET "$KEY:name"
check "SET overwrites"                     "OK"            SET "$KEY:name" squash
check "GET sees the new value"             '"squash"'      GET "$KEY:name"
check "GET on a missing key"               "(nil)"         GET "$KEY:missing"
check "keys are case-sensitive"            "(nil)"         GET "$KEY:NAME"
check "SET with several pairs"             "OK"            SET "$KEY:a" 1 "$KEY:b" 2
check "first pair stored"                  '"1"'           GET "$KEY:a"
check "second pair stored"                 '"2"'           GET "$KEY:b"
check "SET with a key only is rejected"    "(error) SET takes key value pairs"     SET "$KEY:x"
check "SET with no args is rejected"       "(error) SET takes key value pairs"     SET
check "GET with no args is rejected"       "(error) GET takes exactly one argument" GET
check "GET with two keys is rejected"      "(error) GET takes exactly one argument" GET "$KEY:a" "$KEY:b"

# ---- DEL --------------------------------------------------------------------
echo "DEL"
check "DEL an existing key"                "(integer) 1"   DEL "$KEY:name"
check "DEL it again"                       "(integer) 0"   DEL "$KEY:name"
check "GET after DEL"                      "(nil)"         GET "$KEY:name"
check "DEL with two keys is rejected"      "(error) DEL takes exactly one argument" DEL "$KEY:a" "$KEY:b"

# ---- client-side errors and exit codes --------------------------------------
echo "CLI"
check "unknown request (caught by the CLI)" "(error) Unknown request: 'FOO'" FOO
"$CLI" --host "$HOST" --port 1 PING > /dev/null 2>&1
report "exit code 1 when the server is unreachable" "1" "$?"
"$CLI" --host "$HOST" --port "$PORT" PING > /dev/null 2>&1
report "exit code 0 on success" "0" "$?"

# ---- one connection, many requests (piped CLI) ------------------------------
echo "Piped session"
check_pipe "several requests on one connection" \
    $'OK\n"1"\n(integer) 1\n(nil)\nPONG' \
    "SET $KEY:p 1\nGET $KEY:p\nDEL $KEY:p\nGET $KEY:p\nPING\n"
check_pipe "blank lines are skipped" \
    $'PONG\nPONG' \
    "PING\n\n   \nPING\n"

# ---- raw wire format (nc, no CLI) -------------------------------------------
echo "Wire format"
check_wire "raw replies: OK / VALUE / INT / NIL / PONG" \
    $'OK\nVALUE v1\nINT 1\nNIL\nPONG' \
    "SET $KEY:w v1\nGET $KEY:w\nDEL $KEY:w\nGET $KEY:w\nPING\n"
check_wire "\\r\\n line endings are accepted" \
    $'PONG\nOK\nVALUE x' \
    "PING\r\nSET $KEY:crlf x\r\nGET $KEY:crlf\r\n"
check_wire "server rejects an unknown request" \
    "ERR Unknown request: 'FOO'" \
    "FOO\n"

# ---- cleanup ----------------------------------------------------------------
for k in a b crlf; do
    "$CLI" --host "$HOST" --port "$PORT" DEL "$KEY:$k" > /dev/null 2>&1
done

echo
echo "passed: $pass  failed: $fail"
[[ "$fail" -eq 0 ]]
