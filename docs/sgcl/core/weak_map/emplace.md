[sgcl](../../README.md) › [core](../README.md) › [weak_map](README.md)

# sgcl::weak_map\<Key, T\>::emplace

```cpp
template<class... A>
pair<iterator, bool> emplace(const key_pointer& object, A&&... a)
    noexcept(std::is_nothrow_constructible_v<T, A&&...>);
```

Inserts a value for `object`, constructed in place as `T(std::forward<A>(a)...)`, unless the object has an entry.
The table is searched once: when the object has an entry, nothing is built, neither the value nor the weak
pointer, and `a` is left untouched, so a hit costs a lookup; when it has none, the entry is made with the object's
weak pointer and the value built in it, where the search found its place.

Unlike `std::unordered_map::emplace`, which builds the element first and drops it when the key is taken, it is the
`try_emplace` of `std`: the key is the object, given apart from the value, so the search needs nothing built.

`object` may not be null: a null pointer is not an object, and debug builds assert.

## Parameters

| Parameter | Description |
|---|---|
| `object` | the object to attach the value to |
| `a` | the arguments the value is constructed from |

## Return value

A pair of an iterator to the entry of `object` and `true` when this call inserted it; or the iterator to the entry
already there and `false`.

## Complexity

Constant on average, the erasure of the entries of at most 8 dead objects included.

## Exceptions

What the constructor of `T` throws; none when it is noexcept.

When the constructor of `T` throws, nothing is inserted and the map is as it was.

## Notes

After its search, and its insertion when it inserts, the call erases the entries of at most 8 dead objects whose keys
have come, as every call that changes the map does ([sweep](sweep.md)): the arguments are read before anything is
erased. An object that gets its entry is watched by the
map's expiry queue, one node of 16 bytes, unless the map has it already from an entry erased while the object lived.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Node {
    int id;
};

struct Position {
    double x, y;
};

int main() {
    weak_map<Node, Position> positions;
    tracked_ptr node = make_tracked<Node>(1);

    auto [it, added] = positions.emplace(node, 1.5, 2.0);
    println("{} ({}, {})", added, it->value.x, it->value.y);

    added = positions.emplace(node, 0.0, 0.0).second;  // node has a position: nothing built
    println("{} ({}, {})", added, it->value.x, it->value.y);

    weak_map<Node, string> names;
    names.emplace(node, 3, 'a');  // string(3, 'a')
    println("{}", names[node]);
}
```

Output:

```text
true (1.5, 2)
false (1.5, 2)
aaa
```

## See also

- [insert](insert.md): inserts a copy or a moved value
- [insert_or_assign](insert_or_assign.md): assigns the value when the object has one
- [operator[]](operator_at.md): the value of an object, made when it has none
- [sgcl::weak_map\<Key, T\>](README.md)
