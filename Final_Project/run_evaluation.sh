#!/bin/bash
# run_evaluation.sh
#
# Compares intraprocedural CP (LLVM sccp) against our interprocedural CP pass.
#
# For each benchmark we run three pipelines:
#   Baseline : mem2reg only             (no constant propagation)
#   Intra-CP : mem2reg + sccp           (LLVM intra-procedural CP, cannot see across call sites)
#   Inter-CP : mem2reg + interproccp    (our pass, propagates constants from call sites)
#              + instcombine,simplifycfg,dce (fold/clean up after substitution)
#
# Metrics per benchmark:
#   Static instruction count (proxy for code size, from llvm-dis)
#   Runtime in seconds
#   Constants substituted (from our pass output)

PLUGIN=build/unifiedpass.so

# ── capture all stdout + stderr to results.txt while also showing it on the
#    console. Uses process substitution so `tee` runs in parallel — every
#    line printed below goes to BOTH the terminal and results.txt.
RESULTS_FILE=results.txt
exec > >(tee "$RESULTS_FILE") 2>&1

echo "Run started: $(date)"
echo "─────────────────────────────────────────────────────────────────────"

# ── helpers ─────────────────────────────────────────────────────────────────

count_static() {
    llvm-dis "$1" -o - 2>/dev/null | grep -c "^  " || echo 0
}

count_branches() {
    llvm-dis "$1" -o - 2>/dev/null | grep -c "br i1 " || echo 0
}

measure_runtime() {
    local best=999999 t0 t1 ms
    for _ in 1 2 3; do
        t0=$(date +%s%N)
        ./"$1" > /dev/null 2>&1
        t1=$(date +%s%N)
        ms=$(( (t1 - t0) / 1000000 ))
        [ "$ms" -lt "$best" ] && best=$ms
    done
    echo $best
}

#compile_bench() {
#    local src=$1 base=$2
#    clang -O0 -Xclang -disable-O0-optnone -emit-llvm -c "$src" -o "${base}.bc"
#    opt -passes=mem2reg "${base}.bc" -o "${base}_m2r.bc"
#}

compile_bench() {
    local src=$1 base=$2
    clang -O0 -Xclang -disable-O0-optnone -emit-llvm \
          -DSPEC -DSPEC_LP64 \
          -I 502.gcc_r/src -I 502.gcc_r/src/include \
          -c "$src" -o "${base}.bc" 2>/dev/null
    opt -passes=mem2reg "${base}.bc" -o "${base}_m2r.bc" 2>/dev/null
}

