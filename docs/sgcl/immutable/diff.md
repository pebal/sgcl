[sgcl](../README.md) › [immutable](README.md)

# sgcl::immutable::diff

```cpp
namespace sgcl::immutable {
    template<class T, class Added, class Removed, class Changed>
    void diff(const vector<T>& old, const vector<T>& now, Added on_added, Removed on_removed,              // (1)
              Changed on_changed);
    template<class Key, class T, class Hash, class KeyEqual, class Added, class Removed, class Changed>
    void diff(const map<Key, T, Hash, KeyEqual>& old, const map<Key, T, Hash, KeyEqual>& now,              // (2)
              Added on_added, Removed on_removed, Changed on_changed);
    template<class Key, class Hash, class KeyEqual, class Added, class Removed>
    void diff(const set<Key, Hash, KeyEqual>& old, const set<Key, Hash, KeyEqual>& now,                    // (3)
              Added on_added, Removed on_removed);
}
```

Calls a function for each difference between `old` and `now`, two versions of one container. The two are walked
together, and a subtree they share (one node address is one subtree) is skipped without a look inside: the cost is that
of the parts that differ, not of the sizes, so a version and the next one of a large vector or map, a change apart, cost
a path. What a user interface redraws, a server sends to its clients as a delta, an audit log records.

1. A vector: the two sequences of subtrees are aligned by identity — the subtrees at both ends that are one subtree
   stripped, the rest opened a level, the higher ones first, until the part that differs is leaves — and there the
   elements are compared with `==`, the equal ones at both ends of the part stripped and the rest paired by position.
   `on_changed(i, was, now)` for an element of `now` at `i` in the place of another, `on_added(i, e)` for an element of
   `now` at `i` that is new, `on_removed(i, e)` for an element of `old` at `i` that is gone, in the order of the
   positions. An insertion or an erasure in the middle reports itself alone: the subtrees after it are the same
   nodes, whatever positions they moved to. The parts are what the history of the versions made them, not a
   shortest edit script.
2. A map: the two tries walked slot by slot; `on_added(e)` for an element whose key `old` has not, `on_removed(e)` for
   one whose key `now` has not, `on_changed(was, now)` for a key whose value differs (by `==`), in the order of the trie.
3. A set: `on_added(key)` and `on_removed(key)`.

## Parameters

| Parameter | Description |
|---|---|
| `old` | the earlier version |
| `now` | the later version |
| `on_added` | called with what `now` has and `old` has not (a vector's with its position in `now` first) |
| `on_removed` | called with what `old` has and `now` has not (a vector's with its position in `old` first) |
| `on_changed` | called with the element of `old` and the one of `now` in its place (a vector's with the position in `now` first) |

## Return value

None.

## Complexity

Linear in the parts of the two versions that differ: a shared subtree costs one comparison; within a part of a
vector, every element of the part once or twice.

## Exceptions

What the callbacks throw, and the `==` of `T` (vector, map). The versions are values: nothing changes.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::vector<int> v1;
    for (int i : range(1000)) {
        v1 = v1.push_back(i);
    }
    auto v2 = v1.insert(500, -1).set(10, 99);
    immutable::diff(v1, v2,
        [](size_t i, int x) { println("+ {} {}", i, x); },
        [](size_t i, int x) { println("- {} {}", i, x); },
        [](size_t i, int was, int now) { println("~ {} {} -> {}", i, was, now); });
}
```

Output:

```text
~ 10 10 -> 99
+ 500 -1
```

```cpp
#include <sgcl/core.h>
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::map<string, int> v1 = {{"a", 1}, {"b", 2}, {"c", 3}};
    auto v2 = v1.set("b", 20).erase("c").set("d", 4);
    sorted_set<string> lines;  // the trie's order is the hashes': sorted for the page
    immutable::diff(v1, v2,
        [&](const auto& e) { lines.insert(string("+ ") + e.first); },
        [&](const auto& e) { lines.insert(string("- ") + e.first); },
        [&](const auto& was, const auto& now) { lines.insert(string("~ ") + was.first); });
    for (const auto& line : lines) {
        println("{}", line);
    }
}
```

Output:

```text
+ d
- c
~ b
```

## See also

- [merge3](merge3.md): the three-way merge of two versions made from one
- [vector](vector/README.md), [map](map/README.md), [set](set/README.md)
- [The immutable module](README.md)
