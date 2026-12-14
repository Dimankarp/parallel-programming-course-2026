import json
import re
import statistics
import subprocess
import sys
import time

PARTITIONS = [1, 2, 4, 8]
RUNS = 3
RESULTS = "results.json"
WORKER = "./student-cpp/out/worker"


def run_once(level: int, p: int) -> tuple[float, int]:
    t0 = time.perf_counter()
    res = subprocess.run(
        [
            sys.executable,
            "harness.py",
            "--level",
            str(level),
            "--partitions",
            str(p),
            "--map-workers",
            str(p),
            "--cmd",
            WORKER,
        ],
        capture_output=True,
        text=True,
        check=True,
    )
    ms = (time.perf_counter() - t0) * 1000
    m = re.search(r"shuffle=(\d+)", res.stdout)
    assert m, f"shuffle count not found in output:\n{res.stdout}"
    return ms, int(m.group(1))


def cmd_run() -> None:
    scalability = {}
    for lvl in (1, 2):
        scalability[str(lvl)] = []
        for p in PARTITIONS:
            times = [run_once(lvl, p)[0] for _ in range(RUNS)]
            avg = statistics.mean(times)
            print(f"level={lvl} P={p}: {avg:.1f} ms ({[round(t, 1) for t in times]})")
            scalability[str(lvl)].append({"p": p, "avg_ms": avg, "runs_ms": times})

    shuffle = {}
    for lvl in (1, 2, 4):
        _, count = run_once(lvl, 4)
        print(f"level={lvl} P=4: shuffle={count}")
        shuffle[str(lvl)] = count

    with open(RESULTS, "w") as f:
        json.dump({"scalability": scalability, "shuffle": shuffle}, f, indent=2)


def cmd_plot() -> None:
    import plotly.graph_objects as go

    with open(RESULTS) as f:
        data = json.load(f)

    fig1 = go.Figure()
    for lvl, label in (("1", "Level 1 (без Combiner)"), ("2", "Level 2 (с Combiner)")):
        pts = data["scalability"][lvl]
        fig1.add_trace(
            go.Scatter(
                x=[pt["p"] for pt in pts],
                y=[pt["avg_ms"] for pt in pts],
                mode="lines+markers",
                name=label,
            )
        )
    fig1.update_layout(
        title="Масштабируемость: время выполнения от числа партиций P",
        xaxis_title="Число партиций P",
        yaxis_title="Среднее время выполнения (мс)",
    )
    fig1.write_html("scalability.html")

    lvls = ["1", "2", "4"]
    counts = [data["shuffle"][l] for l in lvls]
    fig2 = go.Figure(
        go.Bar(
            x=[f"Level {l}" for l in lvls],
            y=counts,
            text=counts,
            textposition="auto",
        )
    )
    fig2.update_layout(
        title="Сетевой трафик: количество записей в журнале shuffle",
        xaxis_title="Уровень",
        yaxis_title="Записей в shuffle",
    )
    fig2.write_html("shuffle_traffic.html")
    print("Wrote scalability.html and shuffle_traffic.html")


if __name__ == "__main__":
    cmd = sys.argv[1] if len(sys.argv) > 1 else ""
    if cmd == "run":
        cmd_run()
    elif cmd == "plot":
        cmd_plot()
    else:
        sys.exit("Usage: bench.py [run|plot]")
