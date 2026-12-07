#!/usr/bin/env bash
set -euo pipefail

cd ~/midsemester_project/proc_bench

python3 -c "
import pandas as pd

proc_df = pd.read_csv('proc_results.csv')
proc_sum = proc_df.groupby(['parent_mem_mb', 'method'])['elapsed_ms'].agg(['count', 'mean', 'median', 'std', 'min', 'max']).round(4)
print('=== PROCESS CREATION SUMMARY ===')
print(proc_sum.to_string())
"
