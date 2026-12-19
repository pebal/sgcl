[sgcl](../../README.md) › [core](../README.md)

# sgcl::dynamic_array\<T\>

```cpp
#include <sgcl/core/dynamic_array.h>   // or <sgcl/core.h>

namespace sgcl {
    template<class T>
    class dynamic_array {
    public:
        // family::bytes besides, for elements of byte
        using families = sgcl::families<family::contiguous<T>, family::sequence<T>, family::ordered<T>,
                                        family::elements<T>>;
    };
}
```

**Requires [box](../box/README.md) outside a stack or a managed object.**

`sgcl::dynamic_array<T>` is an array whose size is a value, fixed when the array is created and never changed
after: Java's `new T[n]`, C#'s `T[]`, what `std::dynarray` was to be. It is a handle of two words — a
`tracked_ptr` to the first element and the count — that lives on a stack or inside a managed object; the elements
live in a buffer on the managed heap, which the collector reclaims once nothing refers to it. Copying copies the
elements into a buffer of its own; moving passes the buffer on. It has the members of every range of the library
([the mixins](../mixin/README.md)), `fill` among them, and `swap`: no capacity, no growth.

What it has that [vector](../vector/README.md) has not: **the buffer never moves**. A pointer, an iterator or a
[slice](../slice/README.md) to an element is valid for as long as the array is, not until the next `push_back`; threads may
keep pointers to its slots; and a field of this type says in its type that it does not grow — the rings of
[channel](../../async/channel/README.md) and [broadcast](../../async/broadcast/README.md) and the buckets of the concurrent containers
are `dynamic_array`s. For `N` known at compile time, inline: [array](../array/README.md).

## Rules

