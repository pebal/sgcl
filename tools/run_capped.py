#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""A command under a killing cap of memory and of time (DESIGN 1546).

    python3 -I tools/run_capped.py [--mb M] [--seconds S] [--cwd DIR] [--log FILE] [--label L] -- CMD ARGS...

The command starts in a session of its own, so that it and every process it starts make one process group.
Every quarter of a second the tool reads (`ps`) the resident memory of each process of that group and of each
process whose chain of parents leads to the command, and kills them all (SIGKILL) when their sum passes M MiB
or when S seconds have passed; when the command has ended it kills what is left in the group. What it follows
is that group and that chain: a descendant that started a session of its own is followed while its parents
live, but once a parent between it and the command has ended it is the system's child, outside the group and
the chain, and no sample, cap or final kill reaches it (DESIGN 1546, round 1). A SIGTERM, SIGINT or SIGHUP to
the tool (a Ctrl-C; a ctest TIMEOUT only where the test's TIMEOUT_SIGNAL_NAME is SIGTERM, as the two Lean
entries of tests/tools/CMakeLists.txt set it: by default ctest sends none of the three and kills its child's
process tree itself) kills the group and the chain first. A program's own limit does not stand in for it:
Lean's `--memory` stops nothing (probe 1542 measured 1.85 GB under `--memory=100`).

The status is the command's own where it ended by itself (a signal's 128 + its number), 124 where the time
cap ended it, 125 where the memory cap did, 126 where it could not start. One line goes to the standard
error, and with --log is appended to FILE:
    run_capped: label=L status=N wall=S cpu=S max_one_mb=M peak_group_mb=M cap=time|memory|disk|output|none
cpu is the user and system time of the processes it waited for (the command and the children that command
waited for), max_one_mb the largest of them, read from the command's own wait4 (a command run before it in the
same caller never counts; round 6), peak_group_mb the largest sum the samples saw; a process that lives under a
quarter of a second may be missed by the samples, not by cpu and max_one_mb.
Defaults: 8192 MiB, 900 s.

As a library (run(), DESIGN 1546, round 4) it also takes: capture, the command's standard output and error read
through a pipe into the caller's memory (figures["output"], bytes), at most output_mb MiB of it, past which the
group is killed (status 122, cap output); fsize_mb, a cap on the size of each file the command and its children
write (RLIMIT_FSIZE, set in the child before the command starts: a write past it ends the writer by SIGXFSZ); and
watch, (directory, MiB, entries): the directory's files summed at every sample, the group killed when they pass
either figure (status 123, cap disk). Between two samples a writer may pass the disk cap by what the disk takes in
a quarter of a second, each file bounded by fsize_mb.
"""
import os
import resource
import signal
import stat
import subprocess
import sys
import threading
import time

TICK = 0.25


def processes():
    """[(pid, ppid, pgid, rss in KiB)] of every process the user may see"""
    try:
        out = subprocess.run(["ps", "-A", "-o", "pid=,ppid=,pgid=,rss="], capture_output=True, text=True,
                             timeout=30).stdout
    except (OSError, subprocess.SubprocessError):
        return []
    rows = []
    for line in out.splitlines():
        parts = line.split()
        if len(parts) == 4 and all(p.lstrip("-").isdigit() for p in parts):
            rows.append(tuple(int(p) for p in parts))
    return rows


def members(leader, rows):
    """the processes of the leader's group and every descendant of the leader, {pid: rss}"""
    kids = {}
    for pid, ppid, _, _ in rows:
        kids.setdefault(ppid, []).append(pid)
    out = {pid: rss for pid, _, pgid, rss in rows if pgid == leader}
    rss_of = {pid: rss for pid, _, _, rss in rows}
    stack = [leader]
    while stack:
        p = stack.pop()
        if p in rss_of:
            out[p] = rss_of[p]
        stack.extend(k for k in kids.get(p, ()) if k not in out)
    return out


def kill_all(leader):
    """SIGKILL to the group and to every descendant outside it"""
    for pid in members(leader, processes()):
        try:
            os.kill(pid, signal.SIGKILL)
        except (ProcessLookupError, PermissionError):
            pass
    try:
        os.killpg(leader, signal.SIGKILL)
    except (ProcessLookupError, PermissionError):
        pass


def parse(argv):
    opts = {"--mb": "8192", "--seconds": "900", "--cwd": None, "--log": None, "--label": ""}
    args = list(argv)
    while args and args[0] != "--":
        a = args.pop(0)
        if "=" in a and a.split("=", 1)[0] in opts:
            k, v = a.split("=", 1)
            opts[k] = v
        elif a in opts and args:
            opts[a] = args.pop(0)
        else:
            raise SystemExit("run_capped: unknown argument `%s`\n%s" % (a, __doc__))
    if not args or len(args) < 2:
        raise SystemExit("run_capped: no command after `--`\n%s" % __doc__)
    return opts, args[1:]


def dir_usage(path, max_entries):
    """(bytes, entries) of the files under path, links not followed; the count stops past max_entries"""
    total, entries = 0, 0
    for d, dirs, names in os.walk(path):
        for name in dirs + names:
            entries += 1
            if entries > max_entries:
                return total, entries
            try:
                st = os.lstat(os.path.join(d, name))
            except OSError:
                continue
            if stat.S_ISREG(st.st_mode):
                total += st.st_size
    return total, entries


class _Reader(threading.Thread):
    """reads a pipe into memory, at most limit bytes kept; over says that more came"""

    def __init__(self, pipe, limit):
        super().__init__(daemon=True)
        self.pipe, self.limit, self.chunks, self.size, self.over = pipe, limit, [], 0, False

    def run(self):
        try:
            while True:
                b = os.read(self.pipe.fileno(), 1 << 16)
                if not b:
                    return
                if self.size + len(b) > self.limit:
                    self.over = True
                    b = b[:max(0, self.limit - self.size)]
                self.chunks.append(b)
                self.size += len(b)
        except (OSError, ValueError):
            return

    def text(self):
        return b"".join(self.chunks)


