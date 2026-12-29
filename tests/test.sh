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
assert_exit_code "Error on negative -A context" 1 "$BIN" -A -1 "test"
assert_exit_code "Error on negative -B context" 1 "$BIN" -B -1 "test"
assert_exit_code "Error on negative -C context" 1 "$BIN" -C -1 "test"
assert_exit_code "Error on empty delimiter (-d '')" 1 "$BIN" -d "" "test"
assert_exit_code "Error on empty pattern (-e '')" 1 "$BIN" -e ""

# Test 12: Context after (-A) with line numbers
out=$(echo -e "line1\napple\nline3\nline4" | "$BIN" -n -A 2 -t 1.0 "apple")
expected=$'2:apple\n3-line3\n4-line4'
assert_eq "After context (-A 2 -n)" "$expected" "$out"

# Test 13: Context before (-B) with line numbers
out=$(echo -e "line1\nline2\napple\nline4" | "$BIN" -n -B 2 -t 1.0 "apple")
expected=$'1-line1\n2-line2\n3:apple'
assert_eq "Before context (-B 2 -n)" "$expected" "$out"

# Test 14: Combined context (-C) with multiple matches and '--' separator
out=$(echo -e "a\nb\napple\nc\nd\nappl\ne" | "$BIN" -n -C 1 -t 0.7 "apple")
expected=$'2-b\n3:apple\n4-c\n--\n5-d\n6:appl\n7-e'
assert_eq "Combined context (-C 1 -n) with separator" "$expected" "$out"

# Test 15: Context override (-C followed by -A)
out=$(echo -e "l1\nl2\napple\nl4\nl5" | "$BIN" -n -C 1 -A 2 -t 1.0 "apple")
expected=$'2-l2\n3:apple\n4-l4\n5-l5'
assert_eq "Context override (-C 1 -A 2 -n)" "$expected" "$out"

# Test 16: JSONL output (-J) from stdin with context
out=$(echo -e "before\napple\nafter" | "$BIN" -J -C 1 -t 1.0 "apple")
expected='{"file":"-","line":2,"similarity":1.0000,"query":"apple","text":"apple","before":[{"line":1,"text":"before"}],"after":[{"line":3,"text":"after"}]}'
assert_eq "JSONL output (-J -C 1) from stdin" "$expected" "$out"

# Test 17: JSONL output (-J) from file (-f) with word match (-w)
echo "hello everyone" > "$TMP_DIR/word.txt"
out=$("$BIN" -f "$TMP_DIR/word.txt" -J -w -t 0.3 "eve")
expected="{\"file\":\"$TMP_DIR/word.txt\",\"line\":1,\"col\":7,\"word\":2,\"similarity\":0.3750,\"query\":\"eve\",\"text\":\"hello everyone\",\"before\":[],\"after\":[]}"
assert_eq "JSONL output (-J -w -f)" "$expected" "$out"

# Test 18: JSONL escaping for quotes, backslashes, and tabs
out=$(printf 'say "hi" \\ \t\n' | "$BIN" -J -t 1.0 $'say "hi" \\ \t')
expected='{"file":"-","line":1,"similarity":1.0000,"query":"say \"hi\" \\ \t","text":"say \"hi\" \\ \t","before":[],"after":[]}'
assert_eq "JSONL escaping (-J)" "$expected" "$out"

# Test 19: Multiple files with filename prefix (-n)
echo -e "foo\napple" > "$TMP_DIR/m1.txt"
echo -e "aple\nbar" > "$TMP_DIR/m2.txt"
out=$("$BIN" -n -t 0.7 "apple" "$TMP_DIR/m1.txt" "$TMP_DIR/m2.txt")
expected="$TMP_DIR/m1.txt:2:apple"$'\n'"$TMP_DIR/m2.txt:1:aple"
assert_eq "Multiple files with filename prefix (-n)" "$expected" "$out"

# Test 20: Multiple files with JSONL output (-J)
out=$("$BIN" -J -t 0.7 "apple" "$TMP_DIR/m1.txt" "$TMP_DIR/m2.txt")
expected="{\"file\":\"$TMP_DIR/m1.txt\",\"line\":2,\"similarity\":1.0000,\"query\":\"apple\",\"text\":\"apple\",\"before\":[],\"after\":[]}"$'\n'"{\"file\":\"$TMP_DIR/m2.txt\",\"line\":1,\"similarity\":0.8000,\"query\":\"apple\",\"text\":\"aple\",\"before\":[],\"after\":[]}"
assert_eq "Multiple files with JSONL output (-J)" "$expected" "$out"

