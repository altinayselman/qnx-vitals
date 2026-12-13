# qnx-vitals: a real-time ECG alarm monitor on QNX 8.0

qnx-vitals replays real, cardiologist-annotated ECG recordings into a monitor running on **QNX 8.0**
at the speed they were recorded. It detects every heartbeat, raises deterministic alarms (pause,
bradycardia, tachycardia, signal loss, monitor fault), and measures every frame against a 5 ms
deadline. It is built from QNX primitives: message passing with priority inheritance, timer pulses,
a resource manager, a watchdog, and fixed real-time priorities.

> **Not a medical device.** This is a research and demonstration project. It has not been
> validated for clinical use and must not be used to monitor patients.

- **Demo video (under 3 min):** https://youtu.be/94yxxU-iUa0
- **QNX version:** QNX SDP 8.0 (QNX OS 8.0.0, kernel build 2026/06/05), free non-commercial licence.
- **Target:** QNX 8.0 x86_64 on QEMU 8.2 with KVM (2 vCPUs, 1 GiB), image built with the SDP's
  `mkqnximage --type=qemu`. Every result below was measured on that target.
- **Toolchain:** `qcc` from SDP 8.0 (GCC 12.2, `-Vgcc_ntox86_64`), driven by `scripts/build.sh`.
  The AArch64 variant (`scripts/build.sh aarch64le`) also builds.
