#!/bin/bash
# Compile any recursive test cases that don't have bytecode yet
for t in test7_recursive test8_mutual; do
  if [ ! -f tests/ipcp_tests/${t}_m2r.bc ]; then
    echo "Compiling $t..."
    clang -O0 -emit-llvm -c tests/ipcp_tests/${t}.c -o tests/ipcp_tests/${t}.bc
    opt -passes=mem2reg tests/ipcp_tests/${t}.bc -o tests/ipcp_tests/${t}_m2r.bc
  fi
done

for t in test1_simple test2_arg test3_twoargs test4_nested test5_context test6_unknown test7_recursive test8_mutual; do
  echo "=================================================="
  echo "=== $t ==="
  echo "=================================================="
  opt -bugpoint-enable-legacy-pm=1 -load-pass-plugin=build/unifiedpass.so -passes='interproccp' tests/ipcp_tests/${t}_m2r.bc -o /dev/null
  echo
done
