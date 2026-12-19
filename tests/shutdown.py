"""Send a terminal-style SIGINT to the GUI while the worker group is stopped."""
import os, signal, shutil, tempfile, subprocess, time
from pathlib import Path
with tempfile.TemporaryDirectory() as folder:
    here=Path(folder)
    for p in Path("bin").iterdir():
        if p.is_file():shutil.copy(p,here)
    with (here/"lab.bin").open("wb") as f:f.truncate(5*1024**2)
    proc=subprocess.Popen([here/"desktop","--walkthrough"],env=dict(os.environ,QT_QPA_PLATFORM="offscreen"))
    try:
        deadline=time.monotonic()+6
        while not (here/"files.png").exists():
            assert time.monotonic()<deadline and proc.poll() is None
            time.sleep(.02)
        time.sleep(.1)
        assert list(here.glob("data/inbox/sara/.part-*"))
        children=[]
        for entry in Path("/proc").glob("[0-9]*/stat"):
            try: fields=entry.read_text().rsplit(")",1)[1].split()
            except (PermissionError,FileNotFoundError,ProcessLookupError):continue
            if int(fields[1])==proc.pid:children.append(entry.parent.name)
        assert len(children)>=4
        assert all(Path("/proc",pid,"stat").read_text().split()[2]=="T" for pid in children)
        group=os.getpgid(int(children[0]))
        proc.send_signal(signal.SIGINT)
        assert proc.wait(5)==0
        assert not list(here.glob("data/inbox/sara/.part-*"))
        for name in ("chat_srv_in","chat_out_ali","chat_out_sara","file_req","file_done"):
            assert not Path("/tmp",name).exists()
        try:os.killpg(group,0)
        except ProcessLookupError:pass
        else:raise AssertionError("group still present")
        print("PASS GUI SIGINT while paused, no process group, partial file or FIFO left")
    finally:
        if proc.poll() is None:proc.terminate();proc.wait(5)
