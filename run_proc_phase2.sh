#!/usr/bin/env bash
set -euo pipefail

cd ~/midsemester_project/proc_bench
gcc -O2 -Wall proc_bench.c -o proc_bench

echo "method,parent_mem_mb,trial,elapsed_ms" > proc_results.csv
for mem in 0 16 64 128; do
  for method in fork vfork posix_spawn; do
    ./proc_bench "$method" "$mem" 15 >> proc_results.csv
  done
done

wc -l proc_results.csv
head -n 10 proc_results.csv
