#!/bin/sh
# Genesis negative controls (Crew GE, 2026-12-11; Gizmo Consolidated
# Disposition F-03): the injected detachment faults of
# genesis/tests/faults/ are PERMANENT negative controls for the
# gradient battery. This script, for each fault:
#
#   1. copies this source tree to a sacrificial scratch directory
#      (the real tree and build are never touched),
#   2. applies the fault to genesis/src/gen_backward.c there,
#   3. rebuilds test_genesis (the charter S5 battery) and
#      test_genesis_grad (the strengthened GE battery),
#   4. runs both, and records whether each battery caught the fault.
#
# The control PASSES only if the strengthened battery fails on every
# fault AND the specific discriminating check named for that fault is
# among the failures. The charter battery's result is reported for
# the record; it is not gated (F-03 exists because it misses most of
# these). The unfaulted tree must pass both batteries first, or the
# controls prove nothing and the script fails.
#
# Usage: run_negative_controls.sh [source-root]
#   source-root defaults to the repository root relative to this
#   script. Set GENESIS_NC_KEEP=1 to keep the scratch directory.
set -u

SCRIPT_DIR=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
SRC=${1:-$(CDPATH= cd -- "$SCRIPT_DIR/../.." && pwd)}
FAULTS_DIR="$SRC/genesis/tests/faults"
JOBS=$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 2)

WORK=$(mktemp -d "${TMPDIR:-/tmp}/genesis-nc.XXXXXX") || exit 1
mkdir -p "$WORK/src" "$WORK/tmp" "$WORK/logs"

echo "negative controls: copying $SRC to scratch"
(cd "$SRC" && tar cf - --exclude='./.git' --exclude='./build' \
    --exclude='./build-*' .) | (cd "$WORK/src" && tar xf -) || exit 1

cmake -S "$WORK/src" -B "$WORK/build" -DCMAKE_BUILD_TYPE=Release \
      -DMJ_GENESIS=ON > "$WORK/logs/configure.log" 2>&1 || {
    echo "negative controls: configure failed (see $WORK/logs/configure.log)"
    exit 1
}

build_batteries() {
    cmake --build "$WORK/build" -j "$JOBS" \
          --target test_genesis test_genesis_grad \
          > "$WORK/logs/build-$1.log" 2>&1
}

run_battery() { # $1 = binary name, $2 = log tag; echoes exit code
    MJ_TEST_TMP="$WORK/tmp" "$WORK/build/$1" > "$WORK/logs/$2.log" 2>&1
    echo $?
}

fail_count() { # $1 = log file; echoes "N failures" count or "?"
    sed -n 's/.*: [0-9]* checks, \([0-9]*\) failures.*/\1/p' "$1" | tail -1
}

echo "negative controls: building the unfaulted tree"
build_batteries clean || {
    echo "negative controls: unfaulted build failed"
    exit 1
}
OLD_CLEAN=$(run_battery test_genesis clean-old)
NEW_CLEAN=$(run_battery test_genesis_grad clean-new)
echo "unfaulted: charter battery exit $OLD_CLEAN, GE battery exit $NEW_CLEAN"
if [ "$OLD_CLEAN" != "0" ] || [ "$NEW_CLEAN" != "0" ]; then
    echo "negative controls: FAIL - the unfaulted tree does not pass;"
    echo "  fault-injection results would prove nothing."
    exit 1
fi

# fault-id | patch file | discriminating check the GE battery must report
CASES="
fault-a|fault-a.patch|GE P5b/P9 grad thetaL norm floor
fault-b|fault-b.patch|GE P5 writer A_L block 3 norm floor
fault-c|fault-c.patch|GE P6 reader P_WL block 0 norm floor
fault-d|fault-d.patch|GE scale-aware FD
fault-e|fault-e.patch|GE P5b/P9 grad thetaR norm floor
"

GATE=0
printf '%-8s %-22s %-22s %s\n' "fault" "charter battery" "GE battery" \
    "discriminating check"
echo "$CASES" | while IFS='|' read -r id patch expect; do
    [ -n "$id" ] || continue
    patch -d "$WORK/src" -p1 --no-backup-if-mismatch \
          < "$FAULTS_DIR/$patch" > "$WORK/logs/$id-apply.log" 2>&1 || {
        echo "$id: PATCH DID NOT APPLY (see $id-apply.log)"
        echo "GATE-FAIL $id patch"
        continue
    }
    if ! build_batteries "$id"; then
        echo "$id: FAULTED BUILD FAILED (see build-$id.log)"
        echo "GATE-FAIL $id build"
        patch -d "$WORK/src" -p1 -R --no-backup-if-mismatch \
              < "$FAULTS_DIR/$patch" > /dev/null 2>&1
        continue
    fi
    OLDX=$(run_battery test_genesis "$id-old")
    NEWX=$(run_battery test_genesis_grad "$id-new")
    OLDF=$(fail_count "$WORK/logs/$id-old.log")
    NEWF=$(fail_count "$WORK/logs/$id-new.log")
    if grep -Fq "$expect" "$WORK/logs/$id-new.log"; then
        DISC="caught: $expect"
    else
        DISC="MISSING: $expect"
    fi
    printf '%-8s %-22s %-22s %s\n' "$id" \
        "exit $OLDX, ${OLDF:-?} failures" \
        "exit $NEWX, ${NEWF:-?} failures" "$DISC"
    if [ "$NEWX" = "0" ] || [ "$DISC" != "caught: $expect" ]; then
        echo "GATE-FAIL $id"
    fi
    echo "-- $id: GE battery failures --"
    grep '^FAIL' "$WORK/logs/$id-new.log" | sed 's/^/   /'
    patch -d "$WORK/src" -p1 -R --no-backup-if-mismatch \
          < "$FAULTS_DIR/$patch" > /dev/null 2>&1
done > "$WORK/logs/summary.txt" 2>&1
cat "$WORK/logs/summary.txt"

if grep -q '^GATE-FAIL' "$WORK/logs/summary.txt"; then
    echo "negative controls: FAIL - at least one fault was not caught"
    echo "  by its named discriminating check."
    GATE=1
else
    echo "negative controls: PASS - every fault caught by the"
    echo "  strengthened battery, unfaulted tree green."
fi
if [ "$GATE" = "0" ] && [ "${GENESIS_NC_KEEP:-0}" != "1" ]; then
    rm -rf "$WORK"
else
    echo "  scratch kept at $WORK (logs in $WORK/logs)"
fi
exit $GATE
