#!/usr/bin/env python3
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#
# The invariants of V8's heap snapshot format that Chrome DevTools relies on,
# checked on a .heapsnapshot that collector::write_heap_snapshot wrote
# (tests/core/heap_snapshot.cpp runs it): the meta fields, the node and
# edge arrays whole and matching their counts, every to_node the first
# field of a node, the edge counts of the nodes adding up to the edges,
# every type and string index in range, the synthetic root first and the
# ids of 32 bits. Prints "ok", the counts, and exits 0; a line per fault
# and exit 1 otherwise.
#
#   python3 heap_snapshot_check.py <file.heapsnapshot> [--no-internal-names]
#
# --no-internal-names: also a fault when a node's name holds "detail::", a
# type of the library's own that the writer did not name for a reader.
import json
import sys


def check(doc, internal_names=True):
    faults = []
    snapshot = doc["snapshot"]
    meta = snapshot["meta"]
    nf = len(meta["node_fields"])
    ef = len(meta["edge_fields"])
    if meta["node_fields"] != ["type", "name", "id", "self_size", "edge_count", "trace_node_id", "detachedness"]:
        faults.append("node_fields %r" % meta["node_fields"])
    if meta["edge_fields"] != ["type", "name_or_index", "to_node"]:
        faults.append("edge_fields %r" % meta["edge_fields"])
    node_types = meta["node_types"][0]
    edge_types = meta["edge_types"][0]
    nodes, edges, strings = doc["nodes"], doc["edges"], doc["strings"]
    for key in ("trace_function_infos", "trace_tree", "samples", "locations"):
        if not isinstance(doc.get(key), list):
            faults.append("no array %s" % key)
    if len(nodes) % nf or len(nodes) // nf != snapshot["node_count"]:
        faults.append("%d node fields for node_count %d" % (len(nodes), snapshot["node_count"]))
    if len(edges) % ef or len(edges) // ef != snapshot["edge_count"]:
        faults.append("%d edge fields for edge_count %d" % (len(edges), snapshot["edge_count"]))
    if not all(isinstance(s, str) for s in strings):
        faults.append("a string that is not one")
    if any(not isinstance(v, int) or v < 0 for v in nodes) or any(not isinstance(v, int) or v < 0 for v in edges):
        faults.append("a field that is not a non-negative integer")
        return faults
    total = 0
    ids = set()
    for i in range(0, len(nodes) - nf + 1, nf):
        t, name, nid, size, count = nodes[i:i + 5]
        if t >= len(node_types):
            faults.append("node %d: type %d" % (i // nf, t))
        if name >= len(strings):
            faults.append("node %d: name %d" % (i // nf, name))
        if nid >= 1 << 32 or size >= 1 << 32:
            faults.append("node %d: id or size past 32 bits" % (i // nf))
        if nid in ids:
            faults.append("node %d: id %d twice" % (i // nf, nid))
        ids.add(nid)
        total += count
    if total != len(edges) // ef:
        faults.append("the edge counts add up to %d for %d edges" % (total, len(edges) // ef))
    for i in range(0, len(edges) - ef + 1, ef):
        t, name, to = edges[i:i + 3]
        if t >= len(edge_types):
            faults.append("edge %d: type %d" % (i // ef, t))
            continue
        if edge_types[t] not in ("element", "hidden") and name >= len(strings):
            faults.append("edge %d: name %d" % (i // ef, name))
        if to % nf or to >= len(nodes):
            faults.append("edge %d: to_node %d" % (i // ef, to))
    if nodes and node_types[nodes[0]] != "synthetic":
        faults.append("the first node is not the synthetic root")
    if not internal_names:
        for i in range(0, len(nodes) - nf + 1, nf):
            if node_types[nodes[i]] != "string" and "detail::" in strings[nodes[i + 1]]:
                faults.append("node %d: an internal name %r" % (i // nf, strings[nodes[i + 1]]))
    return faults


def main():
    with open(sys.argv[1], encoding="utf-8") as f:
        doc = json.load(f)
    faults = check(doc, internal_names="--no-internal-names" not in sys.argv[2:])
    for fault in faults[:20]:
        print(fault)
    if faults:
        return 1
    print("ok: %d nodes, %d edges, %d strings" % (doc["snapshot"]["node_count"], doc["snapshot"]["edge_count"], len(doc["strings"])))
    return 0


if __name__ == "__main__":
    sys.exit(main())
