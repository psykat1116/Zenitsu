#!/usr/bin/env bash
# test.sh — end-to-end tests for the Zenitsu server
# Usage: ./test.sh [HOST] [PORT]
#   Requires the server to already be running, or set START_SERVER=1 to auto-start.

set -euo pipefail

HOST="${1:-127.0.0.1}"
PORT="${2:-6379}"
CLI="./build/zenitsu-cli"
SERVER_BIN="./build/zenitsu"
SERVER_PID=""

PASS=0
FAIL=0
SKIP=0

# ── Colour helpers ────────────────────────────────────────────────────────────
RED='\033[0;31m'; GREEN='\033[0;32m'; YELLOW='\033[1;33m'; NC='\033[0m'
ok()   { echo -e "  ${GREEN}PASS${NC}  $1"; PASS=$((PASS+1)); }
fail() { echo -e "  ${RED}FAIL${NC}  $1\n         expected: $2\n         got:      $3"; FAIL=$((FAIL+1)); }
skip() { echo -e "  ${YELLOW}SKIP${NC}  $1"; SKIP=$((SKIP+1)); }
section() { echo -e "\n── $1 ──────────────────────────────────────────────────"; }

# ── CLI wrapper ───────────────────────────────────────────────────────────────
cmd() { "$CLI" -h "$HOST" -p "$PORT" "$@" 2>/dev/null || true; }

assert_eq() {
    local label="$1" expected="$2"
    shift 2
    local got
    got=$(cmd "$@")
    if [[ "$got" == "$expected" ]]; then ok "$label"
    else fail "$label" "$expected" "$got"; fi
}

assert_contains() {
    local label="$1" needle="$2"
    shift 2
    local got
    got=$(cmd "$@")
    if echo "$got" | grep -qF "$needle"; then ok "$label"
    else fail "$label" "*contains* $needle" "$got"; fi
}

assert_match() {
    local label="$1" pattern="$2"
    shift 2
    local got
    got=$(cmd "$@")
    if echo "$got" | grep -qE "$pattern"; then ok "$label"
    else fail "$label" "~/$pattern/" "$got"; fi
}

# ── Server lifecycle ──────────────────────────────────────────────────────────
start_server() {
    if [[ ! -f "$SERVER_BIN" ]]; then
        echo "Server binary not found at $SERVER_BIN — run 'make' first."
        exit 1
    fi
    "$SERVER_BIN" --port "$PORT" &
    SERVER_PID=$!
    sleep 0.3
    echo "Started server (PID $SERVER_PID) on port $PORT"
}

stop_server() {
    if [[ -n "$SERVER_PID" ]]; then
        kill "$SERVER_PID" 2>/dev/null || true
        wait "$SERVER_PID" 2>/dev/null || true
        echo "Stopped server (PID $SERVER_PID)"
    fi
}

check_server() {
    if ! cmd PING &>/dev/null; then
        echo -e "${RED}ERROR:${NC} Cannot reach server at $HOST:$PORT"
        echo "  Start it with: $SERVER_BIN --port $PORT"
        echo "  Or: START_SERVER=1 ./test.sh"
        exit 1
    fi
}

# ── Main ──────────────────────────────────────────────────────────────────────
if [[ ! -x "$CLI" ]]; then
    echo "Client binary not found — run 'make' first."
    exit 1
fi

if [[ "${START_SERVER:-0}" == "1" ]]; then
    start_server
    trap stop_server EXIT
fi

check_server

echo "Testing Zenitsu server at $HOST:$PORT"
echo "================================================"

# ── PING / ECHO ───────────────────────────────────────────────────────────────
section "PING / ECHO"
assert_eq   "PING"                    "PONG"              PING
assert_eq   "PING with message"       '"hello"'           PING hello
assert_eq   "ECHO"                    '"hello world"'     ECHO "hello world"

