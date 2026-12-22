#!/usr/bin/env python3
"""Prints "<cpu ids, comma-separated> <available memory in KiB>": the CPUs and
the memory that this process may use, within the limits of its cgroups (v2).

With a CPU quota, no more ids are listed than the quota has CPUs."""
import os
import sys


def read(path):
    try:
        with open(path) as f:
            return f.read().split()
    except OSError:
        return []


def cgroups(root, membership):
    """The cgroup of this process and its parents, up to the root."""
    path = "/"
    for line in read(membership):
        if line.startswith("0::"):
            path = line[3:]
    path = os.path.normpath("/" + path.strip("/"))
    while True:
        yield root + path.rstrip("/")
        if path == "/":
            return
        path = os.path.dirname(path)


def resources(ids, meminfo="/proc/meminfo", root="/sys/fs/cgroup",
              membership="/proc/self/cgroup"):
    fields = read(meminfo)
    memory = int(fields[fields.index("MemAvailable:") + 1])
    cpus = len(ids)
    for group in cgroups(root, membership):
        limit = read(group + "/memory.max")
        used = read(group + "/memory.current")
        if limit and used and limit[0] != "max":
            stat = read(group + "/memory.stat")
            cache = (int(stat[stat.index("inactive_file") + 1])
                     if "inactive_file" in stat else 0)
            free = int(limit[0]) - max(0, int(used[0]) - cache)
            memory = min(memory, max(0, free) // 1024)
        quota = read(group + "/cpu.max")
        if len(quota) == 2 and quota[0] != "max":
            cpus = min(cpus, max(1, int(quota[0]) // int(quota[1])))
    return ids[:cpus], memory


if __name__ == "__main__":
    ids, memory = resources(sorted(os.sched_getaffinity(0)), *sys.argv[1:])
    print(",".join(map(str, ids)), memory)
