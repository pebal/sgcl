[sgcl](../../README.md) › [core](../README.md) › [collector](README.md)

# sgcl::collector::heap_snapshot

```cpp
static string heap_snapshot() noexcept;                                  // (1)
static string heap_snapshot(const heap_snapshot_options& o) noexcept;    // (2)
```

The live managed heap as a heap snapshot of Chrome DevTools, the same JSON that
[write_heap_snapshot](write_heap_snapshot.md) writes to a file, as a string: for a program that sends it elsewhere
(an HTTP endpoint of a service, a log) or reads it itself. The nodes, the edges and the roots are those of
[write_heap_snapshot](write_heap_snapshot.md), which says what each one is.

A full cycle runs first, and the collector is paused while the graph is read, as with
[get_referrers](get_referrers.md). The graph is read into plain memory and the JSON made after the pause; the string
is made from it last.

Overload (2) takes the [options](../collector-heap_snapshot_options.md); (1) is (2) with the defaults.

## Parameters

| Parameter | Description |
|---|---|
| `o` | the [options](../collector-heap_snapshot_options.md): whether the strings' text is in the snapshot |

## Return value

The snapshot's JSON.

## Complexity

A full cycle, then a walk over the live objects, their words and the stacks; linear in the objects and the edges.

## Exceptions

None.

## Notes

What the pointer maps learned at run time mean for the edges, and what a snapshot costs, are under
[write_heap_snapshot](write_heap_snapshot.md#notes). No text of the program's strings is in the snapshot unless
`{.strings = true}` asks for it; with it the snapshot holds what the strings hold, passwords and tokens among them, as
V8's does. The string holds the whole JSON, and the JSON is made in plain memory first: for a large heap a file is the
cheaper way.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Node {
    tracked_ptr<Node> next;
    int value;
};

int main() {
    unique_ptr head = make_tracked<Node>();
    head->next = make_tracked<Node>();
    head->next->next = make_tracked<Node>();

    auto snapshot = encoding::json::parse(collector::heap_snapshot()).value();
    auto& nodes = snapshot["nodes"];
    auto& strings = snapshot["strings"];
    size_t fields = snapshot["snapshot"]["meta"]["node_fields"].size();
    int named = 0;
    for (size_t i = 0; i < nodes.size(); i += fields) {
        named += strings[size_t(nodes[i + 1].as_int(0))].as_string() == "Node";
    }
    println("{} nodes named Node", named);
}
```

Output:

```text
3 nodes named Node
```

## See also

- [write_heap_snapshot](write_heap_snapshot.md): the same JSON written to a file
- [heap_snapshot_options](../collector-heap_snapshot_options.md): the options
- [get_type_statistics](get_type_statistics.md): the live objects by type, without the edges
- [sgcl::collector](README.md)
