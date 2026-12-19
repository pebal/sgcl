[sgcl](../../README.md) › [math](../README.md)

# sgcl::math::topological_sorter

```cpp
#include <sgcl/math/graph.h>   // or <sgcl/math.h>

namespace sgcl::math {
    class topological_sorter;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::math::topological_sorter` is the incremental form of a [graph](../graph/README.md)'s order, Python's
`graphlib.TopologicalSorter` after `prepare()`: made by [of](of.md) from a graph, it hands out with [ready](ready.md)
the nodes whose predecessors are all done, takes back with [done](done.md) the nodes finished, and has work while
[active](active.md). The shape of a pool running a DAG: everything `ready()` gives may run at once, and a node's
successors become ready the moment its last predecessor is done, not when a whole level is.

## Rules

- **A handle.** One word to the state: a copy shares it and is equal to it ([operator==](operator_cmp.md)); two
  sorters made by two calls of [of](of.md) are two. A moved-from sorter is the same sorter, a move of the word being
  a copy; a sorter is made only by `of`, so there is no empty one. It takes part in the atomics by its word
  ([atomic](../../core/atomic-handle/README.md)), `atomic<math::topological_sorter>` and
  `atomic_ref<math::topological_sorter>`, compared by identity. The graph is copied by [of](of.md): adding to it
  later does not change the sorter. The graph's copy and the counts of what each node waits for are managed memory,
  and the list of the nodes ready is counted plain memory, given back past 64 KiB as `ready()` empties it and whole
  when the last node is done: a sorter let go of is counted by the collector's trigger either way.
- **Not synchronized.** One thread or task at a time calls it; workers in several tasks call `ready()` and `done()`
  behind the program's [mutex](../../async/mutex/README.md), as graphlib's are behind a lock.
- **`done()` of a node not handed out** (or done already) is the program's mistake: `std::invalid_argument`, the
  node's name in its message escaped.

## Member functions

| Function | Description |
|---|---|
| [of](of.md) | the sorter of a graph, or the cycle it has (static) |

#### Modifiers

| Function | Description |
|---|---|
| [ready](ready.md) | the nodes ready now, each handed out once |
| [done](done.md) | marks a node finished, readying its successors |

#### Observers

| Function | Description |
|---|---|
| [active](active.md) | checks whether a node is not done yet |
| [remaining](remaining.md) | the nodes not done yet |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | checks whether two handles are the same sorter |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/math.h>

using namespace sgcl;

int main() {
    math::graph build;
    build.add("link", {"compile_a", "compile_b"});
    build.add("compile_a", {"generate"});
    build.add("compile_b", {"generate"});
    build.add("package", {"link", "docs"});
    auto s = math::topological_sorter::of(build);
    while (s->active()) {
        auto now = s->ready();
        for (auto& step : now) {
            print("{} ", step);
        }
        println("");
        for (auto& step : now) {
            s->done(step);
        }
    }
}
```

Output:

```text
generate docs 
compile_a compile_b 
link 
package 
```

## See also

- [graph](../graph/README.md): the order at once
- [task_group](../../async/task_group/README.md): the tasks to run the ready nodes in
- [sgcl::math](../README.md)