def run(cmd, mb, seconds, cwd=None, label="", log=None, stdout=None, stderr=None, env=None, stdin=None,
        capture=False, output_mb=64, fsize_mb=None, watch=None):
    """runs cmd under the caps; returns (status, figures dict). Usable as a library by the tree's tools."""
    t0 = time.monotonic()
    preexec = None
    if fsize_mb is not None:
        limit = fsize_mb * 1024 * 1024

        def preexec():
            resource.setrlimit(resource.RLIMIT_FSIZE, (limit, limit))
    if capture:
        stdout, stderr = subprocess.PIPE, subprocess.STDOUT
    try:
        p = subprocess.Popen(cmd, cwd=cwd, start_new_session=True, stdin=stdin, stdout=stdout, stderr=stderr, env=env,
                             preexec_fn=preexec)
    except OSError as e:
        line = "run_capped: label=%s status=126 cannot start `%s`: %s" % (label, cmd[0], e)
        _report(line, log)
        return 126, {"status": 126, "cap": "none", "wall": 0.0, "cpu": 0.0, "max_one_mb": 0, "peak_group_mb": 0,
                     "output": b""}
    reader = None
    if capture:
        reader = _Reader(p.stdout, output_mb * 1024 * 1024)
        reader.start()
    # the command is reaped by wait4, whose figures are the command's own and those of the children it waited for:
    # the caller's RUSAGE_CHILDREN would hold the largest process of every command the caller ran before this one
    # (round 6: the parser's reading of tools/proof_lean.py, 1.5 GB, stood in every later compile's figure)
    reaped, ended = [], threading.Event()

    def reap():
        try:
            reaped.append(os.wait4(p.pid, 0))
        finally:
            ended.set()
    threading.Thread(target=reap, daemon=True).start()
    previous = {}

    def on_signal(signum, _frame):
        kill_all(p.pid)
        ended.wait(10)
        _report("run_capped: label=%s ended by signal %d: the group killed" % (label, signum), log)
        os._exit(128 + signum)

    for s in (signal.SIGTERM, signal.SIGINT, signal.SIGHUP):
        try:
            previous[s] = signal.signal(s, on_signal)
        except (ValueError, OSError):
            pass   # not the main thread: the caller's own handlers stay
    peak, cap = 0, "none"
    try:
        while True:
            if ended.wait(TICK):
                break
            group = sum(members(p.pid, processes()).values())
            peak = max(peak, group)
            if group > mb * 1024:
                cap = "memory"
            elif time.monotonic() - t0 > seconds:
                cap = "time"
            elif reader is not None and reader.over:
                cap = "output"
            elif watch is not None:
                used, entries = dir_usage(watch[0], watch[2])
                if used > watch[1] * 1024 * 1024 or entries > watch[2]:
                    cap = "disk"
            if cap != "none":
                kill_all(p.pid)
                ended.wait()
                break
        kill_all(p.pid)   # what the command left in its group
        if watch is not None and cap == "none":
            used, entries = dir_usage(watch[0], watch[2])
            if used > watch[1] * 1024 * 1024 or entries > watch[2]:
                cap = "disk"
    finally:
        for s, h in previous.items():
            signal.signal(s, h)
    output = b""
    if reader is not None:
        # every writer of the pipe is gone (the group killed); one left outside the group no longer holds it up
        reader.join(5)
        try:
            p.stdout.close()
        except OSError:
            pass
        reader.join(5)
        output = reader.text()
        if reader.over and cap == "none":
            cap = "output"
    wall = time.monotonic() - t0
    if not reaped:   # wait4 failed (another waiter took the command): no figures of it
        raise OSError("run_capped: the command %d was reaped by another waiter" % p.pid)
    _, wstatus, usage = reaped[0]
    p.returncode = os.waitstatus_to_exitcode(wstatus)
    cpu = usage.ru_utime + usage.ru_stime
    # ru_maxrss counts bytes on macOS and KiB on Linux
    one = usage.ru_maxrss / (1024 * 1024) if sys.platform == "darwin" else usage.ru_maxrss / 1024
    rc = p.returncode
    status = {"time": 124, "memory": 125, "disk": 123, "output": 122}.get(cap, 128 - rc if rc < 0 else rc)
    fig = {"status": status, "cap": cap, "wall": wall, "cpu": cpu, "max_one_mb": round(one),
           "peak_group_mb": round(peak / 1024), "output": output}
    _report("run_capped: label=%s status=%d wall=%.1f cpu=%.1f max_one_mb=%d peak_group_mb=%d cap=%s"
            % (label, status, wall, cpu, fig["max_one_mb"], fig["peak_group_mb"], cap), log)
    return status, fig


def _report(line, log):
    sys.stderr.write(line + "\n")
    sys.stderr.flush()
    if log:
        with open(log, "a") as f:
            f.write(time.strftime("%Y-%m-%dT%H:%M:%S ") + line + "\n")


def main(argv):
    opts, cmd = parse(argv)
    try:
        mb, seconds = int(opts["--mb"]), float(opts["--seconds"])
    except ValueError:
        raise SystemExit("run_capped: --mb takes a whole number of MiB, --seconds a number")
    if mb <= 0 or seconds <= 0:
        raise SystemExit("run_capped: the caps are above zero")
    status, _ = run(cmd, mb, seconds, cwd=opts["--cwd"], label=opts["--label"], log=opts["--log"])
    return status


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
