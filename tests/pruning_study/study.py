#!/usr/bin/env python3
"""Measure training data label quality vs. disabled search techniques.

Subcommands
  pool      generate a pool of test positions with generate_training_data
  ref       compute reference scores (deep search) for the test positions
  sweep     run node-limited searches for many configs/budgets
  greedy    greedy forward selection of techniques to disable (equal-time metric)
  validate  end-to-end: real generate_training_data runs, throughput + label MSE
  report    summarize everything in <out>/report.md

All searches use the generator search (Search::search, soft node limit checked
between iterations), single-threaded processes sharded over --procs cores, with
the TT cleared before every position.

Quality metric: MSE between sigmoid(v/SCALE) of the tested search and of the
reference search (SCALE=361 internal units, approx. trainer scaling), x1e4.
"""
import argparse, csv, json, math, os, random, subprocess, sys, time
from concurrent.futures import ThreadPoolExecutor

SCALE = 361.0
TECHS = ["rfp", "nmp", "probcut", "iir", "lmp", "hist", "fut", "see", "se", "lmr", "qs"]

# name -> (PruneAtShallowDepth, SearchDisable)
BASE_CONFIGS = {
    "sf":   (True, ""),     # plain Stockfish search
    "base": (False, ""),    # current generator default (set_recommended_uci_options)
}

def cfg_from_name(name):
    """base, sf, base+nmp+lmp, sf+nmp ..."""
    parts = name.split("+")
    pasd, _ = BASE_CONFIGS[parts[0]]
    return pasd, ",".join(parts[1:])

def canon(base, techs):
    return "+".join([base] + sorted(techs, key=lambda t: (TECHS + ["shallow", "early", "all"]).index(t)))

def fix_fen(fen):
    """Packed training data does not store check counters; convert_plain emits 0+0 (= game over).
    Reset to the 3check starting counters."""
    return fen.replace(" 0+0 ", " 3+3 ")

def wdl(v):
    v = max(-4000, min(4000, v))
    return 1.0 / (1.0 + math.exp(-v / SCALE))

def uci_prefix(a, hash_mb=16):
    s = ""
    if a.variant_path:
        s += f"setoption name VariantPath value {a.variant_path}\n"
    s += f"setoption name UCI_Variant value {a.variant}\n"
    s += "setoption name Use NNUE value false\n" if not a.nnue else f"setoption name EvalFile value {a.nnue}\n"
    s += f"setoption name Hash value {hash_mb}\n"
    return s

def run_engine(a, script, log=None):
    p = subprocess.run([a.engine], input=script + "quit\n", capture_output=True, text=True)
    if log:
        with open(log, "w") as f:
            f.write(p.stdout + p.stderr)
    return p.stdout

def odir(a, *p):
    d = os.path.join(a.out, *p[:-1])
    os.makedirs(d, exist_ok=True)
    return os.path.join(a.out, *p)

# ---------------------------------------------------------------- pool
def cmd_pool(a):
    fens = []
    gen = odir(a, "pool", "gen.bin")
    script = uci_prefix(a, 64) + f"setoption name Threads value {a.procs}\n"
    script += (f"generate_training_data depth 99 nodes {a.gen_nodes} count {a.positions * 4} "
               f"seed {a.seed} output_file_name {gen} set_recommended_uci_options\n")
    t = time.time()
    run_engine(a, script, odir(a, "pool", "gen.log"))
    print(f"pool generated in {time.time()-t:.0f}s")
    txt = odir(a, "pool", "gen.txt")
    run_engine(a, uci_prefix(a) + f"convert_plain targetfile {gen} output_file_name {txt}\n")
    cur = {}
    with open(txt) as f:
        for line in f:
            k, _, v = line.rstrip("\n").partition(" ")
            if k == "fen": cur = {"fen": fix_fen(v)}
            elif k == "ply": cur["ply"] = int(v)
            elif k == "e":
                fens.append(cur)
    seen, uniq = set(), []
    for x in fens:
        if x["fen"] not in seen:
            seen.add(x["fen"]); uniq.append(x)
    random.Random(a.seed).shuffle(uniq)
    uniq = uniq[:a.positions]
    with open(odir(a, "test.fen"), "w") as f:
        for x in uniq: f.write(x["fen"] + "\n")
    with open(odir(a, "test_ply.json"), "w") as f:
        json.dump([x.get("ply", 0) for x in uniq], f)
    print(f"{len(uniq)} test positions written (pool size {len(fens)})")

