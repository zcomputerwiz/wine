#!/usr/bin/env python3
# Copyright 2026 Wine contributors
#
# This library is free software; you can redistribute it and/or
# modify it under the terms of the GNU Lesser General Public
# License as published by the Free Software Foundation; either
# version 2.1 of the License, or (at your option) any later version.
#
# This library is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
# Lesser General Public License for more details.
#
# You should have received a copy of the GNU Lesser General Public
# License along with this library; if not, write to the Free Software
# Foundation, Inc., 51 Franklin St, Fifth Floor, Boston, MA 02110-1301, USA

import collections
import contextlib
import json
import os
from pathlib import Path
import re
import select
import statistics
import subprocess
import sys


WORKLOADS = tuple(tuple(item.split(":")) for item in os.environ.get(
    "DIRLOCK_WORKLOADS", "x86_64:listing,i686:listing,x86_64:lookup,x86_64:small").split(","))
# Tracing a million server calls adds nothing; their count is fixed by the workload.
TRACE_WORKLOADS = tuple(w for w in WORKLOADS if w[0] == "x86_64" and w[1] != "server")
BATCHES = {"listing": 8, "lookup": 4, "small": 4, "server": 10}
PAIRS = 10
HZ = os.sysconf("SC_CLK_TCK")
CALL = re.compile(r'^(\w+)\((.*)')
PIPE = re.compile(r'^\d+<(pipe:\[\d+\])>')


@contextlib.contextmanager
def process(command, **kwargs):
    child = subprocess.Popen(command, **kwargs)
    try:
        yield child
    finally:
        if child.poll() is None:
            child.terminate()
        child.wait(timeout=10)


def line(child, timeout=120):
    ready, _, _ = select.select([child.stdout], [], [], timeout)
    if not ready:
        raise RuntimeError(f"PID {child.pid}: timed out waiting for output")
    result = child.stdout.readline().decode().strip()
    if not result:
        raise RuntimeError(f"PID {child.pid}: unexpected EOF")
    return result


def send(child, text):
    child.stdin.write(text.encode())
    child.stdin.flush()


def ticks(pid):
    fields = Path(f"/proc/{pid}/stat").read_text().rsplit(")", 1)[1].split()
    return int(fields[11]) + int(fields[12])


def pipes(pid):
    result = set()
    for fd in Path(f"/proc/{pid}/fd").iterdir():
        try:
            target = os.readlink(fd)
        except FileNotFoundError:
            continue
        if target.startswith("pipe:["):
            result.add(target)
    return result


def trace_counts(trace, server_pipes):
    lines = trace.read_text().splitlines()
    start, end = (next(index for index, text in enumerate(lines)
                       if 'write(' in text and f'"DIRLOCK_{marker}\\n"' in text)
                  for marker in ("BEGIN", "END"))
    counts = collections.Counter()
    request_pipes = set()
    for text in lines[start + 1:end]:
        match = CALL.match(text)
        if not match:
            continue
        name, args = match.groups()
        counts[name] += 1
        pipe = PIPE.match(args)
        if name in ("write", "writev") and pipe and pipe[1] in server_pipes:
            counts["wineserver requests"] += 1
            request_pipes.add(pipe[1])
    if len(request_pipes) != 1:
        raise RuntimeError(f"{trace}: expected one request pipe, found {request_pipes}")
    return dict(counts)


def measure(build, run, server, arch, workload, kind):
    batches = 1 if kind == "trace" else BATCHES[workload]
    command = [str(build / "wine"), str(run / f"dirlock-{arch}.exe"),
               "cost", workload, str(batches)]
    trace = Path(f"{arch}-{workload}.strace")
    if kind == "trace":
        # The workload runs on the initial thread; don't trace Wine services.
        command = ["strace", "-qq", "-yy", "-s", "32", "-o", str(trace), *command]

    with open(f"{arch}-{workload}.err", "ab") as err, process(
            command, stdin=subprocess.PIPE, stdout=subprocess.PIPE, stderr=err, bufsize=0) as child:
        if line(child) != "DIRLOCK_BEGIN":
            raise RuntimeError("missing workload start marker")
        if kind == "trace":
            server_pipes = pipes(server.pid)
        else:
            before = (ticks(child.pid), ticks(server.pid))
        send(child, "x")
        if line(child) != "DIRLOCK_END":
            raise RuntimeError("missing workload end marker")
        if kind != "trace":
            after = (ticks(child.pid), ticks(server.pid))
        send(child, "x")
        if child.wait(timeout=30):
            raise RuntimeError("Wine workload failed; see its .err log")
    if kind == "trace":
        return trace_counts(trace, server_pipes)
    return [(end - start) * 1000 / (HZ * batches) for start, end in zip(before, after)]


def worker(run, build):
    for name, count in (("listing", 10000), ("small", 20), ("lookup", 32)):
        directory = Path(name)
        directory.mkdir()
        for i in reversed(range(count)):
            (directory / f"File{i:05}.dat").touch()

    with open("server.log", "wb") as log, process(
            [str(build / "server/wineserver"), "-f", "-p"], stderr=log) as server:
        measure(build, run, server, "x86_64", "small", "cpu")
        print(f"ready {server.pid}", flush=True)
        for command in sys.stdin:
            kind, arch, workload = command.split()
            result = measure(build, run, server, arch, workload, kind)
            print(json.dumps(result), flush=True)


def request(child, kind, arch, workload):
    send(child, f"{kind} {arch} {workload}\n")
    return json.loads(line(child))


def dispatch(script, label):
    cpu = min(os.sched_getaffinity(0))
    print(f"CPU {cpu}; /proc tick rate {HZ} Hz; {PAIRS} pairs", flush=True)
    with contextlib.ExitStack() as stack:
        children = {}
        for variant in ("original", "changed"):
            children[variant] = stack.enter_context(process(
                ["bash", script, "outer", f"cost-{label}-{variant}"],
                stdin=subprocess.PIPE, stdout=subprocess.PIPE, bufsize=0,
                env=dict(os.environ, DIRLOCK_CPU=str(cpu))))
        for child in children.values():
            while not line(child, 180).startswith("ready "):
                pass
        for arch, workload in TRACE_WORKLOADS:
            counts = {variant: request(child, "trace", arch, workload)
                      for variant, child in children.items()}
            print(f"TRACE {arch} {workload} {json.dumps(counts, sort_keys=True)}", flush=True)

        for arch, workload in WORKLOADS:
            for child in children.values():
                request(child, "cpu", arch, workload)  # warm up before collecting samples
            samples = {variant: [] for variant in children}
            for pair in range(PAIRS):
                order = list(children)[::1 if pair % 2 == 0 else -1]
                for variant in order:
                    samples[variant].append(request(children[variant], "cpu", arch, workload))
                print(f"PAIR {arch} {workload} {pair + 1} " +
                      json.dumps({key: value[-1] for key, value in samples.items()}), flush=True)
            for variant, results in samples.items():
                summary = [(statistics.median(values), min(values), max(values)) for values in zip(*results)]
                print(f"CPU {arch} {workload} {variant} {summary}", flush=True)
        for child in children.values():
            child.stdin.close()
            if child.wait(timeout=30):
                raise RuntimeError("measurement worker failed")


if __name__ == "__main__":
    if sys.argv[1] == "worker":
        worker(*map(Path, sys.argv[2:]))
    else:
        dispatch(*sys.argv[1:])
