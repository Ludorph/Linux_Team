#!/usr/bin/env bash
# myvcs CLI 통합 시나리오: init -> watch -> status -> commit(잠금) -> restore/undo -> diff -> log
set -euo pipefail

BIN="$(cd "$(dirname "$0")/.." && pwd)/myvcs"
WORK="$(mktemp -d /tmp/myvcs-cli-XXXXXX)"
WATCH_PID=""

cleanup() {
	if [ -n "$WATCH_PID" ] && kill -0 "$WATCH_PID" 2>/dev/null; then
		kill -KILL "$WATCH_PID" 2>/dev/null || true
		wait "$WATCH_PID" 2>/dev/null || true
	fi
	cd /
	rm -rf "$WORK"
}
trap cleanup EXIT

fail() {
	echo "FAIL: $1 — got: ${2:-}"
	exit 1
}

# expect_contains <what> <output> <needle>
expect_contains() {
	case "$2" in
		*"$3"*) ;;
		*) fail "$1 (expected to contain '$3')" "$2" ;;
	esac
}

[ -x "$BIN" ] || fail "binary not built: $BIN" "missing"

cd "$WORK"

# 1. init
printf 'v1' > a.c
out=$("$BIN" init 2>&1) || fail "init" "$out"
expect_contains "init" "$out" "c0"

# 2. watch + 변경 두 개
"$BIN" watch > "$WORK/watch.out" 2>&1 &
WATCH_PID=$!
sleep 0.5
printf 'v2' > a.c
mkdir sub
echo x > sub/b.c
sleep 1

# 3. status
out=$("$BIN" status 2>&1) || fail "status" "$out"
expect_contains "status M a.c" "$out" "M a.c"
expect_contains "status A sub/b.c" "$out" "A sub/b.c"

# 4. watch 가 살아 있는 동안 commit 은 잠금으로 실패
kill -0 "$WATCH_PID" 2>/dev/null || fail "watcher died early" "$(cat "$WORK/watch.out")"
out=$("$BIN" commit -m t 2>&1) && rc=0 || rc=$?
[ "$rc" -eq 1 ] || fail "commit while watching should exit 1 (rc=$rc)" "$out"
expect_contains "commit lock message" "$out" "다른 myvcs가"

# 5. SIGINT 로 watch 종료 후 commit
kill -INT "$WATCH_PID"
wait "$WATCH_PID" && rc=0 || rc=$?
WATCH_PID=""
[ "$rc" -eq 0 ] || fail "watch exit code after SIGINT (rc=$rc)" "$(cat "$WORK/watch.out")"
expect_contains "watch stop message" "$(cat "$WORK/watch.out")" "감시를 멈췄어요"
out=$("$BIN" commit -m "두 번째" 2>&1) || fail "commit" "$out"
expect_contains "commit" "$out" "커밋했어요: c1"

# 6. status 깨끗함
out=$("$BIN" status 2>&1) || fail "status after commit" "$out"
expect_contains "status clean" "$out" "변경사항이 모두 커밋됐어요"

# 7. restore 와 되돌리기
out=$("$BIN" restore a.c 1 2>&1) || fail "restore a.c 1" "$out"
[ "$(cat a.c)" = "v1" ] || fail "a.c should be v1 after restore" "$(cat a.c)"
if [[ "$out" =~ ([0-9]+)[^0-9]*$ ]]; then
	backup="${BASH_REMATCH[1]}"
else
	fail "backup seq not found in restore output" "$out"
fi
out=$("$BIN" restore a.c "$backup" 2>&1) || fail "restore a.c $backup (undo)" "$out"
[ "$(cat a.c)" = "v2" ] || fail "a.c should be v2 after undo" "$(cat a.c)"

# 8. diff 와 log
out=$("$BIN" diff 1 2>&1) || fail "diff 1" "$out"
expect_contains "diff 1" "$out" "+v1"
out=$("$BIN" log 2>&1) || fail "log" "$out"
l1=$(printf '%s\n' "$out" | grep -n '^c1' | head -n 1 | cut -d: -f1 || true)
l0=$(printf '%s\n' "$out" | grep -n '^c0' | head -n 1 | cut -d: -f1 || true)
[ -n "$l1" ] || fail "log has no line starting with c1" "$out"
[ -n "$l0" ] || fail "log has no line starting with c0" "$out"
[ "$l1" -lt "$l0" ] || fail "c1 should be above c0 in log" "$out"

echo "cli_test: OK"
