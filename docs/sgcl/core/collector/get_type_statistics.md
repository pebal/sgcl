[sgcl](../../README.md) › [core](../README.md) › [collector](README.md)

# sgcl::collector::get_type_statistics

```cpp
static std::vector<type_statistics> get_type_statistics() noexcept;
```

The live objects by type after a full cycle ([type_statistics](../collector-type_statistics.md)): what a heap that
grows is made of. Objects are listed by their type; the buffers of the containers (`vector`, `dynamic_array<T>`, the
maps of `deque`, the buckets of the hash tables) by their array type, `typeid(T[])` for elements `T`, with
`buffers == true`, the slot they occupy as their bytes and no pages, since the pages of buffers belong to size
classes rather than to a type. Sorted by `live_bytes`, descending, then by `live_objects`. Of each type's live
objects, `unique_objects` are those a [unique_ptr](../unique_ptr/README.md) owns: they are counted by this call, in
its walk over the pages, and by no cycle of the collector, which pays nothing for them.

Like [get_live_objects](get_live_objects.md): a full cycle runs first, the caller's dead frames are zeroed, the
caller waits for the cycle.

## Parameters

None.

## Return value

One [type_statistics](../collector-type_statistics.md) per type with live objects, in a `std::vector`.

## Complexity

A full cycle, then linear in the pages of the heap, the number of live objects and the number of types.

## Exceptions

None.

## Notes

The list is a `std::vector`, made while the collector is paused, when an allocation on the managed heap could wait
for the cycle the pause holds back. The function is declared always-inline, so that no frame of its own lies
between the caller and the stack it zeroes. It blocks the caller, so a destructor of a managed object does not
call it.

In a program linked with the shared library, the library and the program each have a `std::type_info` of a type of
the library, and an object records the one of the code that created it. A type whose objects both made is still one
row, its objects and bytes counted together, and its `type` is either image's `std::type_info`: `type == &typeid(T)`
written in the program may then be `false` for that row, while the names of the two are equal. The rows are joined
by the names of the types, as [is](../tracked_ptr/is.md), [any_cast](../any/any_cast.md) and
[target](../function/target.md) compare them, with the same exception: a name the comparison takes for one of
internal linkage without being one (an identifier ending in `L` before the length of the next, an enumerator as a
template's argument) is not joined, and such a type has a row from each image. A type of
internal linkage (in an anonymous namespace, a class local to a `static` function, a lambda outside an inline
function, a GCC type local to its file) is never joined to another by its name. In a shared library built with a
libc++ that does not define `_LIBCPP_TYPEINFO_COMPARISON_IMPLEMENTATION` (older ones), the names are not compared at
all: every type whose objects both images made has a row from each.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Node {
    tracked_ptr<Node> next;
    int value = 0;
};

int main() {
    vector<tracked_ptr<Node>> kept;
    for (int i : range(10)) {
        kept.push_back(make_tracked<Node>());
    }
    unique_ptr<Node> first = make_tracked<Node>();
    unique_ptr<Node> second = make_tracked<Node>();
    auto types = collector::get_type_statistics();
    for (auto& t : types) {
        if (*t.type == typeid(Node)) {
            println("Node: {} x {} B = {} B, {} page, {} owned by a unique_ptr", t.live_objects,
                    t.object_size, t.live_bytes, t.pages, t.unique_objects);
        }
    }
    for (auto& t : types) {
        if (*t.type == typeid(tracked_ptr<Node>[])) {
            println("buffers of tracked_ptr<Node>: {}, {} B each element", t.live_objects,
                    t.object_size);
        }
    }
}
```

Output:

```text
Node: 12 x 16 B = 192 B, 1 page, 2 owned by a unique_ptr
buffers of tracked_ptr<Node>: 1, 8 B each element
```

## See also

- [type_statistics](../collector-type_statistics.md): the fields
- [get_statistics](get_statistics.md): the counters of the collector's work
- [sgcl::collector](README.md)