- It destroys its elements itself, in its destructor and on assignment, wherever the handle dies, on a stack or in
  a sweep inside a dying managed object. The collector never destroys a buffer, it only frees one nothing refers
  to any more ([Containers](../README.md#containers)).
- The buffer is referred to only through the pointer to its first element, the one the handle holds. A
  `tracked_ptr` may not address an element of it: an alias into it would keep nothing, and debug builds assert on
  the attempt ([The rules](../README.md#the-rules), 4). A raw pointer, a reference, an iterator or a slice of an
  element is valid until the handle is assigned over, moved from or destroyed
  ([Iterator invalidation](#iterator-invalidation)).
- Iterators are raw pointers in a thin class (`std::contiguous_iterator`), cheap to copy, at home in any
  container; the array declares the families [contiguous](../family/contiguous.md)`<T>`, `sequence<T>`,
  `ordered<T>` and [elements](../family/elements.md)`<T>`, and [bytes](../family/bytes.md) when `T` is `byte`
  ([the families](../family/README.md)): a `slice<const T>` is made of it with the buffer as the owner, and a
  `dynamic_array<byte>` gives its bytes by [as_span](as_span.md).
- Thread safety is that of a `std::vector`: concurrent readers, or one writer, with the program's own
  synchronization.

## Template parameters

| Parameter | Description |
|---|---|
| `T` | The type of the elements: any object type that is not a reference or an array. An operation that copies or moves elements requires `T` to be copyable or movable. |

## Member types

| Type | Definition |
|---|---|
| `value_type` | `T` |
| `size_type` | `size_t` |
| `difference_type` | `ptrdiff_t` |
| `reference` | `T&` |
| `const_reference` | `const T&` |
| `pointer` | `T*` |
| `const_pointer` | `const T*` |
| `iterator` | a pointer to `T` in a class of the library, `std::contiguous_iterator` |
| `const_iterator` | the same over `const T` |
| `reverse_iterator` | `std::reverse_iterator<iterator>` |
| `const_reverse_iterator` | `std::reverse_iterator<const_iterator>` |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](dynamic_array.md) | constructs the array |
| `(destructor)` | destroys the elements, wherever the handle dies; the buffer is left to the collector |
| [operator=](operator_assign.md) | assigns values to the array |

#### Element access

| Function | Description |
|---|---|
| [at](at.md) | access the element at a position, with bounds checking |
| [operator[]](operator_at.md) | access the element at a position |
| [front](front.md) | access the first element |
| [back](back.md) | access the last element |
| [data](data.md) | the buffer as a plain pointer |
| [as_slice, operator slice](as_slice.md) | the elements, or a part of them, as a slice that holds the buffer |
| [as_span](as_span.md) | the bytes of a `dynamic_array<byte>` as a `span<const byte>`: the `as_span()` of `family::bytes` |

#### Iterators

| Function | Description |
|---|---|
| [begin, cbegin](begin.md) | an iterator to the beginning |
| [end, cend](end.md) | an iterator to the end |
| [rbegin, crbegin](rbegin.md) | a reverse iterator to the beginning |
| [rend, crend](rend.md) | a reverse iterator to the end |

#### Capacity

| Function | Description |
|---|---|
| [empty](empty.md) | checks whether the array is empty |
| [size](size.md) | the number of elements |
| [max_size](max_size.md) | the largest number of elements an array may hold |

#### Modifiers

| Function | Description |
|---|---|
| [swap](swap.md) | swaps the contents |

#### From mixin::container_ops

The questions asked of the elements, the order of the whole range and the writes over every element, carried by
every container of the library ([mixin::container_ops](../mixin/container_ops/README.md)).

| Function | Description |
|---|---|
| [contains](../mixin/container_ops/contains.md) | checks whether an element is equal to a value |
| [index_of](../mixin/container_ops/index_of.md) | the position of the first element equal to a value |
| [last_index_of](../mixin/container_ops/last_index_of.md) | the position of the last element equal to a value |
| [find_if](../mixin/container_ops/find_if.md) | a pointer to the first element the predicate accepts |
| [find_index](../mixin/container_ops/find_index.md) | the position of the first element the predicate accepts |
| [exists](../mixin/container_ops/exists.md) | checks whether the predicate accepts some element |
| [all](../mixin/container_ops/all.md) | checks whether the predicate accepts every element |
| [count_of](../mixin/container_ops/count_of.md) | the number of elements the predicate accepts |
| [min](../mixin/container_ops/min.md), [max](../mixin/container_ops/max.md) | the smallest, the largest element |
| [for_each](../mixin/container_ops/for_each.md) | calls a function with every element |
| [sort](../mixin/container_ops/sort.md) | sorts the elements |
| [sort_by](../mixin/container_ops/sort_by.md) | sorts the elements by a projection |
| [stable_sort](../mixin/container_ops/stable_sort.md) | sorts the elements, keeping the order of equal ones |
| [is_sorted](../mixin/container_ops/is_sorted.md) | checks whether the elements are sorted |
| [binary_search](../mixin/container_ops/binary_search.md) | checks whether a sorted array holds a value |
| [lower_bound](../mixin/container_ops/lower_bound.md), [upper_bound](../mixin/container_ops/upper_bound.md) | the first element not less than, greater than a value, in a sorted array |
| [sorted_index_of](../mixin/container_ops/sorted_index_of.md) | the position of a value in a sorted array |
| [fill](../mixin/container_ops/fill.md) | assigns a value to every element |
| [reverse](../mixin/container_ops/reverse.md) | reverses the order of the elements |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator\<=\>](operator_cmp.md) | compare the elements lexicographically |
| [swap](swap2.md) | swaps the contents of two arrays |

## Deduction guides

```cpp
template<std::input_iterator InputIt>
dynamic_array(InputIt, InputIt) -> dynamic_array<std::iter_value_t<InputIt>>;
template<std::ranges::input_range R>
dynamic_array(from_range_t, R&&) -> dynamic_array<std::ranges::range_value_t<R>>;
```

## Complexity

- Random access: constant.
- Construction and copy: linear in the number of elements; a move and `swap`: constant.

## Iterator invalidation

| Operations | Invalidated |
|---|---|
| all read-only operations, the writes of the mixins, `swap` | never |
| `operator=` of a copy of the same size | never: the elements are assigned in place |
| `operator=` of another size, from a list, by a move | always |
| the destructor | always |

After `swap` an iterator still points to its element, which now belongs to the other array. A slice from
`as_slice` holds its buffer and is never left on freed memory.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <numeric>

using namespace sgcl;

struct Holder {
    dynamic_array<int> values;  // a managed buffer, one handle inside the object
};

int main() {
    // A buffer sized at creation: the elements are on the managed heap
    dynamic_array<int> squares(8);
    for (size_t i : range(squares.size())) {
        squares[i] = int(i * i);
    }
    int* third = &squares[3];  // stays valid: the buffer never moves
    dynamic_array copy = squares;  // a deep copy, a buffer of its own
    copy.reverse();

    // Inside a managed object: the buffer goes with the object
    tracked_ptr h = make_tracked<Holder>();
    h->values = std::move(squares);  // the buffer is handed over, squares is empty
    // Optional: the collector runs its cycles by itself; forced here only
    // to show the result at once
    collector::force_collect(true);

    int sum = std::accumulate(h->values.begin(), h->values.end(), 0);
    println("sum of squares {}, reversed copy starts with {}", sum, copy.front());
    println("third {}, squares empty: {}", *third, squares.empty());
}
```

Output:

```text
sum of squares 140, reversed copy starts with 49
third 9, squares empty: true
```

## See also

- [array](../array/README.md): `N` in the type, the elements inline
- [vector](../vector/README.md): a buffer that grows
- [slice](../slice/README.md): a piece of the buffer that holds it
- [the mixins and the requirements](../mixin/README.md), [tracked_ptr](../tracked_ptr/README.md), [make_tracked](../make_tracked.md)
- [README: Containers](../README.md#containers), [README: The rules](../README.md#the-rules)
