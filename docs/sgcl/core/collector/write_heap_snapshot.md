[sgcl](../../README.md) › [core](../README.md) › [collector](README.md)

# sgcl::collector::write_heap_snapshot

```cpp
static expected<void, error_code> write_heap_snapshot(string_view path) noexcept;                  // (1)
static expected<void, error_code> write_heap_snapshot(string_view path,                            // (2)
                                                      const heap_snapshot_options& o) noexcept;
```

Writes the live managed heap to the file at `path` — a [string_view](../aliases.md), which every text converts to
(a string, a literal, a `std::string`) — as a heap snapshot of Chrome DevTools: the `.heapsnapshot` JSON
that V8 writes, which DevTools opens in Memory → Load (and VS Code, and the other readers of the format). The
snapshot is the whole graph at one moment:

- a node per live managed object, named by its type (`Node`, `sgcl::list<int>::Node`), with the bytes of its slot as
  its shallow size; a container's buffer is an `array` named by its element type (`sgcl::tracked_ptr<Node> []`);
  the library's own objects inside its containers are named by what they are (`(hash table node of int)`,
  `(hash table buckets)`, `(deque block of int)`, `(coroutine frame)`, `(immutable::vector leaf of int)`);
- a node per [string](../string/README.md), of V8's type `string`, named `(string)`: no text of a string is in the
  file; with [heap_snapshot_options](../collector-heap_snapshot_options.md)`::strings` true the node is named by the
  string's text (its first 1024 bytes, as V8 names its strings), so that DevTools lists the values under `(string)`;
- an edge per word of an object that points into a live object: a member named by its byte offset (`+8`), an
  element of a buffer by its index (`[3]`, or `[3]+8` for a word inside an element of several words), a
  `weak_ptr`'s cell as a `weak` edge, which DevTools does not count as retaining;
- the roots under the synthetic `(GC roots)`: `(Stack roots)`, an edge per thread and object held by a word of
  that thread's stack (named `thread` and the thread's id), `(unique_ptr objects)`, the objects `unique_ptr`s own,
  and `(root_ptr cells)`, the blocks of cells of `root_ptr`s, in unmanaged memory or in a field of an object that keeps
  itself alive, each with an edge per cell in use.

DevTools computes from these the retained sizes, the dominators and the paths from the roots, what
[get_retained](get_retained.md) and [get_path_to_root](get_path_to_root.md) give for one object at a time; two
snapshots of one run compared in its Comparison view show what a program keeps between them. An object's id comes
from its address, so the same object has the same id in every snapshot of the run.

A full cycle runs first, and the collector is paused while the graph is read, as with
[get_referrers](get_referrers.md); the mutators run on. The graph is read into plain memory, and the file is
written after the pause.

Overload (2) takes the [options](../collector-heap_snapshot_options.md); (1) is (2) with the defaults.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file to write, created or truncated |
| `o` | the [options](../collector-heap_snapshot_options.md): whether the strings' text is written |

## Return value

Nothing on success; the `error_code` of the system (in `std::system_category`) when the file cannot be opened,
written or closed. A file that failed half-way is removed: no part of a snapshot is left behind.

## Complexity

A full cycle, then a walk over the live objects, their words and the stacks; linear in the objects and the edges.

## Exceptions

None.

## Notes

The edges come from the pointer maps of the types ([Pointer maps](../../../garbage_collector/overview.md#pointer-maps)),
which the collector builds by elimination while the program runs: a type's map starts with every word and loses a
word once it is seen holding data. So:

- within one snapshot the maps do not change (the paused collector, which alone removes words, stands after a full
  cycle);
- an edge from a pointer field is in every snapshot: such a field holds null or a managed address and never leaves
  the map;
- a word of data not yet eliminated that happens to hold the address of a live object shows as an edge; the
  collector holds that object through it just the same, so the snapshot shows what really retains memory. Two
  snapshots taken at different times may differ by such edges only, and a conservative type keeps every word and
  shows each one that points into a live object.

The stacks are scanned conservatively, as by the collector: a `(Stack roots)` edge may come from a word a dead frame
left behind as well as from a live local, and the caller's own frames are roots as well.

The strings' text is left out unless `{.strings = true}` asks for it: a snapshot with it holds what the program's
strings hold, passwords, tokens and keys among them, as V8's snapshot of a browser tab does, and is as secret as the
process's memory. A wide string (`u16string`, `u32string`) then shows its units as bytes, as many bytes as it has
units, so the first half or quarter of its text: its object does not say its character type.

The snapshot costs memory in proportion to the objects and the edges, in plain memory while it is made and in the
file: about 40 bytes of JSON a node and 20 an edge, hundreds of megabytes for millions of objects. V8's format keeps
an id and a shallow size in 32 bits: the ids are unique within 16 GB of managed heap, and a slot above 4 GB shows as
4 GB.

One guard at a time: the call waits for a cycle, so it must not be made while a `pause_guard` of
[get_live_objects](get_live_objects.md) or [get_referrers](get_referrers.md) lives on the calling thread, nor from a
destructor of a managed object.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Node {
    tracked_ptr<Node> next;
    int value;
};

int main() {
    unique_ptr head = make_tracked<Node>();
    head->next = make_tracked<Node>();

    auto written = collector::write_heap_snapshot("heap.heapsnapshot");
    println("written: {}", written.has_value());
    string text = io::read_text("heap.heapsnapshot").value();
    println("{}", text.starts_with("{\"snapshot\":"));

    auto failed = collector::write_heap_snapshot("no/such/directory/heap.heapsnapshot");
    println("{}", failed.error().message());
}
```

Output:

```text
written: true
true
No such file or directory
```

## See also

- [heap_snapshot](heap_snapshot.md): the same JSON as a string
- [heap_snapshot_options](../collector-heap_snapshot_options.md): the options
- [get_type_statistics](get_type_statistics.md): the live objects by type, without the edges
- [get_referrers](get_referrers.md), [get_path_to_root](get_path_to_root.md), [get_retained](get_retained.md): one
  object at a time
- [sgcl::collector](README.md)
