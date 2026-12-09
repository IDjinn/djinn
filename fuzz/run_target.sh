#!/usr/bin/env bash
# The entry point of a fuzzer container: run_target.sh <target> [extra libFuzzer flags]
#   run_target.sh <target> --reproduce <file>   runs one input and exits with its result (crash triage)
#   run_target.sh <target> --minimize <file> <out>   shrinks a crashing input for 60 s
#   run_target.sh <target> --triage <dir>        replays every crash, timeout and oom input in <dir> that has no
#                                                <input>.out yet, writing its report there and its exit code to <input>.code
#
# Fuzzing uses libFuzzer's fork mode with one job: a crash, a timeout or running out of memory is written to
# /data/crashes and the fuzzer goes on; a job that leaks or grows is replaced by a fresh process. New inputs go to
# /data/corpus, which outlives the container.
set -euo pipefail
target="${1:?usage: run_target.sh <target> [flags] | <target> --reproduce <file> | <target> --minimize <file> <out>}"
shift
bin="/fuzz/bin/$target"
[ -x "$bin" ] || { echo "no fuzzer '$target' (have: $(ls /fuzz/bin | tr '\n' ' '))"; exit 2; }

option() {
    python3 -c 'import json,sys
t=next(t for t in json.load(open("/fuzz/targets.json"))["targets"] if t["name"]==sys.argv[1])
v=t.get(sys.argv[2])
print("" if v is None else v)' "$target" "$1"
}
max_len="$(option max_len)"
timeout="$(option timeout)"
rss="$(option rss_limit_mb)"
dict="$(option dict)"
flags=(-max_len="$max_len" -timeout="$timeout" -rss_limit_mb="$rss" -malloc_limit_mb="$rss")
[ -n "$dict" ] && flags+=(-dict="/fuzz/dicts/$dict")

# leaks are not reported (a compiler and a std that keep allocations for the process are not bugs to file); the
# quarantine is small because the machine is
export ASAN_OPTIONS="${ASAN_OPTIONS:-detect_leaks=0:quarantine_size_mb=16:malloc_context_size=12:dedup_token_length=3:handle_abort=1:allocator_may_return_null=1:symbolize=1}"
export UBSAN_OPTIONS="${UBSAN_OPTIONS:-print_stacktrace=1:halt_on_error=1}"

case "${1:-}" in
    --reproduce)
        exec "$bin" "${flags[@]}" -runs=3 "$2" ;;
    --minimize)
        exec "$bin" "${flags[@]}" -minimize_crash=1 -max_total_time="${MINIMIZE_SECONDS:-60}" -exact_artifact_path="$3" "$2" ;;
    --triage)
        for input in "$2"/crash-* "$2"/timeout-* "$2"/oom-* "$2"/leak-*; do
            case "$input" in *.out|*.code|*.min|*'*') continue ;; esac
            [ -f "$input" ] && [ ! -f "$input.out" ] || continue
            set +e
            timeout -k 5 "$((timeout * 3 + 30))" "$bin" "${flags[@]}" -runs=3 "$input" > "$input.out" 2>&1
            echo $? > "$input.code"
            set -e
        done
        exit 0 ;;
esac

mkdir -p /data/corpus /data/crashes
seeds=()
[ -d "/fuzz/seeds/$target" ] && seeds=("/fuzz/seeds/$target")
cat /fuzz/revision > /data/revision 2>/dev/null || true
exec "$bin" "${flags[@]}" -fork=1 -ignore_crashes=1 -ignore_timeouts=1 -ignore_ooms=1 \
    -artifact_prefix=/data/crashes/ -print_final_stats=1 -close_fd_mask=1 "$@" /data/corpus "${seeds[@]}"