- **Data:** [MIT-BIH Arrhythmia Database](https://physionet.org/content/mitdb/1.0.0/) records 100, 203,
  209 and 232 from PhysioNet, Open Data Commons Attribution License v1.0 (see `NOTICE`). The data is
  downloaded and checksum-verified by `tools/fetch-data.sh`; it is not stored in this repository.

## Results (measured on the QNX 8.0 target)

Everything below comes from the logs in `results/raw/`, summarised by `tools/analyze.py` into
`results/summary.json`. A frame is up to 16 ECG samples sent every 5 ms; its **response time** runs
from the moment the frame was due (the replay's timer pulse) to the moment the monitor finished it.

### Four whole records in real time (no load)

| record | rhythm | beats found (Se) | beats correct (+P) | frames | late (> 5 ms) | response p50 / p99.9 / max |
|---|---|---|---|---|---|---|
| 100 | normal sinus rhythm | 99.95 % | 100.00 % | 360,426 | 1 | 18 us / 214 us / 6.8 ms |
| 203 | noisy, multiform PVCs, VT runs | 98.99 % | 99.07 % | 360,584 | 2 | 16 us / 211 us / 9.1 ms |
| 209 | SVT episodes | 100.00 % | 99.96 % | 357,609 | 22 | 22 us / 274 us / 20.6 ms |
| 232 | sick sinus syndrome, pauses up to 6 s | 100.00 % | 99.80 % | 358,033 | 4 | 20 us / 216 us / 38.9 ms |

- **29 of 1,436,652 frames (0.002 %) missed the 5 ms deadline** over two hours of ECG.
- **The real-time decisions are identical to the offline pass**: for all four records the beats
  (sample and decision sample) and every alarm transition equal those of `vitals_offline` over the
  same file, and `vitals_offline` gives byte-identical output on QNX and on a Linux host
  (`results/offline/host_vs_qnx.txt`). Timing can delay a decision; it never changed one.
- **Alarms against the reference alarms** (the same rules applied to the cardiologists' beat
  annotations): record 232, BRADY 157 of 158 and PAUSE 31 of 31 found, no false alarm; record 209,
  TACHY 10 of 10 (3 extra); record 203, TACHY 169 of 180 (13 extra) and one false PAUSE in a noisy
  stretch. Median decision delay after onset: 0.18 s (BRADY, TACHY) and 0.33 s (PAUSE, by design
  3.0 s + 0.30 s).
- **Every alarm reached the supervisor**: 774 of 774 alarm pulses annunciated, median 9-25 us after
  the decision, worst 0.86 ms.

![a 5.9 s pause in record 232](results/fig_232_pause.png)

**About the worst frames.** The work per frame is tiny (p99 12 us). The late frames are frames
where the processing itself took milliseconds (for example 3.9 ms for 16 samples) or where the
frame waited milliseconds before the monitor received it, with nothing else running in the guest.
The target is a virtual machine on a shared Windows workstation, so we attribute them to the host not
running the virtual CPU at that moment (not measured from inside the guest). The replay logs show the same thing from the other side: its 5 ms timer
pulses arrived more than 1.5 periods apart 304 to 1,648 times per 30-minute run.

### Priority inheritance under load (record 203, 10 minutes per run)

`cpu_hog -n 4 -p 10` starts four busy threads at priority 10, the monitor thread's base priority.

| run | channel | late frames | response p50 / p99.9 / max |
|---|---|---|---|
| `ab_noload_203` | priority inheritance, no load | 2 of 119,548 | 18 us / 209 us / 11.5 ms |
| `ab_inherit_203` | priority inheritance, 4 busy threads | 18 of 116,617 | 15 us / 608 us / 11.0 ms |
| `ab_fixed_203` | `_NTO_CHF_FIXED_PRIORITY`, 4 busy threads | **38,969 of 109,619 (35.5 %)** | 4.0 ms / 15.1 ms / 26.6 ms |

The only difference between the last two runs is the flag passed to `ChannelCreate()`. With
inheritance, the receiving thread runs at the sender's priority 40 while it handles a frame and the
load does not touch it. Without it, the thread competes at priority 10 with four busy threads and a
third of the frames are late. In all three runs the beats and alarms equal the offline pass for the
same stretch of the record: the fixed-priority monitor makes the same decisions, later. (The
fixed-priority run has fewer frames because a late replay sends more samples per frame.)

![response time distributions](results/fig_ab_203.png)

### Fault injection (record 232, 120 s, `scripts/target/fault.sh`)

| injected fault (time-stamped with `stamp`) | detected by | alarm | after |
|---|---|---|---|
| `ecg_replay` stopped for 2 s (`kill -STOP`) | monitor (20 ms timer pulse) | SIGNAL_LOSS | **112.8 ms** (limit 100 ms) |
| `vitals_monitor` stopped for 2 s | supervisor (50 ms watchdog) | MONITOR_FAULT | **310.9 ms** (limit 300 ms) |

Both alarms cleared on their own when the process resumed. The one late frame in this run is the
frame that was due while the replay itself was stopped.

### Runs that were repeated

Twice the host ran short of memory and the whole virtual machine was paused. The runs that were in
progress were discarded, kept in `results/invalid/`, and repeated from the start.

### A check after the last change

After the measurements, a bug that only affects replays starting mid-record (`ecg_replay -s`, used by
the demo scenes) was fixed in `vitals_monitor` (`results/raw/recheck_232.*` is a 120 s run with the
fixed binary from the start of record 232; its beats and alarms equal the offline pass). All the
measured runs start at sample 0, where the fix changes nothing.


## Why a real-time OS for this

A bedside monitor has one job that must never be late: noticing that the heart stopped. The
alarm standard for such monitors (IEC 60601-2-27) asks for alarm delays in seconds, but the
software that meets it shares a CPU with displays, networking, logging and updates. On a
general-purpose OS a busy display or a runaway logger can delay the alarm path, and nothing in the
design rules it out.

QNX lets the design rule it out:

- **The alarm path inherits the urgency of its data.** The ECG front-end sends each frame with
  `MsgSend()` at priority 40. The monitor's receiving thread has a base priority of only 10; QNX runs
  it at 40 for exactly as long as it handles that frame. Remove that one property (a channel created
  with `_NTO_CHF_FIXED_PRIORITY`) and the same code, under the same load, misses its deadlines.
- **Decisions depend on data, not on timing.** The detector and the alarm rules run in sample time.
  A late frame delays a decision; it never changes it. The real-time runs reach exactly the same
  beats and alarms as an offline pass over the same record, sample for sample.
- **Nothing fails silently.** A supervisor at priority 60 annunciates every alarm and expects a
  heartbeat pulse every 100 ms. If the monitor hangs, the supervisor raises `MONITOR_FAULT` by itself.
  If the ECG source stops, the monitor raises `SIGNAL_LOSS`.
- **The display can never block an alarm.** Status is published by a resource manager
  (`cat /dev/vitals/status`) running at low priority. It reads a lock-free snapshot, so there is no
  mutex a slow reader could hold against the real-time thread.

## Architecture

```
 ecg_replay (prio 40)            vitals_monitor                              vitals_supervisor (prio 60)
 ------------------              -----------------------------------------   ----------------------------
 timer pulse every 5 ms  --MsgSend frame-->  rt thread (base prio 10,        alarm pulses -> annunciate
 1-2 samples at 360 Hz                       runs at 40 by inheritance)      heartbeat every 100 ms
 MIT-BIH record, real time  <--MsgReply---   QRS detector + alarm rules      watchdog: 300 ms -> MONITOR_FAULT
                                             20 ms timer pulse (prio 45):
                                               SIGNAL_LOSS check, heartbeat --pulse-->
                                             alarm change --MsgSendPulse(prio 50)-->
                                             resmgr thread (prio 10):
                                               /dev/vitals/status, /dev/vitals/strip,
                                               /dev/vitals/channel
 vitals_view (prio 10): reads /dev/vitals/*, draws the ECG and the alarm banner
 cpu_hog: N busy threads at a chosen priority, to load the system
```

| Path | What it is |
|---|---|
| `src/ecg_replay.c` | Replays a record in real time: `timer_create()` with `SIGEV_PULSE`, `MsgReceivePulse()`, `MsgSend()` |
| `src/vitals_monitor.c` | The monitor: `ChannelCreate()` (optionally `_NTO_CHF_FIXED_PRIORITY`), `MsgReceive()`/`MsgReply()`, `MsgSendPulse()`, a timer pulse, and a resource manager (`resmgr_attach()`, `iofunc_*`, `dispatch_*`) |
| `src/vitals_supervisor.c` | Annunciator and watchdog: `name_attach()`, pulses, `timer_create()` |
| `src/qrs.c`, `src/qrs.h` | Streaming QRS detector (Pan-Tompkins family): constant work per sample, no allocation |
| `src/alarms.c`, `src/alarms.h` | Alarm rules in sample time |
| `src/vitals_view.c` | Console bedside view, a plain reader of `/dev/vitals/*` |
| `src/vitals_offline.c` | The same detector and rules over a whole record as fast as possible (scoring, determinism check) |
| `src/cpu_hog.c`, `src/stamp.c` | Load generator; prints `CLOCK_MONOTONIC` for time-stamping fault injections |
| `scripts/build.sh` | Cross-compiles everything with `qcc` |
| `scripts/vm/` | `mkqnximage` image build and the QEMU/KVM launch line |
| `scripts/target/` | On-target scripts: one run, the experiments, fault injection, the demo scenes |
| `tools/` | Data download and conversion, the reference alarm engine, scoring, analysis, figures |
| `results/` | Logs and summaries of every run reported here |

### The detector and the alarm rules

- **QRS detection:** 5 Hz high-pass and 15 Hz low-pass biquads, a 5-point derivative, squaring, a
  150 ms moving-window integration, adaptive signal and noise thresholds, a 200 ms refractory period,
  and a bounded search-back for missed beats. The R peak is placed at the largest band-passed value in
  the integration window. A beat is confirmed at most about 0.26 s after it happens.
- **HR:** 60 / mean of the last 4 RR intervals.
- **TACHY** above 120 bpm (cleared at 115), **BRADY** below 50 bpm (cleared at 53).
- **PAUSE**: no beat for 3.0 s. It is raised once no late-confirmed beat can still fall inside the
  pause (3.0 s + 0.30 s confirmation margin), so it is never raised and withdrawn because of the
  detector's look-ahead. A pause closed by a beat before that margin is still reported, late.
- **SIGNAL_LOSS**: no ECG frame for 100 ms. **MONITOR_FAULT**: no heartbeat for 300 ms (supervisor).

`tools/alarmref.py` implements the same rules in Python. Applied to the cardiologists' beat
annotations it gives the **reference alarms**; `tools/score.py` compares the monitor's alarms with
them, and its beats with the annotated beats (ANSI/AAMI EC57-style 150 ms matching window, scored
from minute 5).

## Build and run (codelab)

Everything below was run on a Windows 11 host with Git Bash and WSL2 (Ubuntu). A Linux host works
the same way.

### 1. Install QNX SDP 8.0 and build a QEMU target

Get the free non-commercial licence and install SDP 8.0 with the QNX Software Center
(<https://www.qnx.com/products/everywhere/>). Then build a QNX 8.0 image for QEMU:

```bash
source ~/qnx800/qnxsdp-env.sh          # Windows cmd: qnxsdp-env.bat
ssh-keygen -t ed25519 -N "" -f ~/qnxvm_key
scripts/vm/make-image.sh ~/qnxvm ~/qnxvm_key.pub
```

`make-image.sh` calls `mkqnximage --type=qemu --arch=x86_64 --cpu=2 --ram=1G` and adds
`/usr/libexec/sshd-auth` to the image, which the current SDP 8.0 OpenSSH needs for logins.

Boot it under KVM (Linux or WSL2; `sudo` if your user cannot open `/dev/kvm`). SSH is forwarded to
`localhost:2222`:

```bash
scripts/vm/run-qemu.sh ~/qnxvm
ssh -i ~/qnxvm_key -p 2222 root@localhost uname -a
# QNX qnxwamr 8.0.0 2026/06/05-16:26:03EDT x86pc x86_64
```

### 2. Get the ECG data

```bash
tools/fetch-data.sh
# 100: fs=360 n=650000 (30.1 min) lead=MLII gain=200.0 annotations=2274 beats=2273
# 203: ... beats=2980   209: ... beats=3005   232: ... beats=1780
```

It downloads the four records from PhysioNet, checks them against PhysioNet's `SHA256SUMS.txt`, and
writes `data/rec/<rec>.ecg` (MLII lead, int16) and `data/rec/<rec>.ref.csv` (the annotations).

### 3. Build for QNX and copy to the target

```bash
scripts/build.sh                       # x86_64; "scripts/build.sh aarch64le" for ARM targets
ssh -i ~/qnxvm_key -p 2222 root@localhost mkdir -p /data/vitals/rec
scp -i ~/qnxvm_key -P 2222 build/x86_64/* scripts/target/*.sh root@localhost:/data/vitals/
scp -i ~/qnxvm_key -P 2222 data/rec/*.ecg root@localhost:/data/vitals/rec/
```

### 4. Watch it work

On the target (`ssh ... root@localhost`, then `cd /data/vitals`):

```sh
./demo.sh pause          # record 232: a 4.2 s pause, then bradycardia
```

![console view](results/fig_view.png)

Or step by step, in three shells:

```sh
./vitals_supervisor                    # shell 1: annunciator + watchdog, priority 60
./vitals_monitor                       # shell 2: prints "ready", serves /dev/vitals
./ecg_replay rec/232.ecg &             # shell 3: real-time replay, 30 min
cat /dev/vitals/status
./vitals_view                          # the bedside view
```

### 5. Reproduce the measurements

```sh
./experiments.sh        # on the target: ~2.6 h (four 30-min records, the load A/B, fault injection)
```

Then on the host:

```bash
scp -i ~/qnxvm_key -P 2222 'root@localhost:/data/vitals/run/*' results/raw/
python3 tools/analyze.py results/raw data/rec results/offline results/summary.json \
    rt_100 rt_203 rt_209 rt_232 ab_noload_203 ab_inherit_203 ab_fixed_203 fault_232
```

The offline pass (`vitals_offline`) can run on the target or on any POSIX host; its output must be
byte-identical on both (it is, for all four records).

## What it does not do

- It is not a diagnostic arrhythmia classifier: the rules use heart rate and pauses only. VT and
  AF are seen only as their rate.
- The thresholds are typical adult defaults, fixed at build time.
- The target is a virtual machine on a busy Windows host. Worst-case response times include the
  hypervisor's scheduling of the virtual CPUs; QNX on real hardware would have a tighter tail.

## Licence

MIT License (`LICENSE`). The ECG data is not included and keeps its own licence (ODC-By 1.0,
see `NOTICE`).
