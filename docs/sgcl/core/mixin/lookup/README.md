[sgcl](../../../README.md) › [core](../../README.md) › [mixin](../README.md)

# sgcl::mixin::lookup\<D\>

```cpp
#include <sgcl/core/mixin/lookup.h>   // or <sgcl/core.h>

namespace sgcl::mixin {
    template<class D>
    class lookup;
}
```

`sgcl::mixin::lookup<D>` is the provider of [family::lookup](../../family/lookup.md): it gives a map the reads by
its key that `std::map` makes a program write by hand — the value as a copy in an optional, as a pointer into the
map, or a default when the key is absent, one search each and no exception. It declares nothing: a class says it is
a map in its `families` line, and [the family's page](../../family/lookup.md) says how a function takes it ([the
mixins](../README.md)). [sorted_map](../../sorted_map/README.md),
[sorted_multimap](../../sorted_multimap/README.md), [map](../../map/README.md),
[multimap](../../multimap/README.md), [ordered_map](../../ordered_map/README.md),
[flat_map](../../flat_map/README.md), [flat_multimap](../../flat_multimap/README.md) and
[immutable::map](../../../immutable/map/README.md) derive it.

The reads go through `D::find(key)`, an iterator, `end()` when absent, as every `find` of the library. A map
whose iterator costs more than a pointer to the value (immutable's carries a path of nodes) gives the mixin a
private `_value_of(key)`, the pointer, null when absent, and the reads go through that. The keys and the values
are views over the map's own range of pairs; `for_each` over the pairs is
[mixin::container_ops](../container_ops/README.md)'s.

## Rules

- A key of another type is accepted wherever the map's `find` is transparent: a `string` key is looked up by a
  literal or a view, and no string is made for the search.
- A map with several values per key (a multimap) gives the first by `get`, `try_get` and `value_or`, and all of
  them by [values_of](values_of.md), which exists where `equal_range` does.
- Thread safety is the map's: the members read it as its `find` does.
- **Copied only with its class.** The provider holds no state. Its default constructor is public, so an aggregate
  class of the program initializes its base with braces; its copy constructor and assignment are protected, so it is
  never taken by value, and a map copies as a whole.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The final class, which derives the provider and names itself as the argument (`class map : public mixin::lookup<map<Key, T, Hash, KeyEqual>>`): it gives `find(key)` and `end()`, or a private `_value_of(key)`, its `mapped_type`, and iterates over its pairs. Its types name the members' results, each through a parameter of the member's own (the key's type, or one that defaults to `D`), so a signature is read at the call, when `D` is complete, and the provider is instantiated while `D` is not yet complete. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | the default constructor, public: a class of the program initializes its base with braces |
| `(copy constructor)`, `operator=` | protected: the provider is never taken by value |

#### Lookup

| Function | Description |
|---|---|
| [get](get.md) | a copy of the value under a key, an empty optional when absent |
| [try_get](try_get.md) | a pointer to the value under a key, null when absent |
| [value_or](value_or.md) | the value under a key, or a default |
| [contains_key](contains_key.md) | checks whether the map has a value under a key |
| [values_of](values_of.md) | every value under a key, as a range |

#### Views

| Function | Description |
|---|---|
| [keys](keys.md) | the keys as a range, in the map's order |
| [values](values.md) | the values as a range, in the map's order |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// A map of the program: its pairs in a vector, found by a walk; get,
// value_or, contains_key and keys come from the provider over find and end
class port_table
: public mixin::lookup<port_table> {
public:
    using key_type = string;
    using mapped_type = int;
    using value_type = pair<string, int>;
    using families = sgcl::families<family::lookup<value_type>>;

    void add(const string& name, int port) {
        _ports.push_back({name, port});
    }

    auto begin() const { return _ports.begin(); }
    auto end() const { return _ports.end(); }

    auto find(const string& name) const {
        auto it = _ports.begin();
        while (it != _ports.end() && it->first != name) {
            ++it;
        }
        return it;
    }

private:
    vector<value_type> _ports;
};

int main() {
    port_table ports;
    ports.add("http", 80);
    ports.add("https", 443);
    println("{} {} {}", *ports.get("https"), ports.value_or("ftp", 0), ports.contains_key("http"));
    for (const string& name : ports.keys()) {
        print("{} ", name);
    }
    println();
}
```

Output:

```text
443 0 true
http https 
```

## See also

- [family::lookup](../../family/lookup.md): the family, whose members a function takes to call these members;
  [req::declares](../../req/declares.md)
- [the mixins](../README.md), [the families](../../family/README.md); the maps' own `find`, `at`, `contains`, which
  `mixin::lookup` builds on
- `tests/core/mixin.cpp`