# Test 21: Single ASCII delimiter (-d ",") for CSV matching
out=$(echo "1,aple,100" | "$BIN" -d "," -n -t 0.7 "apple")
assert_eq "Single delimiter CSV (-d ',' -n)" "1:3:2:1,aple,100" "$out"

# Test 22: Tab delimiter (-d '\t') for TSV matching with JSONL
out=$(printf "id\taple\t100\n" | "$BIN" -d '\t' -J -t 0.7 "apple")
expected='{"file":"-","line":1,"col":4,"word":2,"similarity":0.8000,"query":"apple","text":"id\taple\t100","before":[],"after":[]}'
assert_eq "Tab delimiter TSV (-d '\t' -J)" "$expected" "$out"

# Test 23: Multiple UTF-8 delimiters for Japanese particle splitting (byte mode)
out=$(echo "本日は株会社EXAMPLEの担当者と会議で会った。" | "$BIN" -d "、" -d "。" -d "は" -d "の" -d "と" -d "で" -J -t 0.3 "株式会社")
expected='{"file":"-","line":1,"col":10,"word":2,"similarity":0.3750,"query":"株式会社","text":"本日は株会社EXAMPLEの担当者と会議で会った。","before":[],"after":[]}'
assert_eq "Multiple UTF-8 delimiters (-d repeatable -J)" "$expected" "$out"

# Test 24: Multi-character delimiter (-d "::")
out=$(echo "alpha::aple::gamma" | "$BIN" -d "::" -n -t 0.7 "apple")
assert_eq "Multi-character delimiter (-d '::' -n)" "1:8:2:alpha::aple::gamma" "$out"

# Test 25: Multiple patterns (-e) with Japanese corporate variants and JSONL
out=$(printf "株式会社 サンプル\n(株) テスト\n関係ない行\n" | "$BIN" -e "株式会社" -e "(株)" -d " " -J -t 0.8)
expected='{"file":"-","line":2,"col":1,"word":1,"similarity":1.0000,"query":"(株)","text":"(株) テスト","before":[],"after":[]}'$'\n''{"file":"-","line":1,"col":1,"word":1,"similarity":1.0000,"query":"株式会社","text":"株式会社 サンプル","before":[],"after":[]}'
assert_eq "Multiple patterns (-e) Japanese variants (-J)" "$expected" "$out"

# Test 26: Multiple patterns (-e) treat positional args as input files
echo -e "所在地\nother" > "$TMP_DIR/e1.txt"
echo -e "none\nAddress" > "$TMP_DIR/e2.txt"
out=$("$BIN" -e "所在地" -e "Address" -n -t 1.0 "$TMP_DIR/e1.txt" "$TMP_DIR/e2.txt")
expected="$TMP_DIR/e1.txt:1:所在地"$'\n'"$TMP_DIR/e2.txt:2:Address"
assert_eq "Multiple patterns (-e) with positional files (-n)" "$expected" "$out"

# Test 27: UTF-8 mode (-u) prevents false byte-prefix matches on distinct characters
out=$(printf "あ\nい\n" | "$BIN" -u -t 0.6 "あ")
assert_eq "UTF-8 mode (-u) code point distance filters false byte match" "あ" "$out"

# Test 28: UTF-8 mode (-u -w -n) outputs character-based column coordinates
out=$(echo "挨拶 株式会社 営業部" | "$BIN" -u -w -n -t 0.7 "株式会杜")
assert_eq "UTF-8 mode (-u -w -n) character column offset" "1:4:2:挨拶 株式会社 営業部" "$out"

# Test 29: UTF-8 mode (-u -d -J) with Japanese delimiters outputs character col and code point similarity
out=$(echo "本日は株会社の担当者と会った。" | "$BIN" -u -d "は" -d "の" -d "と" -d "。" -J -t 0.7 "株式会社")
expected='{"file":"-","line":1,"col":4,"word":2,"similarity":0.7500,"query":"株式会社","text":"本日は株会社の担当者と会った。","before":[],"after":[]}'
assert_eq "UTF-8 mode (-u -d -J) character col and similarity" "$expected" "$out"

# Test 30: UTF-8 mode (-u) safely handles corrupted/non-UTF-8 bytes without crashing
out=$(printf "\xff\xfeinvalid\n株式会社\n" | "$BIN" -u -t 1.0 "株式会社")
assert_eq "UTF-8 mode (-u) fallback on invalid byte sequence" "株式会社" "$out"

echo "================================="
echo -e "Results: ${GREEN}$PASSED passed${NC}, ${RED}$FAILED failed${NC}"

if (( FAILED > 0 )); then
    exit 1
fi