# ---------------------------------------------------------------- searches
def search_sharded(a, name, nodes, fen_file, out_csv, hash_mb=16):
    """Run search_quality for config `name` with `nodes`, sharded over procs; merge into out_csv."""
    if os.path.exists(out_csv) and not a.force:
        return out_csv
    pasd, dis = cfg_from_name(name)
    def one(k):
        part = f"{out_csv}.part{k}"
        script = uci_prefix(a, hash_mb)
        script += f"setoption name PruneAtShallowDepth value {'true' if pasd else 'false'}\n"
        script += f"setoption name SearchDisable value {dis if dis else '<empty>'}\n"
        script += (f"search_quality input {fen_file} output {part} nodes {nodes} depth {a.max_depth} "
                   f"shard {k} shards {a.procs}\n")
        run_engine(a, script)
        return part
    with ThreadPoolExecutor(a.procs) as ex:
        parts = list(ex.map(one, range(a.procs)))
    rows = []
    for p in parts:
        with open(p) as f:
            rows += list(csv.DictReader(f))
        os.remove(p)
    rows.sort(key=lambda r: int(r["idx"]))
    with open(out_csv, "w", newline="") as f:
        w = csv.DictWriter(f, fieldnames=list(rows[0].keys()))
        w.writeheader(); w.writerows(rows)
    return out_csv

def load(csvf):
    with open(csvf) as f:
        return {int(r["idx"]): r for r in csv.DictReader(f)}

