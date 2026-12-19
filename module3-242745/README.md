# G6 • Desktop Chat App

Air University Islamabad, CS-325L, V-A. A local Linux demonstration for one trusted OS account. All logins share one Qt 5 window. Use one instance on the machine. Run from a writable local Linux filesystem, without sudo.

## Build and run on Ubuntu Desktop (24.04 suggested)

Open a terminal inside the extracted G6 directory. On a Windows laptop use an Ubuntu Desktop VM or Ubuntu with working WSLg. Copy the folder to your Linux home first.

```bash
sudo apt update
sudo apt install build-essential pkg-config qtbase5-dev python3 python3-matplotlib
bash run.sh
```

The Makefile builds all seven desktop executables. desktop.pro is for the Qt frontend only. After building, launch with ./bin/desktop or make run. A first build can take a minute. Close using the window's X or Ctrl+C in the launching terminal.

1. Wait for Running. In Chat, log in as ali in lab. Log in as sara in lab without logging ali out.
2. Send hello from sara. Switch Active user to ali. Check Server & Rooms for both users and the message. Change rooms using Join room. To leave, switch rooms or use Leave & log out.
3. On Files, choose a recipient, browse for a file and send. Try Pause All and Resume All during a large transfer. The cancel button targets the oldest active job. The file is in bin/data/inbox/RECIPIENT/. Repeated names get a unique prefix. History is appended to bin/data/history/USER.txt.
4. Stop on Server & Rooms disconnects the clients. Start it again and log back in. Close the whole app to stop file workers too.

## Tests and experiments

Close any running copy first. Run from G6. The smoke test writes demo1/demo2 history. The other integration tests use temporary directories.

```bash
make test
bash tests/walkthrough.sh
make graphs
```

The walkthrough records the three panels in docs/screens and compares delivered bytes. The algorithms are independent C++ workload simulations. The process-group benchmark uses actual children. Results go to experiments/results. The PDF records one run.

## Kernel

The kernel is a separate lab exercise. The desktop runs on Linux. Install the RISC-V tools and QEMU 7.2 or newer.

```bash
sudo apt install build-essential git patch perl bc gcc-riscv64-unknown-elf binutils-riscv64-unknown-elf qemu-system-misc gdb-multiarch
bash kernel/run.sh
```

At the xv6 prompt run priotest, sctest and w2test on separate lines. Exit QEMU with Ctrl+A then X. For just one change use bash kernel/run.sh priotest (or sctest or w2test). Each run extracts a fresh tree under kernel/build. To edit and rebuild the included combined source use make -C kernel/xv6 CPUS=1 qemu. Do not stack individual patches. Each starts from the same baseline.

Upstream base is MIT PDOS xv6-riscv, riscv branch, https://github.com/mit-pdos/xv6-riscv. The exact baseline is frozen in kernel/base.tar.gz with its LICENSE, also present in kernel/xv6. Verify with sha256sum -c kernel/SHA256SUMS. This tree uses kexit, kwait and pause. Other xv6 revisions may need porting.

## Scope and assessment

This is an AI-assisted reference implementation. The proposal lists assigned responsibilities, not verified authorship. Follow the instructor's own-work policy. Do not submit generated work unchanged as your own or fabricate commit history. Every member should independently implement and understand their part, commit genuine changes, and demonstrate on the target machine. See G6_Guide.pdf for the file map, experiments, viva notes, limitations and troubleshooting.
