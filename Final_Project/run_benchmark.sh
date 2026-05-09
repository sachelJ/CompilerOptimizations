#!/bin/bash
# run_benchmark.sh
# Measures instruction count and runtime before/after interproccp.
# Usage: bash run_benchmark.sh [source.c]   (default: benchmark.c)

SRC=${1:-benchmarks/benchmark.c}
BASE=benchmarks/$(basename "$SRC" .c)

echo "============================================"
echo " IPCP Benchmark: $SRC"
echo "============================================"
echo ""

# Compile to LLVM bitcode.
# -disable-O0-optnone prevents clang from tagging functions with 'optnone',
# which would block mem2reg and our pass from running.
echo "[1] Compiling..."
clang -O0 -Xclang -disable-O0-optnone -emit-llvm -c "$SRC" -o "${BASE}.bc"
opt -passes=mem2reg "${BASE}.bc" -o "${BASE}_m2r.bc"

# Baseline instruction count (lines indented in LLVM IR = instructions)
BEFORE=$(llvm-dis "${BASE}_m2r.bc" -o - 2>/dev/null | grep -c "^  " || true)
echo "[2] Instruction count BEFORE IPCP:  $BEFORE"

# Run IPCP pass (analysis + substitution)
opt -load-pass-plugin=build/unifiedpass.so \
    -passes='interproccp' \
    "${BASE}_m2r.bc" -o "${BASE}_ipcp.bc" > /dev/null 2>&1

# Cleanup passes fold the substituted constants and remove dead branches/code
opt -passes='instcombine,simplifycfg,dce' \
    "${BASE}_ipcp.bc" -o "${BASE}_opt.bc" 2>/dev/null

AFTER=$(llvm-dis "${BASE}_opt.bc" -o - 2>/dev/null | grep -c "^  " || true)
echo "[3] Instruction count AFTER  IPCP + cleanup: $AFTER"

SAVED=$((BEFORE - AFTER))
if [ "$BEFORE" -gt 0 ]; then
    PCT=$((SAVED * 100 / BEFORE))
    echo "    Saved: $SAVED instructions ($PCT% reduction)"
fi

echo ""

# Compile both versions to native and compare runtimes
echo "[4] Compiling to native..."
clang "${BASE}_m2r.bc"  -O0 -o "${BASE}_baseline"
clang "${BASE}_opt.bc"  -O0 -o "${BASE}_optimized"

echo ""
echo "[5] Baseline runtime:"
time ./"${BASE}_baseline"

echo ""
echo "[6] IPCP-optimized runtime:"
time ./"${BASE}_optimized"
