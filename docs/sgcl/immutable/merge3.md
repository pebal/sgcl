[sgcl](../README.md) › [immutable](README.md)

# sgcl::immutable::merge3

```cpp
namespace sgcl::immutable {
    template<class T, class Conflict>
    vector<T> merge3(const vector<T>& base, const vector<T>& ours, const vector<T>& theirs,                        // (1)
                     Conflict conflict);
    template<class Key, class T, class Hash, class KeyEqual, class Conflict>
    map<Key, T, Hash, KeyEqual> merge3(const map<Key, T, Hash, KeyEqual>& base,                                    // (2)
                                       const map<Key, T, Hash, KeyEqual>& ours,
                                       const map<Key, T, Hash, KeyEqual>& theirs, Conflict conflict);
    template<class Key, class Hash, class KeyEqual>
    set<Key, Hash, KeyEqual> merge3(const set<Key, Hash, KeyEqual>& base, const set<Key, Hash, KeyEqual>& ours,    // (3)
                                    const set<Key, Hash, KeyEqual>& theirs);
}
```

Merges two versions made from `base`, as a version control system merges two branches: the result is `ours` with the
changes `theirs` made to `base`. The changes are found by [diff](diff.md), which skips what a version shares with the
base, so the cost is that of the changes.

1. A vector, as diff3 merges: the parts of `base` each side changed taken in order; a part only one side changed is
   that side's, a part both changed the same way is either's, and where the parts of the two sides overlap (or start
   at one place) and differ, `conflict(base_part, ours_part, theirs_part)`, three vectors, gives what stands there. The
   result is joined from subranges of the three, sharing their subtrees.
2. A map: each key `theirs` added, removed or changed is taken where `ours` left it as `base` had it, and nothing is done
   where `ours` made the same change; where both changed it differently, `conflict(key, base, ours, theirs)` — the three
   values as pointers, null where the key is absent — gives an `optional<T>`: the value, or `nullopt` for the key
   absent. The changes go through a [builder](map-builder/README.md) of `ours`.
3. A set: `ours` with the keys `theirs` added and without the ones it removed; two sides cannot disagree about a key.

## Parameters

| Parameter | Description |
|---|---|
| `base` | the version both sides were made from |
| `ours` | the version the result is made from |
| `theirs` | the version whose changes are taken |
| `conflict` | what stands where both sides changed one thing differently |

## Return value

The merged version: `ours` itself when `theirs` is `base`, `theirs` when `ours` is.

## Complexity

Linear in the changes the two sides made and in the parts they touch; the subtrees a side shares with the base are not
read.

## Exceptions

- What `conflict` and the copy of an element throw, and the `==` of `T` (vector, map).
- (1) `length_error` when the merged vector would hold more than its [max_size](vector/max_size.md) elements, from the
  [concat](vector/concat.md) that joins the parts: only near that bound, which sharing reaches and memory does not.

Nothing changes then: the three are values.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::map<string, int> base = {{"a", 1}, {"b", 2}};
    auto ours = base.set("a", 10);
    auto theirs = base.set("b", 20).set("c", 3).set("a", 100);
    auto merged = immutable::merge3(base, ours, theirs,
        [](const string& key, const int* was, const int* mine, const int* their) {
            println("conflict on {}", key);
            return optional<int>(*mine + *their);
        });
    println("{} {} {}", merged.at("a"), merged.at("b"), merged.at("c"));
}
```

Output:

```text
conflict on a
110 20 3
```

```cpp
#include <sgcl/core.h>
#include <sgcl/immutable.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    immutable::vector<string> base = {"one", "two", "three"};
    auto ours = base.insert(0, "zero");
    auto theirs = base.set(2, "THREE");
    auto merged = immutable::merge3(base, ours, theirs,
        [](const auto& part, const auto& mine, const auto& their) { return mine; });
    println("{}", merged);
}
```

Output:

```text
["zero", "one", "two", "THREE"]
```

## See also

- [diff](diff.md): the differences of two versions
- [map::thaw](map/thaw.md): the builder the changes of a map go through
- [The immutable module](README.md)
