#!/usr/bin/env bash
set -u

BIN="./build/fzgrep"
TMP_DIR=$(mktemp -d)
trap 'rm -rf "$TMP_DIR"' EXIT

RED='\033[0;31m'
GREEN='\033[0;32m'
NC='\033[0m'

PASSED=0
FAILED=0

assert_eq() {
    local test_name="$1"
    local expected="$2"
    local actual="$3"

    if [[ "$expected" == "$actual" ]]; then
        echo -e "[ ${GREEN}PASS${NC} ] $test_name"
        ((PASSED++))
    else
        echo -e "[ ${RED}FAIL${NC} ] $test_name"
        echo "  Expected: $(echo -n "$expected" | tr '\n' ' ')"
        echo "  Actual:   $(echo -n "$actual" | tr '\n' ' ')"
        ((FAILED++))
    fi
}

assert_exit_code() {
    local test_name="$1"
    local expected_code="$2"
    shift 2
    "$@" >/dev/null 2>&1
    local actual_code=$?

    if [[ "$expected_code" -eq "$actual_code" ]]; then
        echo -e "[ ${GREEN}PASS${NC} ] $test_name"
        ((PASSED++))
    else
        echo -e "[ ${RED}FAIL${NC} ] $test_name (Expected exit $expected_code, got $actual_code)"
        ((FAILED++))
    fi
}

if [[ ! -x "$BIN" ]]; then
    echo "Binary $BIN not found. Run 'make' first." >&2
    exit 1
fi

echo "=== Running fzgrep Test Suite ==="

# Test 1: Exact match
out=$(echo -e "apple\nbanana\norange" | "$BIN" -t 1.0 "apple")
assert_eq "Exact match" "apple" "$out"

# Test 2: Fuzzy match line-level
out=$(echo -e "aple\nbanana\napplication" | "$BIN" -t 0.7 "apple")
assert_eq "Fuzzy match line" "aple" "$out"

# Test 3: Threshold filtering
out=$(echo -e "apple\nbanana" | "$BIN" -t 0.8 "orange")
assert_eq "Threshold filtering (none match)" "" "$out"

# Test 4: Similarity score output (-s) & deterministic sorting
out=$(echo -e "aple\nappl" | "$BIN" -s -t 0.7 "apple")
expected=$'0.80\taple\n0.80\tappl'
assert_eq "Score prefix and sort (-s)" "$expected" "$out"

# Test 5: Word match mode (-w without -n outputs clean line)
out=$(echo "hello everyone" | "$BIN" -w -t 0.3 "eve")
assert_eq "Word match mode (-w)" "hello everyone" "$out"

# Test 6: Word match mode disabled should not match
out=$(echo "hello everyone" | "$BIN" -t 0.3 "eve")
assert_eq "Line match mode excludes short query without -w" "" "$out"

# Test 7: Standard line numbering (-n)
out=$(echo -e "first\nsecond\nappl" | "$BIN" -n -t 0.7 "apple")
assert_eq "Standard line number (-n)" "3:appl" "$out"

# Test 8: Word match mode with line/col/word coordinates (-w -n)
out=$(echo "hello everyone" | "$BIN" -w -n -t 0.3 "eve")
assert_eq "Word match coordinates (-w -n)" "1:7:2:hello everyone" "$out"

# Test 9: File input (-f) with tie-breaker sorting
echo -e "baz\nbar\nfoo" > "$TMP_DIR/input.txt"
out=$("$BIN" -f "$TMP_DIR/input.txt" -s -t 0.6 "baq")
expected=$'0.67\tbar\n0.67\tbaz'
assert_eq "File input (-f) with deterministic sorting" "$expected" "$out"

# Test 10: Multi-thread execution (-j) across chunk boundaries
out=$(seq -f "item_%05g" 1 20000 | "$BIN" -j 4 -t 1.0 "item_12345")
assert_eq "Multi-thread execution (-j 4)" "item_12345" "$out"

# Test 11: Invalid arguments
assert_exit_code "Error on invalid threshold (>1.0)" 1 "$BIN" -t 1.5 "test"
assert_exit_code "Error on invalid thread count (<=0)" 1 "$BIN" -j 0 "test"

echo "================================="
echo -e "Results: ${GREEN}$PASSED passed${NC}, ${RED}$FAILED failed${NC}"

if (( FAILED > 0 )); then
    exit 1
fi
