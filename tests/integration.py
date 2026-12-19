"""Run from the project root. Use a scratch inbox and real Linux IPC."""
from pathlib import Path
import tempfile, subprocess as sp, threading, os, signal, time, shutil, hashlib

children=[]
tmp=tempfile.TemporaryDirectory()
root=Path(tmp.name)
for f in Path("bin").iterdir():
    if f.is_file(): shutil.copy(f,root)
paths=[Path("/tmp",x) for x in ("chat_srv_in","chat_out_ali","chat_out_sara","file_req","file_done")]
assert not any(p.exists() for p in paths), "Close the app before testing."

def until(fn,timeout=5):
    end=time.monotonic()+timeout
    while time.monotonic()<end:
        if fn(): return
        time.sleep(.02)
    raise AssertionError([p.events[-5:] for p in children])

def spawn(exe,*args):
    pgid=children[0].pid if children else 0
    p=sp.Popen(["./"+exe,*args],cwd=root,stdin=sp.PIPE,stdout=sp.PIPE,text=True,
               preexec_fn=lambda:os.setpgid(0,pgid))
    children.append(p)
    p.events=[]
    def collect():
        for line in p.stdout: p.events.append(line.strip())
    threading.Thread(target=collect,daemon=True).start()
    return p

def expect(p,s,timeout=5):
    until(lambda:any(s in line for line in p.events),timeout)

def send(p,s):
    p.stdin.write(s+"\n")
    p.stdin.flush()

def stop(p):
    if p.poll() is None:p.send_signal(signal.SIGINT)
    assert p.wait(4)==0

