[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md)

# sgcl::mixin::weak_container\<D\>

```cpp
#include <sgcl/core/mixin/weak_container.h>   // or <sgcl/core.h>

namespace sgcl::mixin {
    template<class D>
    class weak_container;
}
```

`sgcl::mixin::weak_container<D>` is the provider of [family::weak_container](../../family/weak_container.md), the
containers of objects held by weak pointers, keyed by the object's identity: [weak_map](../../weak_map/README.md),
[weak_multimap](../../weak_multimap/README.md) and [weak_set](../../weak_set/README.md), and the ones shared by
threads, [concurrent::weak_map](../../../concurrent/weak_map/README.md) and
[concurrent::weak_set](../../../concurrent/weak_set/README.md). An entry whose object is gone is dead in all five:
never found, passed over by the iteration, erased later by the container itself or at once by `sweep`. It declares nothing: a class says what it is in its
`families` line, and [the family's page](../../family/weak_container.md) says how a function takes the five alike.
What the provider carries is the question whose answer is the same in all of them, [contains](contains.md): whether
an object has an entry.

The rest is each container's own, or its table's: `find`, `insert`, `emplace`, `erase` by the object, at an
iterator or (the three of core) by a weak pointer, `count`, `size` (the dead entries not yet erased included),
`empty`, `sweep`, `clear`, `begin` and `end`.
None of the families of the ranges ([the mixins](../README.md)): the iteration walks the live entries only and
gives out the objects as `tracked_ptr`s, not the elements of a range.

## Rules

- **By the object, never by its contents.** A key is a `tracked_ptr` to the object, the class's `key_pointer`; two
  equal objects are two keys. A pointer to a class derived from the key's converts to it.
- **A dead entry has no answer.** A null pointer has no entry, and an object that is gone has none, whether its
  entry has been swept or not.
- **Thread safety is the container's.** The core containers are read concurrently or written by one thread under
  the program's synchronization; the concurrent ones answer from any thread, as their `count` does.
- **Copied only with its class.** The provider holds no state. Its default constructor is public, so an aggregate
  class of the program initializes its base with braces; its copy constructor and assignment are protected, so it is
  never taken by value apart from its class: a container that copies, copies as a whole.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## How it works

An empty base: a container keeps its size and layout, and its copies and moves are as they were. `contains` is
inline in the header and is the container's `count` of the object compared with zero, with no virtual call; for the
maps and the sets that is one search of the object's bucket, for a `weak_multimap` the walk of the object's entries
too. A program that wants the entry itself asks `find`, whose answer is the entry or `end()`, rather than `contains`
and then a search.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The final class, which derives the provider and names itself as the argument (`class weak_set : public mixin::weak_container<weak_set<Key>>`). It gives `key_pointer` and `count` of a `key_pointer`. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | the default constructor, public: a class of the program initializes its base with braces |
| `(copy constructor)`, `operator=` | protected: the provider is never taken by value |

#### Lookup

| Function | Description |
|---|---|
| [contains](contains.md) | checks whether an object has an entry |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Window {
    int id;
};

// A weak container of the program: the windows to redraw, kept in a
// weak_set; contains comes from the provider over count
class redraw_list
: public mixin::weak_container<redraw_list> {
public:
    using key_type = Window;
    using key_pointer = tracked_ptr<Window>;
    using families = sgcl::families<family::weak_container<Window>>;

    void mark(const key_pointer& w) {
        _windows.insert(w);
    }

    size_t count(const key_pointer& w) const { return _windows.count(w); }
    size_t size() const { return _windows.size(); }
    bool empty() const { return _windows.empty(); }
    void sweep() { _windows.sweep(); }
    void clear() { _windows.clear(); }
    auto begin() { return _windows.begin(); }
    auto end() { return _windows.end(); }

private:
    weak_set<Window> _windows;
};

int main() {
    vector<tracked_ptr<Window>> windows = {make_tracked<Window>(1), make_tracked<Window>(2)};
    redraw_list dirty;
    dirty.mark(windows[1]);
    println("{} {} {}", dirty.contains(windows[0]), dirty.contains(windows[1]), dirty.size());
}
```

Output:

```text
false true 1
```

## See also

- [family::weak_container](../../family/weak_container.md): the family, its contract and its members;
  [req::declares](../../req/declares.md)
- [weak_ptr](../../weak_ptr/README.md): what holds the objects
- [the mixins](../README.md), [the families](../../family/README.md)
- `tests/containers/families.cpp`, `tests/concurrent/families.cpp`
