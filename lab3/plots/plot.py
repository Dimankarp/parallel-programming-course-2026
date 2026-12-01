import json, plotly.graph_objects as go
from plotly.subplots import make_subplots

with open("stage1_results.json") as f:
    d = json.load(f)

ts = [1, 2, 4, 8, 12, 24]
f1 = make_subplots(rows=2, cols=2, subplot_titles=[f"{q} (seq={d['seq'][q]['median']}ms)" for q in ("Q1", "Q2", "Q6", "Q11")])
for idx, q in enumerate(["Q1", "Q2", "Q6", "Q11"]):
    r, c, seq = idx // 2 + 1, idx % 2 + 1, d["seq"][q]["median"]
    for m in ("chunking", "arena"):
        f1.add_trace(go.Scatter(x=ts, y=[seq / d["threads"][m][q][str(t)]["median"] for t in ts], name=m, showlegend=(idx == 0)), row=r, col=c)
    f1.add_trace(go.Scatter(x=ts, y=ts, name="ideal", line=dict(dash="dash", color="gray"), showlegend=(idx == 0)), row=r, col=c)
f1.update_layout(title="Stage 1: Speedup vs Threads")

ths = [1, 4, 16, 64, 256, 1024]
f2 = go.Figure([go.Scatter(x=ths, y=[d["threshold"][m][str(th)]["median"] for th in ths], name=m) for m in ("chunking", "arena")])
f2.update_xaxes(type="log", title="Threshold").update_yaxes(title="Time (ms)").update_layout(title="Q1 Time vs Threshold (P=12)")

f3 = make_subplots(rows=1, cols=2, subplot_titles=["chunking", "arena"])
for c, m in enumerate(("chunking", "arena"), 1):
    f3.add_trace(go.Bar(x=[r["thread"] for r in d["stats"][m]], y=[r["ms"] for r in d["stats"][m]], name=m), row=1, col=c)
f3.update_layout(title="Per-Thread Time on Q1 (P=12, th=4)")

b64 = [(10, 290.9, 99.17), (20, 290.4, 99.10), (30, 290.7, 60.16), (40, 291.1, 33.04), (50, 291.5, 20.10), (60, 290.8, 10.16), (80, 290.8, 4.06)]
b128 = [(20, 290.7, 99.16), (40, 290.3, 99.22), (60, 290.4, 59.44), (80, 290.6, 32.13), (100, 290.7, 17.49), (120, 290.7, 9.25)]
asy = [(50, 290.2, 99.34), (100, 290.1, 99.21), (150, 290.1, 99.31), (200, 290.1, 99.26), (250, 290.1, 99.23), (300, 290.1, 98.83), (350, 290.1, 97.39), (400, 290.2, 95.93)]
series = [("blocking pool=64", b64), ("blocking pool=128", b128), ("async", asy)]

figs = [
    f1, f2, f3,
    go.Figure([go.Scatter(x=[x[0] for x in s], y=[x[1] for x in s], name=n) for n, s in series]).update_layout(title="Stage 2: Rate vs p99 (ms)"),
    go.Figure([go.Scatter(x=[x[0] for x in s], y=[x[2] for x in s], name=n) for n, s in series]).update_layout(title="Stage 2: Rate vs Answered (%)"),
    go.Figure([go.Scatter(x=[x[0] for x in s], y=[x[2] for x in s], name=n) for n, s in series[:2]]).update_layout(title="Stage 2: Blocking pool=64 vs pool=128"),
]

with open("plots/plots.html", "w") as out:
    out.write("<html><body>\n" + "\n".join(f.to_html(full_html=False, include_plotlyjs=(i == 0)) for i, f in enumerate(figs)) + "\n</body></html>")
