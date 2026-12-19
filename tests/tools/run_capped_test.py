#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of tools/run_capped.py (DESIGN 1546): the watchdog over a process group. Each case runs the tool on
a small Python program of its own and checks the status, the summary line and what is left running:

  status_kept     a command that exits 0, and one that exits 3: the status is the command's
  signal_kept     a command killed by SIGTERM from inside: 128 + 15
  no_start        a command that does not exist: 126
  time_cap        a command that sleeps 60 s under --seconds 1: 124 within a few seconds, cap=time
  memory_cap      a command that writes 400 MiB under --mb 100: 125, cap=memory
  memory_child    the same allocation made by a grandchild while the command waits: 125 (the group is summed)
  group_killed    a command that leaves a child sleeping in its group and exits: the child is gone afterwards
  escaped_child   a child that starts a session of its own (outside the group) and sleeps, the command then
                  sleeping past the time cap: the child is killed too (a descendant is followed)
  terminated      a SIGTERM to the tool while its command and the command's child sleep: the tool ends with
                  128 + 15 and its line, the command and the child are gone (round 1, D4)
  log_line        --log FILE gets the summary line with its fields, and --label is in it
  usage           no command after `--`, and a cap of zero: status 1 with a word of why
  capture         run() as a library with capture: the command's output and error read into memory, the status kept
                  (round 4)
  output_cap      a command that writes 3 MiB under output_mb=1: status 122, cap output, at most 1 MiB kept
  fsize_cap       `dd` writing 4 MiB into a file under fsize_mb=1: ended by SIGXFSZ (128 + 25), the file at most
                  1 MiB
  disk_cap        a command that writes 4 MiB into the watched directory and sleeps, under watch=(dir, 1 MiB, 1000):
                  status 123, cap disk; one that makes 2000 entries there under 1000: the same; one that writes 4
                  MiB and ends before the first sample: the same, by the check after its end
  own_figures     run() of a command that takes 300 MiB, then of one that takes next to nothing, in one caller: the
                  first's max_one_mb at least 250, the second's under 100 and its cpu under the first's (each command's
                  own figures, never an earlier command's; round 6)

    tests/tools/run_capped_test.py

