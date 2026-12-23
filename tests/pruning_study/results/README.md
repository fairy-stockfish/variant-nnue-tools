# Pruning study results (chess, 3check)

Parameters: `--positions 1500 --gen-nodes 10000 --ref-nodes 2000000 --budgets 2500,5000,10000,20000,40000,80000 --procs 4 --greedy-steps 3 --val-count 20000 --val-sample 1000`, classical eval (no NNUE), 4 cores.

Conclusion for both variants: keep `base` (PruneAtShallowDepth=false, SearchDisable empty); greedy selection found no technique whose
disabling gains >3% MSE at equal time. `lmr`, `rfp`, `nmp`, `se`, `lmp`, `qs` (and the `shallow`/`early`/`all` groups) should stay on.

Note: `report.md` files were reconstructed from the report text sent to the coordinator after the original work directory was lost.
They contain the MSE, paired-difference, greedy and validation tables; the best-move-agreement tables, summary.json, greedy.json,
validate.json and raw per-run CSVs were not preserved.

3check: packed training data does not store check counters, so `convert_plain` emits `0+0`; `study.py` resets them to `3+3` (`fix_fen`).