try:
    f=spawn("file_service");expect(f,"READY")
    srv=spawn("chat_server");expect(srv,"READY")
    a=spawn("chat_client","ali","lab");expect(a,"Joined lab")
    b=spawn("chat_client","sara","lab");expect(b,"Joined lab")
    send(a,"MSG\thello")
    for p in (srv,a,b):expect(p,"CHAT\tlab\tali\thello")
    until(lambda:"hello" in (root/"data/history/ali.txt").read_text())
    send(b,"JOIN\tprivate");expect(b,"Joined private")
    send(a,"MSG\troom only");expect(a,"room only")
    time.sleep(.1);assert not any("room only" in s for s in b.events)
    print("PASS room routing, isolation and persistent logger")
    third=spawn("chat_client","ahad","lab");expect(third,"Joined lab")
    send(a,"DM\tsara\tprivate hello")
    expect(b,"DM\tali\tsara\tprivate hello")
    expect(a,"DM\tali\tsara\tprivate hello")
    send(srv,"ANNOUNCE\tPause for lab")
    for peer in (a,b,third):expect(peer,"NOTICE\tPause for lab")
    assert not any("private hello" in e for e in third.events+srv.events)
    until(lambda:"private hello" in (root/"data/history/sara.txt").read_text())
    send(srv,"MUTE\tali");expect(a,"have been muted")
    send(a,"MSG\tsuppressed");expect(a,"Sending blocked")
    send(srv,"MUTE\tali");expect(a,"can send again")
    send(a,"MSG\tallowed");expect(third,"allowed")
    assert not any("suppressed" in e for e in third.events)
    send(srv,"KICK\tahad");expect(third,"DISCONNECTED");stop(third)
    print("PASS 3 users, cross-room DM isolation, saved DM, broadcast, mute and kick")
    send(srv,"FAULT\tprivate");expect(srv,"Closed private")
    send(srv,"RECOVER\tprivate");expect(b,"Room restored")
    send(b,"MSG\tback online");expect(b,"back online")
    print("PASS supervisor worker failure and recovery")
    worker=int(next(s for s in srv.events if s.startswith("ROOMS\tlab ")).split()[2])
    os.kill(worker,signal.SIGKILL);expect(srv,"Closed lab")
    assert not Path("/proc",str(worker)).exists()
    send(a,"JOIN\tlab");send(a,"MSG\trecovered");expect(a,"recovered")
    print("PASS SIGCHLD reaping, closed state and rejoin")
    src=root/"five MB.bin";src.write_bytes(os.urandom(5*1024**2))
    dest=root/"data/inbox/ali"/src.name
    def transfer(i):send(b,f"FILE\tali\t{i}\t{src}")
    transfer(1)
    part=dest.parent/".part-1"
    until(lambda:part.exists() and part.stat().st_size>0)
    os.killpg(f.pid,signal.SIGSTOP);time.sleep(.1)
    n=part.stat().st_size;time.sleep(.3);assert n==part.stat().st_size
    os.killpg(f.pid,signal.SIGCONT);expect(f,"Complete",9)
    assert hashlib.md5(src.read_bytes()).digest()==hashlib.md5(dest.read_bytes()).digest()
    expect(a,"Received five MB.bin")
    print("PASS group pause at",n,"bytes, resume, 5 MiB MD5 and notification")
    # Hold two running workers, then change policy while four jobs wait.
    for j in [10,11]:transfer(j)
    def job(j,state):
        until(lambda:any(e.startswith(f"XFER\t{j}\t") and e.endswith("\t"+state) for e in f.events))
    for j in [10,11]:
        job(j,"Sending");send(f,f"HOLD\t{j}");job(j,"Held")
    time.sleep(.15)
    partial=dest.parent/".part-10"
    count=partial.stat().st_size
    time.sleep(.15);assert count==partial.stat().st_size
    for j,size,priority in [(12,2000000,0),(13,900000,1),(14,1800000,2),(15,1700000,1)]:
        sample=root/f"job-{j}.bin"
        sample.write_bytes(os.urandom(size))
        send(b,f"FILE\tali\t{j}\t{sample}\t{priority}")
        job(j,"Queued")
    send(f,"CANCEL\t15");job(15,"Cancelled")
    send(f,"POLICY\tPriority");expect(f,"POLICY\tPriority")
    send(f,"CANCEL\t11");job(11,"Cancelled");job(14,"Sending")
    send(f,"POLICY\tSJF");expect(f,"POLICY\tSJF")
    job(13,"Sending");job(12,"Sending")
    order=[]
    for e in f.events:
        v=e.split("\t")
        if v[0]=="XFER" and v[1] in ("12","13","14") and v[-1]=="Sending" and v[1] not in order:
            order.append(v[1])
    assert order==["14","13","12"],order
    send(f,"RESUME\t10");job(10,"Complete");job(12,"Complete")
    assert (dest.parent/"10-five MB.bin").read_bytes()==src.read_bytes()
    print("PASS per-job hold/resume, duplicate-safe copy, queued cancellation, Priority then SJF order",order)
    for j in range(2,5):transfer(j)
    until(lambda:len(list(dest.parent.glob(".part-*")))==2)
    time.sleep(.1);assert len(list(dest.parent.glob(".part-*")))==2
    f.send_signal(signal.SIGUSR1);job(2,"Cancelled")
    until(lambda:(dest.parent/".part-4").exists())
    print("PASS two-worker limit, cancellation and queue promotion")
    expect(srv,"Keep-alive from ali",6)
    print("PASS five-second SIGALRM heartbeat")
    stop(srv);expect(a,"DISCONNECTED");stop(a);stop(b);stop(f)
    assert not list(dest.parent.glob(".part-*"))
    assert not any(p.exists() for p in paths)
    print("PASS server disconnect, SIGINT, partial and FIFO cleanup")
finally:
    if children:
        try:os.killpg(children[0].pid,signal.SIGCONT)
        except ProcessLookupError:pass
    for p in reversed(children):
        if p.poll() is None:
            p.send_signal(signal.SIGINT)
            try:p.wait(3)
            except sp.TimeoutExpired:p.kill();p.wait()
    tmp.cleanup()