The exit status is 0 when every case passes."""
import os
import re
import shutil
import signal
import subprocess
import sys
import tempfile
import time

HERE = os.path.dirname(os.path.abspath(__file__))
TOOL = os.path.join(os.path.dirname(os.path.dirname(HERE)), "tools", "run_capped.py")
PY = sys.executable
sys.path.insert(0, os.path.dirname(TOOL))
sys.dont_write_bytecode = True
import run_capped   # noqa: E402


def capped(args, timeout=60):
    t0 = time.monotonic()
    r = subprocess.run([PY, "-I", TOOL] + args, capture_output=True, text=True, timeout=timeout)
    return r.returncode, r.stderr, time.monotonic() - t0


def alive(pid):
    try:
        os.kill(pid, 0)
    except ProcessLookupError:
        return False
    except PermissionError:
        return True
    # a zombie waiting for a parent that is gone counts as gone
    out = subprocess.run(["ps", "-o", "stat=", "-p", str(pid)], capture_output=True, text=True).stdout.strip()
    return bool(out) and not out.startswith("Z")


def main():
    work = tempfile.mkdtemp(prefix="run_capped_test.")
    failures = []

    def case(name, ok, detail=""):
        print("%-14s %s" % (name, "ok" if ok else "FAILED"))
        if not ok:
            failures.append("%s: %s" % (name, detail))

    rc0, _, _ = capped(["--", PY, "-c", "pass"])
    rc3, _, _ = capped(["--", PY, "-c", "raise SystemExit(3)"])
    case("status_kept", rc0 == 0 and rc3 == 3, "statuses %d, %d" % (rc0, rc3))

    rc, err, _ = capped(["--", PY, "-c", "import os, signal; os.kill(os.getpid(), signal.SIGTERM)"])
    case("signal_kept", rc == 128 + signal.SIGTERM, "status %d %s" % (rc, err))

    rc, err, _ = capped(["--", os.path.join(work, "no-such-program")])
    case("no_start", rc == 126 and "cannot start" in err, "status %d %s" % (rc, err))

    rc, err, wall = capped(["--seconds", "1", "--", PY, "-c", "import time; time.sleep(60)"])
    case("time_cap", rc == 124 and "cap=time" in err and wall < 20, "status %d wall %.1f %s" % (rc, wall, err))

    hog = "import time; b = b'x' * (400 << 20); time.sleep(60)"
    rc, err, wall = capped(["--mb", "100", "--seconds", "50", "--", PY, "-c", hog])
    case("memory_cap", rc == 125 and "cap=memory" in err and wall < 40, "status %d wall %.1f %s" % (rc, wall, err))

    parent = "import subprocess, sys; subprocess.run([sys.executable, '-c', %r])" % hog
    rc, err, wall = capped(["--mb", "100", "--seconds", "50", "--", PY, "-c", parent])
    case("memory_child", rc == 125 and "cap=memory" in err, "status %d wall %.1f %s" % (rc, wall, err))

    pidfile = os.path.join(work, "child.pid")
    leaver = ("import subprocess, sys; p = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(60)']); "
              "open(%r, 'w').write(str(p.pid))" % pidfile)
    rc, err, _ = capped(["--", PY, "-c", leaver])
    pid = int(open(pidfile).read())
    time.sleep(0.5)
    case("group_killed", rc == 0 and not alive(pid), "status %d, the child %s" % (rc, "alive" if alive(pid) else "gone"))
    if alive(pid):
        os.kill(pid, signal.SIGKILL)

    pidfile2 = os.path.join(work, "escaped.pid")
    escaper = ("import subprocess, sys, time; p = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(60)'], "
               "start_new_session=True); open(%r, 'w').write(str(p.pid)); time.sleep(60)" % pidfile2)
    rc, err, _ = capped(["--seconds", "2", "--", PY, "-c", escaper])
    pid2 = int(open(pidfile2).read())
    time.sleep(0.5)
    case("escaped_child", rc == 124 and not alive(pid2), "status %d, the child %s" % (rc, "alive" if alive(pid2) else "gone"))
    if alive(pid2):
        os.kill(pid2, signal.SIGKILL)

    pidfile3 = os.path.join(work, "terminated.pid")
    sleeper = ("import subprocess, sys, time, os; p = subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(60)']); "
               "open(%r + '.tmp', 'w').write('%%d %%d' %% (os.getpid(), p.pid)); os.rename(%r + '.tmp', %r); time.sleep(60)"
               % (pidfile3, pidfile3, pidfile3))
    t = subprocess.Popen([PY, "-I", TOOL, "--seconds", "50", "--", PY, "-c", sleeper], stderr=subprocess.PIPE, text=True)
    deadline = time.monotonic() + 30
    while not os.path.exists(pidfile3) and time.monotonic() < deadline and t.poll() is None:
        time.sleep(0.05)
    t.send_signal(signal.SIGTERM)
    try:
        _, err = t.communicate(timeout=30)
    except subprocess.TimeoutExpired:
        t.kill()
        _, err = t.communicate()
    pids = [int(x) for x in open(pidfile3).read().split()] if os.path.exists(pidfile3) else []
    time.sleep(0.5)
    left = [x for x in pids if alive(x)]
    case("terminated", t.returncode == 128 + signal.SIGTERM and "ended by signal 15" in err and len(pids) == 2
         and not left, "status %s pids %s left %s %s" % (t.returncode, pids, left, err))
    for x in left:
        os.kill(x, signal.SIGKILL)

    log = os.path.join(work, "runs.log")
    capped(["--log", log, "--label", "a label", "--", PY, "-c", "pass"])
    text = open(log).read() if os.path.exists(log) else ""
    case("log_line", re.search(r"run_capped: label=a label status=0 wall=[\d.]+ cpu=[\d.]+ max_one_mb=\d+ "
                               r"peak_group_mb=\d+ cap=none", text) is not None, text)

    rc1, err1, _ = capped(["--mb", "100"])
    rc2, err2, _ = capped(["--seconds", "0", "--", PY, "-c", "pass"])
    case("usage", rc1 == 1 and "no command" in err1 and rc2 == 1 and "above zero" in err2,
         "statuses %d, %d: %s %s" % (rc1, rc2, err1, err2))

    # run() as a library (round 4): the knobs the confined steps of tools/proof_lean.py use
    st, fig = run_capped.run([PY, "-c", "import sys; print('out'); sys.stderr.write('err\\n'); raise SystemExit(4)"],
                             256, 30, capture=True)
    case("capture", st == 4 and fig["output"].replace(b"\r", b"") in (b"out\nerr\n", b"err\nout\n") and
         fig["cap"] == "none", "%d %r" % (st, fig))

    st, fig = run_capped.run([PY, "-c", "import sys, time; sys.stdout.write('x' * (3 << 20)); sys.stdout.flush(); "
                                        "time.sleep(30)"], 256, 50, capture=True, output_mb=1)
    case("output_cap", st == 122 and fig["cap"] == "output" and len(fig["output"]) <= 1 << 20,
         "%d %s %d" % (st, fig["cap"], len(fig["output"])))

    big = os.path.join(work, "big")
    st, fig = run_capped.run(["/bin/dd", "if=/dev/zero", "of=" + big, "bs=65536", "count=64"], 256, 30,
                             stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, fsize_mb=1)
    size = os.path.getsize(big) if os.path.exists(big) else -1
    case("fsize_cap", st == 128 + signal.SIGXFSZ and 0 <= size <= 1 << 20, "%d size %d" % (st, size))

    watched = os.path.join(work, "watched")
    got = []
    for label, prog in (("bytes", "open(%r, 'wb').write(b'x' * (4 << 20)); time.sleep(30)"),
                        ("entries", "[open(%r + '/%%d' %% i, 'w').close() for i in range(2000)]; time.sleep(30)"),
                        ("after exit", "open(%r, 'wb').write(b'x' * (4 << 20))")):
        os.makedirs(watched)
        target = os.path.join(watched, "f") if label != "entries" else watched
        st, fig = run_capped.run([PY, "-c", "import time; " + prog % target], 256, 50,
                                 stdout=subprocess.DEVNULL, watch=(watched, 1, 1000))
        got.append((st == 123 and fig["cap"] == "disk", "%s %d %s" % (label, st, fig["cap"])))
        shutil.rmtree(watched)
    case("disk_cap", all(g[0] for g in got), " ".join(g[1] for g in got))

    # each command's own figures (round 6): the caller's RUSAGE_CHILDREN kept the largest process of every command
    st1, fig1 = run_capped.run([PY, "-c", "import time; b = bytearray(300 << 20); b[::4096] = b'x' * len(b[::4096]); "
                                          "s = sum(range(3000000))"], 1024, 50)
    st2, fig2 = run_capped.run([PY, "-c", "pass"], 1024, 50)
    case("own_figures", st1 == 0 and st2 == 0 and fig1["max_one_mb"] >= 250 and fig2["max_one_mb"] < 100
         and fig2["cpu"] < fig1["cpu"], "%d %d %r %r" % (st1, st2, {k: fig1[k] for k in ("max_one_mb", "cpu")},
                                                       {k: fig2[k] for k in ("max_one_mb", "cpu")}))

    shutil.rmtree(work)
    for f in failures:
        print(f)
    print("run_capped_test: %d of 17 cases failed" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