# ── SET / GET ─────────────────────────────────────────────────────────────────
section "SET / GET"
assert_eq   "SET basic"               "OK"                SET mykey myvalue
assert_eq   "GET existing key"        '"myvalue"'         GET mykey
assert_eq   "GET missing key"         "(nil)"             GET nosuchkey
assert_eq   "SET overwrites"          "OK"                SET mykey newvalue
assert_eq   "GET after overwrite"     '"newvalue"'        GET mykey
assert_eq   "SET with EX"             "OK"                SET exkey val EX 100
assert_eq   "GET key with TTL"        '"val"'             GET exkey
assert_eq   "SET with NX (new key)"   "OK"                SET nxkey abc NX
assert_eq   "SET with NX (dup fails)" "(nil)"             SET nxkey xyz NX
assert_eq   "GET NX key unchanged"    '"abc"'             GET nxkey
assert_eq   "SET with XX (exists)"    "OK"                SET nxkey updated XX
assert_eq   "GET XX updated"          '"updated"'         GET nxkey
assert_eq   "SET with XX (missing)"   "(nil)"             SET xxmissing val XX

# ── INCR ──────────────────────────────────────────────────────────────────────
section "INCR"
cmd DEL counter &>/dev/null || true
assert_eq   "INCR new key"            "(integer) 1"       INCR counter
assert_eq   "INCR existing"           "(integer) 2"       INCR counter
assert_eq   "INCR again"              "(integer) 3"       INCR counter

# ── KEYS / TYPE ───────────────────────────────────────────────────────────────
section "KEYS / TYPE"
assert_contains "KEYS *"              '"mykey"'           KEYS '*'
assert_eq   "TYPE string"             "string"            TYPE mykey

# ── LIST ──────────────────────────────────────────────────────────────────────
section "LIST (RPUSH / LPUSH / LRANGE / LLEN / LPOP)"
cmd DEL mylist &>/dev/null || true
assert_eq   "RPUSH single"            "(integer) 1"       RPUSH mylist a
assert_eq   "RPUSH multiple"          "(integer) 3"       RPUSH mylist b c
assert_eq   "LLEN"                    "(integer) 3"       LLEN mylist
assert_eq   "LRANGE all"              '1) "a"
2) "b"
3) "c"'                                                   LRANGE mylist 0 -1
assert_eq   "LPUSH single"            "(integer) 4"       LPUSH mylist z
assert_eq   "LRANGE head"             '1) "z"
2) "a"'                                                   LRANGE mylist 0 1
assert_eq   "LPOP"                    '"z"'               LPOP mylist
assert_eq   "TYPE list"               "list"              TYPE mylist

# ── SORTED SET ───────────────────────────────────────────────────────────────
section "SORTED SET (ZADD / ZRANK / ZRANGE / ZCARD / ZSCORE / ZREM)"
cmd DEL myzset &>/dev/null || true
assert_eq   "ZADD multiple"           "(integer) 3"       ZADD myzset 1 a 2 b 3 c
assert_eq   "ZCARD"                   "(integer) 3"       ZCARD myzset
assert_eq   "ZSCORE"                  '"2"'               ZSCORE myzset b
assert_eq   "ZRANK"                   "(integer) 0"       ZRANK myzset a
assert_eq   "ZRANGE"                  '1) "a"
2) "b"
3) "c"'                                                   ZRANGE myzset 0 -1
assert_eq   "ZREM"                    "(integer) 1"       ZREM myzset b
assert_eq   "ZCARD after ZREM"        "(integer) 2"       ZCARD myzset
assert_eq   "TYPE zset"               "zset"              TYPE myzset

# ── GEO ──────────────────────────────────────────────────────────────────────
section "GEO (GEOADD / GEOPOS / GEODIST)"
cmd DEL mygeo &>/dev/null || true
assert_eq   "GEOADD"                  "(integer) 2"       GEOADD mygeo 13.361389 38.115556 "Palermo" 15.087269 37.502669 "Catania"
assert_contains "GEOPOS"             "13.36"              GEOPOS mygeo Palermo
assert_match "GEODIST km"            "^\"[0-9]+\.[0-9]+\"$" GEODIST mygeo Palermo Catania km

# ── STREAM ───────────────────────────────────────────────────────────────────
section "STREAM (XADD / XRANGE / XREAD)"
cmd DEL mystream &>/dev/null || true
XADD_ID=$(cmd XADD mystream '*' field1 val1 | tr -d '"')
assert_match "XADD returns id"       '^"[0-9]+-[0-9]+"$' XADD mystream '*' field2 val2
assert_contains "XRANGE all"         "field1"            XRANGE mystream - +
assert_eq   "TYPE stream"            "stream"            TYPE mystream

