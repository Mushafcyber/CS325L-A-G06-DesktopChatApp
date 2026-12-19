from pathlib import Path
import os, signal, time, statistics, subprocess, csv, collections
import matplotlib
matplotlib.use("Agg")
import matplotlib.pyplot as plt

root=Path(__file__).resolve().parent
out=root.parent/"graphs"
out.mkdir(exist_ok=True)
data=collections.defaultdict(list)
for line in subprocess.check_output([root.parent/"bin/models"],text=True).splitlines():
    name,x,a,b=line.split(",")
    data[name].append((int(x),float(a),float(b)))

import sys
sys.path.insert(0,str(root.parent/"extra-feature"))
from benchmark import benchmark

for n in range(2,21,2):
    data["pause"].append((n,*benchmark(n)))

labels={
 "server":("Queued messages","Mean wait (ms)","FCFS","Round Robin"),
 "client":("Buffer allocations","Wasted memory (%)","First-Fit","Best-Fit"),
 "files":("Queued transfers","Mean wait (s)","SJF","Priority"),
 "pause":("Processes in group","Median stop time (ms)","killpg","kill loop")}
for key,rows in data.items():
    x,y,a,b=labels[key]
    with (out/(key+".csv")).open("w") as f:
        writer=csv.writer(f)
        writer.writerow([x,a+" / "+y,b+" / "+y])
        writer.writerows(rows)
    fig,ax=plt.subplots(figsize=(7,3.3),layout="constrained")
    for k,color,title,marker in [(1,"#08786e",a,"o"),(2,"#bf512c",b,"s")]:
        ax.plot([r[0] for r in rows],[r[k] for r in rows],marker=marker,ms=4,color=color,label=title)
    ax.set(xlabel=x,ylabel=y,ylim=(0,None))
    ax.spines[["top","right"]].set_visible(False)
    ax.grid(axis="y",alpha=.22)
    ax.legend(frameon=False,ncol=2,loc="upper left",bbox_to_anchor=(0,1.18))
    fig.savefig(out/(key+".png"),dpi=180)
    plt.close(fig)
    print(key,rows[-1])