compile_multi() {
    # Compiles every .c/.cpp file in $1 (recursively) to bitcode, llvm-links
    # them into ${base}.bc, then mem2regs to ${base}_m2r.bc. C files use clang,
    # C++ files use clang++.
    local srcdir=$1 base=$2
    local objs=()
    local log="${base}_build.log"
    : > "$log"

    # Build -I flags: srcdir itself, plus any subdirectory that contains a
    # source file we're going to compile. We deliberately do NOT add subdirs
    # that only contain headers (e.g. win32/) because they're often
    # platform-specific stubs that shadow system headers when added to the
    # include path.
    local include_flags=("-I" "$srcdir")
    while IFS= read -r -d '' d; do
        [ "$d" = "$srcdir" ] && continue
        case "$d" in
            *win32*|*windows*|*msvc*|*mingw*) continue ;;
        esac
        include_flags+=("-I" "$d")
    done < <(find "$srcdir" -type f \( -name '*.c' -o -name '*.cpp' -o -name '*.cc' -o -name '*.cxx' \) -printf '%h\n' | sort -u | tr '\n' '\0')

    while IFS= read -r -d '' f; do
        local out="${f%.*}.bc"
        local cc=clang
        case "$f" in
            *.cpp|*.cc|*.cxx) cc=clang++ ;;
        esac
        if ! "$cc" -O0 -Xclang -disable-O0-optnone -emit-llvm \
                  -DSPEC -DSPEC_LP64 -DBIG_MEMORY -DNDEBUG -D_GNU_SOURCE \
                  "${include_flags[@]}" \
                  -c "$f" -o "$out" 2>>"$log"; then
            echo "[compile_multi] FAILED on $f (see $log)" >&2
            return 1
        fi
        objs+=("$out")
    done < <(find "$srcdir" \( -name '*.c' -o -name '*.cpp' -o -name '*.cc' -o -name '*.cxx' \) -print0)

    if [ ${#objs[@]} -eq 0 ]; then
        echo "[compile_multi] no .c/.cpp files found under $srcdir" >&2
        return 1
    fi

    if ! llvm-link "${objs[@]}" -o "${base}.bc" 2>>"$log"; then
        echo "[compile_multi] llvm-link FAILED (see $log)" >&2
        return 1
    fi
    if ! opt -passes=mem2reg "${base}.bc" -o "${base}_m2r.bc" 2>>"$log"; then
        echo "[compile_multi] mem2reg FAILED (see $log)" >&2
        return 1
    fi
}

# ── print header ─────────────────────────────────────────────────────────────

printf "\n"
printf "%-36s | %-42s | %-52s | %9s | %9s\n" \
    "" "Static Instruction Count" "Runtime (ms)" "Const" "Bran"
printf "%-36s | %6s | %6s | %6s | %6s | %6s | %8s | %8s | %8s | %8s | %8s | %7s | %7s\n" \
    "Benchmark" "Base" "Intra" "Inter" "SCP" "IPSCP" "Baseline" "Intra-CP" "Inter-CP" "SCP" "IPSCP" "Subst" "Elim"
printf "%-36s-+-%6s-+-%6s-+-%6s-+-%6s-+-%6s-+-%8s-+-%8s-+-%8s-+-%8s-+-%8s-+-%7s-+-%7s\n" \
    "------------------------------------" "------" "------" "------" "------" "------" "--------" "--------" "--------" "--------" "--------" "---------" "---------"

# ── run each benchmark ───────────────────────────────────────────────────────

BENCHMARKS=(
    "benchmarks/benchmark.c:benchmarks/benchmark"
    "benchmarks/bench_gemm.c:benchmarks/bench_gemm"
    "benchmarks/bench_stencil.c:benchmarks/bench_stencil"
    "benchmarks/bench_dp.c:benchmarks/bench_dp"
    #"spec_cpu_2017/505.mcf_r/src/mcf.c:spec_cpu_2017/505.mcf_r"
    "MULTI:spec_cpu_2017/505.mcf_r/src:spec_cpu_2017/505.mcf_r/mcf_merged"
    "MULTI:spec_cpu_2017/519.lbm_r/src:spec_cpu_2017/519.lbm_r/lbm_merged"
    "MULTI:spec_cpu_2017/531.deepsjeng_r/src:spec_cpu_2017/531.deepsjeng_r/deepsjeng_merged"
    "MULTI:spec_cpu_2017/541.leela_r/src:spec_cpu_2017/541.leela_r/leela_merged"
    #"MULTI:spec_cpu_2017/557.xz_r/src:spec_cpu_2017/557.xz_r/xz_merged"
)

for entry in "${BENCHMARKS[@]}"; do
    SRC="${entry%%:*}"
    BASE="${entry##*:}"

    # ── compile to mem2reg IR ────────────────────────────────────────────────
    #compile_bench "$SRC" "$BASE"
    if [[ "$entry" == MULTI:* ]]; then
        IFS=':' read -r _ SRCDIR BASE <<< "$entry"
        compile_multi "$SRCDIR" "$BASE"
    else
        SRC="${entry%%:*}"
        BASE="${entry##*:}"
        compile_bench "$SRC" "$BASE"
    fi

    if [ ! -s "${BASE}_m2r.bc" ]; then
        printf "%-24s | (build failed - check ${BASE}_build.log)\n" "$BASE"
        continue
    fi

    # ── Baseline (mem2reg only) ──────────────────────────────────────────────
    SI_BASE=$(count_static "${BASE}_m2r.bc")
    clang "${BASE}_m2r.bc" -O0 -o "${BASE}_base" 2>/dev/null
    RT_BASE=$(measure_runtime "${BASE}_base")

    # ── Intra-CP (our constantprop pass + cleanup) ───────────────────────────
    opt -load-pass-plugin="$PLUGIN" \
        -passes='function(constantprop),instcombine<no-verify-fixpoint>,simplifycfg,dce' \
        "${BASE}_m2r.bc" -o "${BASE}_intra.bc" > /dev/null 2>&1
    SI_INTRA=$(count_static "${BASE}_intra.bc")
    clang "${BASE}_intra.bc" -O0 -o "${BASE}_intra" 2>/dev/null
    RT_INTRA=$(measure_runtime "${BASE}_intra")

    # ── Inter-CP (our IPCP pass + cleanup) ───────────────────────────────────
    IPCP_OUT=$(opt -load-pass-plugin="$PLUGIN" \
        -passes='interproccp' \
        "${BASE}_m2r.bc" -o "${BASE}_ipcp.bc" 2>/dev/null)

    # Count substitutions from pass stdout (redirected through a temp file)
    SUBS=$(opt -load-pass-plugin="$PLUGIN" \
        -passes='interproccp' \
        "${BASE}_m2r.bc" -o "${BASE}_ipcp.bc" 2>/dev/null | \
        grep "^Total substitutions:" | awk '{print $3}')
    [ -z "$SUBS" ] && SUBS=0

    # ── SCCP (LLVM intra-procedural CP + cleanup) ────────────────────
    opt -passes='sccp,instcombine<no-verify-fixpoint>,simplifycfg,dce' \
        "${BASE}_m2r.bc" -o "${BASE}_sccp_opt.bc" 2>>"${BASE}_opt.log"
    if [ -s "${BASE}_sccp_opt.bc" ]; then
        SI_LLVM1=$(count_static "${BASE}_sccp_opt.bc")
        clang "${BASE}_sccp_opt.bc" -O0 -o "${BASE}_sccp_bin" 2>/dev/null
        RT_LLVM1=$(measure_runtime "${BASE}_sccp_bin")
    else
        echo "[sccp] FAILED on $BASE (see ${BASE}_opt.log)" >&2
        SI_LLVM1="err"; RT_LLVM1="err"
    fi

    # ── IPSCCP (LLVM interprocedural CP + cleanup) ───────────────────
    opt -passes='ipsccp,instcombine<no-verify-fixpoint>,simplifycfg,dce' \
        "${BASE}_m2r.bc" -o "${BASE}_ipsccp_opt.bc" 2>>"${BASE}_opt.log"
    if [ -s "${BASE}_ipsccp_opt.bc" ]; then
        SI_LLVM2=$(count_static "${BASE}_ipsccp_opt.bc")
        clang "${BASE}_ipsccp_opt.bc" -O0 -o "${BASE}_ipsccp_bin" 2>/dev/null
        RT_LLVM2=$(measure_runtime "${BASE}_ipsccp_bin")
    else
        echo "[ipsccp] FAILED on $BASE (see ${BASE}_opt.log)" >&2
        SI_LLVM2="err"; RT_LLVM2="err"
    fi
    
    opt -passes='instcombine<no-verify-fixpoint>,simplifycfg,dce' \
        "${BASE}_ipcp.bc" -o "${BASE}_opt.bc" 2>>"${BASE}_opt.log"
    SI_INTER=$(count_static "${BASE}_opt.bc")
    clang "${BASE}_opt.bc" -O0 -o "${BASE}_inter" 2>/dev/null
    RT_INTER=$(measure_runtime "${BASE}_inter")

    BR_BASE=$(count_branches "${BASE}_m2r.bc")
    BR_INTER=$(count_branches "${BASE}_opt.bc")
    BR_FOLDED=$((BR_BASE - BR_INTER))

    printf "%-36s | %6s | %6s | %6s | %6s | %6s | %8s | %8s | %8s | %8s | %8s | %7s | %7s\n" \
        "$BASE" "$SI_BASE" "$SI_INTRA" "$SI_INTER" "$SI_LLVM1" "$SI_LLVM2" "${RT_BASE}ms" "${RT_INTRA}ms" "${RT_INTER}ms" "${RT_LLVM1}ms" "${RT_LLVM2}ms" "$SUBS" "$BR_FOLDED"
done

printf "\n"
echo "Column legend:"
echo "  Static Instruction Count  — number of IR instructions (lower = more optimized)"
echo "    Base     : mem2reg only, no constant propagation"
echo "    Intra    : after intra-procedural CP, cannot see across call sites"
echo "    Inter    : after our interproccp"
echo "  Runtime (ms)              — best of 3 runs, compiled with clang -O0"
echo "  Constants (Subst'd)       : formal parameters + call results replaced with constant values"
echo "  Branches  (Elim'd)        : conditional branches folded after constant substitution"

printf "\n"
#echo "============================================"
#echo " Function Summaries"
#echo "============================================"
#for entry in "${BENCHMARKS[@]}"; do
#    SRC="${entry%%:*}"
#    BASE="${entry##*:}"
#    printf "\n>>> %s\n" "$SRC"
#    opt -load-pass-plugin="$PLUGIN" \
#        -passes='interproccp' \
#        "${BASE}_m2r.bc" -o /dev/null 2>/dev/null
#done

echo "─────────────────────────────────────────────────────────────────────"
echo "Run finished: $(date)"
echo "Console output saved to: $RESULTS_FILE"

# Flush the tee process before the script exits so the file is complete
exec >&- 2>&-
wait