# ── TRANSACTION ──────────────────────────────────────────────────────────────
section "TRANSACTION (MULTI / EXEC / DISCARD)"
# Transactions require a persistent connection; we test sequentially with the
# REPL piped in instead of one-shot mode.
MULTI_OUT=$(printf 'MULTI\nSET txkey txval\nGET txkey\nEXEC\n' \
    | "$CLI" -h "$HOST" -p "$PORT" 2>/dev/null || true)
if echo "$MULTI_OUT" | grep -q "QUEUED" && echo "$MULTI_OUT" | grep -q "txval"; then
    ok "MULTI / EXEC"
else
    fail "MULTI / EXEC" "QUEUED + txval in output" "$MULTI_OUT"
fi

DISCARD_OUT=$(printf 'MULTI\nSET willnotset x\nDISCARD\n' \
    | "$CLI" -h "$HOST" -p "$PORT" 2>/dev/null || true)
if echo "$DISCARD_OUT" | grep -q "OK"; then
    ok "DISCARD"
else
    fail "DISCARD" "OK" "$DISCARD_OUT"
fi

# ── EXPIRY (basic sanity) ─────────────────────────────────────────────────────
section "EXPIRY"
assert_eq   "SET with PX"            "OK"                SET pxkey val PX 5000
assert_eq   "GET before expiry"      '"val"'             GET pxkey

# ── BITMAP ───────────────────────────────────────────────────────────────────
section "BITMAP (SETBIT)"
# Unique key per run: the server has no DEL, so a fixed key would keep old bits.
BMKEY="bitmap_key_$$_$RANDOM"
assert_eq   "SETBIT new key"          "(integer) 0"       SETBIT "$BMKEY" 3 1
assert_eq   "SETBIT returns old 1"    "(integer) 1"       SETBIT "$BMKEY" 3 0
assert_eq   "SETBIT returns old 0"    "(integer) 0"       SETBIT "$BMKEY" 3 1
assert_eq   "SETBIT grows string"     "(integer) 0"       SETBIT "$BMKEY" 1000 1
assert_eq   "SETBIT after grow"       "(integer) 1"       SETBIT "$BMKEY" 1000 1
assert_eq   "SETBIT is a string"      "string"            TYPE "$BMKEY"
assert_eq   "SETBIT offset 0 is MSB"  "(integer) 0"       SETBIT "${BMKEY}_msb" 1 1
assert_eq   "SETBIT MSB byte value"   '"@"'               GET "${BMKEY}_msb"
cmd SET "${BMKEY}_str" a &>/dev/null   # 'a' = 0x61 = 01100001
assert_eq   "SETBIT on SET string"    "(integer) 1"       SETBIT "${BMKEY}_str" 1 1
assert_eq   "SETBIT clears bit"       "(integer) 1"       SETBIT "${BMKEY}_str" 2 0
assert_eq   "GET after SETBIT"        '"A"'               GET "${BMKEY}_str"
assert_contains "SETBIT bad value"    "bit is not an integer"        SETBIT "$BMKEY" 0 2
assert_contains "SETBIT bad offset"   "bit offset is not an integer" SETBIT "$BMKEY" -1 1
assert_contains "SETBIT offset > 2^32-1" "bit offset is not an integer" SETBIT "$BMKEY" 4294967296 1
assert_contains "SETBIT wrong arity"  "wrong number of arguments"    SETBIT "$BMKEY" 0

# ── CONFIG ───────────────────────────────────────────────────────────────────
section "CONFIG"
assert_contains "CONFIG GET maxmemory" "maxmemory"       CONFIG GET maxmemory
assert_contains "CONFIG GET save"      "save"            CONFIG GET save

# ── INFO ─────────────────────────────────────────────────────────────────────
section "INFO"
assert_contains "INFO replication"   "role:"             INFO replication

# ── Cleanup ───────────────────────────────────────────────────────────────────
cmd DEL mykey nxkey exkey pxkey counter mylist myzset mygeo mystream txkey willnotset &>/dev/null || true

# ── Summary ───────────────────────────────────────────────────────────────────
echo ""
echo "================================================"
echo -e "Results: ${GREEN}${PASS} passed${NC}  ${RED}${FAIL} failed${NC}  ${YELLOW}${SKIP} skipped${NC}"
echo "================================================"

[[ $FAIL -eq 0 ]]
