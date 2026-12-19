import os, signal, time, statistics

def benchmark(n):
    children=[]
    timings=[[],[]]
    try:
        for _ in range(n):
            group=children[0] if children else 0
            pid=os.fork()
            if not pid:
                os.setpgid(0,group)
                while True: signal.pause()
            os.setpgid(pid,group)
            children.append(pid)
        for rep in range(16):
            for mode in (rep%2,1-rep%2):
                start=time.perf_counter_ns()
                if mode:
                    for p in children:os.kill(p,signal.SIGSTOP)
                else:os.killpg(children[0],signal.SIGSTOP)
                for p in children:
                    assert os.WIFSTOPPED(os.waitpid(p,os.WUNTRACED)[1])
                timings[mode].append((time.perf_counter_ns()-start)/1e6)
                os.killpg(children[0],signal.SIGCONT)
                for p in children:os.waitpid(p,os.WCONTINUED)
        return [statistics.median(t) for t in timings]
    finally:
        for p in children:os.kill(p,signal.SIGKILL)
        for p in children:os.waitpid(p,0)