def cmd_ref(a):
    fen = odir(a, "test.fen")
    t = time.time()
    search_sharded(a, "sf", a.ref_nodes, fen, odir(a, "ref", "ref.csv"), hash_mb=128)
    print(f"ref done in {time.time()-t:.0f}s")
    t = time.time()
    search_sharded(a, "sf", a.ref_nodes // 4, fen, odir(a, "ref", "ref_quarter.csv"), hash_mb=128)
    print(f"ref_quarter done in {time.time()-t:.0f}s")

def metrics(a, rows, ref):
    """rows/ref: dict idx->row. Returns dict of aggregate metrics + per-position sq errors."""
    se, ae, agree, nodes, tus, depth = [], [], 0, 0, 0, 0
    for i, r in rows.items():
        v, rv = int(r["value"]), int(ref[i]["value"])
        d = wdl(v) - wdl(rv)
        se.append(d * d)
        ae.append(abs(max(-2000, min(2000, v)) - max(-2000, min(2000, rv))))
        agree += r["bestmove"] == ref[i]["bestmove"]
        nodes += int(r["nodes"]); tus += int(r["time_us"]); depth += int(r["depth"])
    n = len(rows)
    return {"n": n, "mse": 1e4 * sum(se) / n, "mae": sum(ae) / n, "agree": agree / n,
            "nodes": nodes / n, "time_ms": tus / n / 1000, "depth": depth / n, "_se": se}

def sweep_configs(a, names, budgets):
    fen = odir(a, "test.fen")
    ref = load(odir(a, "ref", "ref.csv"))
    res = {}
    for name in names:
        for b in budgets:
            t = time.time()
            f = search_sharded(a, name, b, fen, odir(a, "runs", f"{name}__{b}.csv"))
            m = metrics(a, load(f), ref)
            res[(name, b)] = m
            print(f"{name:28s} {b:7d}  mse {m['mse']:7.2f}  agree {m['agree']:.3f}  "
                  f"nodes {m['nodes']:8.0f}  ms {m['time_ms']:6.2f}  ({time.time()-t:.0f}s)", flush=True)
    return res

def mse_at_time(res, name, budgets, t):
    """log-log interpolation of mse(time) for config name, evaluated at time t."""
    pts = sorted((res[(name, b)]["time_ms"], res[(name, b)]["mse"]) for b in budgets if (name, b) in res)
    lt = math.log(t)
    xs = [math.log(p[0]) for p in pts]; ys = [math.log(max(p[1], 1e-6)) for p in pts]
    if lt <= xs[0]: i = 0
    elif lt >= xs[-1]: i = len(xs) - 2
    else: i = max(k for k in range(len(xs) - 1) if xs[k] <= lt)
    x0, x1, y0, y1 = xs[i], xs[i + 1], ys[i], ys[i + 1]
    y = y0 + (y1 - y0) * (lt - x0) / (x1 - x0) if x1 != x0 else y0
    return math.exp(y), (lt < xs[0] or lt > xs[-1])

def equal_time_gain(res, name, ref_name, budgets):
    """Mean relative MSE change (%) of `name` vs `ref_name` at ref_name's time for each budget
    (only budgets where interpolation is not extrapolating). Negative = better."""
    g = []
    for b in budgets:
        t = res[(ref_name, b)]["time_ms"]
        m, extra = mse_at_time(res, name, budgets, t)
        if not extra:
            g.append(100 * (m / res[(ref_name, b)]["mse"] - 1))
    return sum(g) / len(g) if g else float("nan"), len(g)

def paired_se(res, n1, n2, b):
    a1, a2 = res[(n1, b)]["_se"], res[(n2, b)]["_se"]
    d = [1e4 * (x - y) for x, y in zip(a1, a2)]
    mu = sum(d) / len(d)
    sd = math.sqrt(sum((x - mu) ** 2 for x in d) / (len(d) - 1))
    return mu, sd / math.sqrt(len(d))

def parse_budgets(a):
    return [int(x) for x in a.budgets.split(",")]

def cmd_sweep(a):
    names = ["sf", "base"] + [f"base+{t}" for t in TECHS] + ["base+shallow", "base+early", "base+all"]
    if a.configs: names = a.configs.split(",")
    sweep_configs(a, names, parse_budgets(a))

def cmd_greedy(a):
    budgets = parse_budgets(a)
    cur = []
    history = []
    remaining = list(TECHS)
    res = sweep_configs(a, ["base"], budgets)
    for step in range(a.greedy_steps):
        cname = canon("base", cur)
        res.update(sweep_configs(a, [cname] + [canon("base", cur + [t]) for t in remaining], budgets))
        gains = {t: equal_time_gain(res, canon("base", cur + [t]), cname, budgets)[0] for t in remaining}
        best = min(gains, key=lambda t: gains[t] if not math.isnan(gains[t]) else 1e9)
        print(f"step {step}: current {cname}; gains " + ", ".join(f"{t}:{g:+.1f}%" for t, g in sorted(gains.items(), key=lambda x: x[1])))
        history.append({"current": cname, "gains": gains, "best": best})
        if not (gains[best] < -a.greedy_min_gain):
            break
        cur.append(best); remaining.remove(best)
    with open(odir(a, "greedy.json"), "w") as f:
        json.dump({"final": canon("base", cur), "history": history}, f, indent=1)
    print("greedy final:", canon("base", cur))

# ---------------------------------------------------------------- validate
def cmd_validate(a):
    """Real generator runs. For each config:nodes pair generate --val-count positions with the same
    seed, measure wall time, then score --val-sample positions with the reference search."""
    out = []
    ref_cache = {}
    for spec in a.val_specs.split(","):
        name, nodes = spec.split(":")
        pasd, dis = cfg_from_name(name)
        gen = odir(a, "validate", f"{name}__{nodes}.bin")
        script = uci_prefix(a, 64) + f"setoption name Threads value {a.procs}\n"
        script += (f"generate_training_data depth 99 nodes {nodes} count {a.val_count} seed {a.seed + 7} "
                   f"output_file_name {gen} set_recommended_uci_options\n")
        # set_recommended_uci_options would force PruneAtShallowDepth=false, so set options manually
        script = script.replace(" set_recommended_uci_options\n", "\n")
        script = (f"setoption name PruneAtShallowDepth value {'true' if pasd else 'false'}\n"
                  f"setoption name SearchDisable value {dis if dis else '<empty>'}\n") + script
        t = time.time()
        run_engine(a, script, gen + ".log")
        wall = time.time() - t
        txt = gen + ".txt"
        run_engine(a, uci_prefix(a) + f"convert_plain targetfile {gen} output_file_name {txt}\n")
        recs, cur = [], {}
        with open(txt) as f:
            for line in f:
                k, _, v = line.rstrip("\n").partition(" ")
                if k == "fen": cur = {"fen": fix_fen(v)}
                elif k == "score": cur["score"] = int(v)
                elif k == "e": recs.append(cur)
        random.Random(1).shuffle(recs)
        recs = recs[:a.val_sample]
        ff = gen + ".sample.fen"
        with open(ff, "w") as f:
            for r in recs: f.write(r["fen"] + "\n")
        rf = search_sharded(a, "sf", a.ref_nodes, ff, gen + ".ref.csv", hash_mb=128)
        ref = load(rf)
        se = [(wdl(r["score"]) - wdl(int(ref[i]["value_adj"]))) ** 2 for i, r in enumerate(recs)]
        mse = 1e4 * sum(se) / len(se)
        mu = sum(se) / len(se)
        sd = 1e4 * math.sqrt(sum((x - mu) ** 2 for x in se) / (len(se) - 1) / len(se)) if len(se) > 1 else 0
        row = {"spec": spec, "wall_s": round(wall, 1), "pos_per_s": round(a.val_count / wall, 1),
               "mse": round(mse, 2), "mse_stderr": round(sd, 2), "n": len(se)}
        print(row, flush=True)
        out.append(row)
    with open(odir(a, "validate.json"), "w") as f:
        json.dump(out, f, indent=1)

# ---------------------------------------------------------------- report
def cmd_report(a):
    budgets = parse_budgets(a)
    ref = load(odir(a, "ref", "ref.csv"))
    res = {}
    for fn in sorted(os.listdir(os.path.join(a.out, "runs"))):
        if not fn.endswith(".csv"): continue
        name, b = fn[:-4].split("__"); b = int(b)
        res[(name, b)] = metrics(a, load(os.path.join(a.out, "runs", fn)), ref)
    names = sorted({k[0] for k in res}, key=lambda n: (n != "sf", n != "base", n.count("+"), n))
    full = [n for n in names if all((n, b) in res for b in budgets)]
    L = [f"# Pruning study: {a.variant}\n"]
    rq = metrics(a, load(odir(a, "ref", "ref_quarter.csv")), ref)
    L.append(f"Reference: sf search, {a.ref_nodes} nodes. Noise floor (ref at 1/4 nodes vs ref): "
             f"mse {rq['mse']:.2f}, agree {rq['agree']:.3f}, ref mean depth {metrics(a, ref, ref)['depth']:.1f}.\n")
    L.append("## MSE (x1e4, WDL space) / mean time ms per budget\n")
    L.append("| config | " + " | ".join(str(b) for b in budgets) + " | eq-time vs base |")
    L.append("|---" * (len(budgets) + 2) + "|")
    for n in full:
        g, k = equal_time_gain(res, n, "base", budgets) if n != "base" else (0.0, len(budgets))
        L.append(f"| {n} | " + " | ".join(f"{res[(n,b)]['mse']:.2f} / {res[(n,b)]['time_ms']:.1f}" for b in budgets)
                 + f" | {g:+.1f}% ({k}) |")
    L.append("\n## Same nodes: paired MSE diff vs base (x1e4, +-stderr), negative = better\n")
    L.append("| config | " + " | ".join(str(b) for b in budgets) + " |")
    L.append("|---" * (len(budgets) + 1) + "|")
    for n in full:
        if n == "base": continue
        cells = []
        for b in budgets:
            mu, s = paired_se(res, n, "base", b)
            cells.append(f"{mu:+.2f}±{s:.2f}")
        L.append(f"| {n} | " + " | ".join(cells) + " |")
    L.append("\n## Best-move agreement with reference / mean completed depth\n")
    L.append("| config | " + " | ".join(str(b) for b in budgets) + " |")
    L.append("|---" * (len(budgets) + 1) + "|")
    for n in full:
        L.append(f"| {n} | " + " | ".join(f"{res[(n,b)]['agree']:.3f} / {res[(n,b)]['depth']:.1f}" for b in budgets) + " |")
    if os.path.exists(odir(a, "greedy.json")):
        L.append("\n## Greedy selection\n\n```\n" + open(odir(a, "greedy.json")).read() + "\n```\n")
    if os.path.exists(odir(a, "validate.json")):
        L.append("\n## End-to-end validation (real generator)\n")
        L.append("| spec | pos/s | label MSE x1e4 | stderr | n |\n|---|---|---|---|---|")
        for r in json.load(open(odir(a, "validate.json"))):
            L.append(f"| {r['spec']} | {r['pos_per_s']} | {r['mse']} | {r['mse_stderr']} | {r['n']} |")
    summary = {f"{n}__{b}": {k: v for k, v in res[(n, b)].items() if not k.startswith("_")} for (n, b) in res}
    with open(odir(a, "summary.json"), "w") as f:
        json.dump(summary, f, indent=1)
    with open(odir(a, "report.md"), "w") as f:
        f.write("\n".join(L) + "\n")
    print("\n".join(L))

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("cmd", choices=["pool", "ref", "sweep", "greedy", "validate", "report", "all"])
    ap.add_argument("--engine", required=True)
    ap.add_argument("--variant", required=True)
    ap.add_argument("--variant-path", default="")
    ap.add_argument("--nnue", default="")
    ap.add_argument("--out", required=True)
    ap.add_argument("--procs", type=int, default=os.cpu_count())
    ap.add_argument("--positions", type=int, default=2000)
    ap.add_argument("--gen-nodes", type=int, default=10000)
    ap.add_argument("--ref-nodes", type=int, default=2000000)
    ap.add_argument("--budgets", default="2500,5000,10000,20000,40000,80000")
    ap.add_argument("--max-depth", type=int, default=99)
    ap.add_argument("--configs", default="")
    ap.add_argument("--greedy-steps", type=int, default=4)
    ap.add_argument("--greedy-min-gain", type=float, default=3.0, help="min equal-time MSE gain in %% to accept")
    ap.add_argument("--val-specs", default="base:10000,sf:10000")
    ap.add_argument("--val-count", type=int, default=20000)
    ap.add_argument("--val-sample", type=int, default=1000)
    ap.add_argument("--seed", type=int, default=12345)
    ap.add_argument("--force", action="store_true")
    a = ap.parse_args()
    a.out = os.path.abspath(a.out); a.engine = os.path.abspath(a.engine)
    if a.variant_path: a.variant_path = os.path.abspath(a.variant_path)
    cmds = ["pool", "ref", "sweep", "greedy", "report"] if a.cmd == "all" else [a.cmd]
    for c in cmds:
        globals()["cmd_" + c](a)

if __name__ == "__main__":
    main()
