# The concurrent module's tables for tools/move_bodies.py (DESIGN 570/571)
# No HIDDEN: the containers are templates (their layout is the program's),
# and the state of every non-template type is read by its per-element hot
# path, inline: the sketches' add/contains/estimate (one hash and a few
# relaxed atomics on their words), counter's add (one relaxed fetch_add on
# the thread's cell). Their layout is frozen instead (DESIGN 571 point 3),
# the asserts written by tools/layout_asserts.py from the tables below.
# LAYOUT_STATES: (header, the type as the layout dump names it, its name in
# the header), the asserts inside the type; LAYOUT_HANDLES: (header, one
# instantiation spelled in namespace sgcl), the asserts at the header's end
LAYOUT_STATES = [
    ("sgcl/concurrent/bloom_filter.h", "sgcl::concurrent::detail::BloomState", "BloomState"),
    ("sgcl/concurrent/count_min_sketch.h", "sgcl::concurrent::detail::CmsState", "CmsState"),
    ("sgcl/concurrent/hyperloglog.h", "sgcl::concurrent::detail::HllState", "HllState"),
    ("sgcl/concurrent/counter.h", "sgcl::concurrent::detail::CounterCell", "CounterCell"),
    ("sgcl/concurrent/counter.h", "sgcl::concurrent::counter", "counter"),
]
LAYOUT_HANDLES = [
    ("sgcl/concurrent/bloom_filter.h", "concurrent::bloom_filter"),
    ("sgcl/concurrent/count_min_sketch.h", "concurrent::count_min_sketch"),
    ("sgcl/concurrent/hyperloglog.h", "concurrent::hyperloglog"),
    ("sgcl/concurrent/map.h", "concurrent::map<int, int>"),
    ("sgcl/concurrent/set.h", "concurrent::set<int>"),
    ("sgcl/concurrent/sorted_map.h", "concurrent::sorted_map<int, int>"),
    ("sgcl/concurrent/sorted_set.h", "concurrent::sorted_set<int>"),
    ("sgcl/concurrent/queue.h", "concurrent::queue<int>"),
    ("sgcl/concurrent/bounded_queue.h", "concurrent::bounded_queue<int>"),
    ("sgcl/concurrent/spsc_queue.h", "concurrent::spsc_queue<int>"),
    ("sgcl/concurrent/stack.h", "concurrent::stack<int>"),
    ("sgcl/concurrent/priority_queue.h", "concurrent::priority_queue<int>"),
    ("sgcl/concurrent/cache.h", "concurrent::cache<int, int>"),
    ("sgcl/concurrent/copy_on_write.h", "concurrent::copy_on_write<int>"),
]
# The include diet (DESIGN 572, 2026-10-13): the bodies over 3 lines that
# stayed for being called from a hot path, none of them per element: a
# sketch's merge, clear, clone and shape (once per call, a loop over the
# words), the false-positive rate (a popcount of every word), counter's
# _grow (once per counter, at the first collision)
FORCE_MOVE = {
    "sgcl/concurrent/bloom_filter.h": ("false_positive_rate", "merge", "clear", "clone", "bloom_filter"),
    "sgcl/concurrent/count_min_sketch.h": ("merge", "clear", "clone", "count_min_sketch", "_shape"),
    "sgcl/concurrent/hyperloglog.h": ("merge", "clear", "clone"),
    "sgcl/concurrent/counter.h": ("_grow",),
}
# never moved: the generated layout asserts (tools/layout_asserts.py), which
# check the program's own view of a frozen layout (header_budget.txt: inline
# * _abi_layout)
KEEP = {h: ("_abi_layout",) for h in ("sgcl/concurrent/bloom_filter.h", "sgcl/concurrent/count_min_sketch.h",
                                      "sgcl/concurrent/counter.h", "sgcl/concurrent/hyperloglog.h")}
