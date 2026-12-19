[sgcl](../../README.md) › [core](../README.md)

# sgcl::inplace_vector\<T, N\>

```cpp
#include <sgcl/core/inplace_vector.h>   // not in <sgcl/core.h>

namespace sgcl {
    template<class T, size_t N>
    class inplace_vector {
    public:
        // family::bytes besides, for elements of byte
        using families = sgcl::families<family::contiguous<T>, family::sequence<T>, family::ordered<T>>;
    };
}
```

`sgcl::inplace_vector<T, N>` is C++26's `std::inplace_vector`, member for member: up to `N` elements inside the
object, a vector with no allocation, whose size changes and whose room does not. What a fixed buffer of a
protocol's fields, a small list of a hot structure or the children of a node of known arity take, without the
heap and without an `array`'s `N` elements always alive. Past `N` it throws `bad_alloc`, as the standard says;
the `try_` forms answer `nullptr` instead and the `unchecked_` ones trust the caller. It carries the mixins of the
library's sequences (`v.contains(x)`, `v.sort()`, `v.max()`), `ranges::to<inplace_vector<T, N>>` builds one, and
for a `T` that is trivially copyable and trivially default constructible it is trivially copyable itself and
usable in constant expressions.

Always the library's own, never an alias of `std::inplace_vector` (the owner's decision, DESIGN 611): the
standard's leaves the slots past the size as their last element left them. The collector learns which words of a
managed object's type are pointers by elimination — a word seen holding data is data for good — so a slot that
held an element's data and later a `tracked_ptr` would never be traced again. For an element that may hold a
tracked word this one zeroes the storage when the vector is made and a slot when its element is removed or its
constructor throws, so that every slot past the size is zero; for any other element it zeroes nothing, the
standard's cost.

## Rules

- An `inplace_vector<T, N>` lives wherever its elements may: when `T` is or holds a `tracked_ptr`, on a stack or
  inside a managed object only ([The rules](../README.md#the-rules), 1).
- The elements are inside the object, so a copy or a move shares nothing. When `T` is not trivially copyable a copy
  copies the elements and a move moves them, one by one; for a trivially copyable `T` (an `int`, a pointer, a struct
  of them) a copy, a move and both assignments are trivial, one copy of the whole object, every slot and the size,
  whatever the size. A vector moved from, by the move constructor or the move assignment, is empty when `T` is not
  trivially copyable (a `string`, a `tracked_ptr`, a container), as every container of the library is after a
  move: its elements, moved from, are destroyed as [clear](clear.md) destroys them, since a moved-from handle is a
  copy that would keep its object alive. For a trivially copyable `T` it keeps its elements, the copy of their
  bytes, as C++26 says.
- Iterators are pointers in a thin class (`std::contiguous_iterator`); the vector declares the families
  [contiguous](../family/contiguous.md)`<T>`, `sequence<T>` and `ordered<T>`, and [bytes](../family/bytes.md) when
  `T` is `byte` ([the families](../family/README.md)).
- The elements lie inside the object, where no owner is known, so the vector gives no slice and is no member of
  [elements](../family/elements.md)`<T>`: [as_span](as_span.md) gives its elements as a `span`, valid while the
  vector is. A `slice<const byte>` made of an `inplace_vector<byte, N>` copies its bytes into a buffer of their own,
  and the construction is explicit, `slice<const byte>(v)`, so the copy stands at the call
  ([slice](../slice/slice.md)); elements kept past the call are copied into a [vector](../vector/README.md).
- Thread safety is that of a `std::vector`: concurrent readers, or one writer, with the program's own
  synchronization.

## How it works

The `N` elements' room is a member of the object; the size beside it is the smallest unsigned type that holds
`N` (one byte up to 255), so `sizeof(inplace_vector<int, 4>)` is 20; for an element that may hold a tracked word
it is 32 bits, in the room the element's alignment leaves anyway (a byte-wide count measured 50 % slower a push and
pop there). Nothing allocates, ever. The slots of an element that is trivially copyable and trivially default
constructible are the one member of a union beside the size, so that the vector's trivial copy, move and
assignments copy the object's bytes, as the standard copies a union, and never read as a `T` a slot no element
was ever made in, which the standard leaves undefined for every type but `unsigned char` and `std::byte`. At run
time, making such a vector writes the size alone before any element, the slots' array beginning its life without a
write; in a constant evaluation every slot is given `T()`, so that a constant expression reads no value never
written. At run time the union costs nothing: no byte of the object, no instruction of a copy, an assignment, the
default constructor, `push_back` or `emplace_back`. In a constant expression it costs `std::bit_cast`: a
`bit_cast` to or from such a vector is not a constant expression, since the standard refuses a union there; at run
time it gives the object's bytes as before. An element is made in its slot by placement. One that may hold a
tracked word, with a constructor that may throw, is made inside a `try` that zeroes the slot again before the
exception goes on. An element that is trivially copyable, or whose copy constructor, copy assignment and
destructor are all trivial (a move constructor of its own allowed), is removed by lowering the size alone, its
object left in its slot (where an element may hold a tracked word, the slots past the new size zeroed in one
fill), which costs no call per element: for one that is trivially copyable and trivially default constructible,
whose slots are the union's, it keeps the vector usable in constant expressions after any removal, a copy of it
included; for the others, kept as bytes (a struct with a default member initializer, one with a move constructor
of its own), it lets the trivial assignments, which copy bytes, write into elements that exist. Such an element
kept as bytes, with a constructor that may throw, is made inside a `try` too, whose `catch` makes a `T` in the
slot again without writing it, so that every slot past the size holds an object of `T`. A `try` costs nothing
while nothing throws (a constructor that cannot throw gets no `try`). One inserted in the middle is made at the end and rotated into place, which keeps a
failed insert's vector as it was and lets an argument be an element of the vector. `swap` exchanges the elements
one by one, linear where a `vector` swaps two words. A move of a `T` that is not trivially copyable destroys the
source's elements after moving them and zeroes their slots, the cost of leaving the source empty (measured: four
strings moved in 17.8 ns against 15.1 ns when the source kept them); a move of `int`s is a copy of bytes. A count
or a sized range is checked against the room left, `N - size()`, before anything is made, with no sum that a count
near `SIZE_MAX` could wrap. Choose it over [vector](../vector/README.md) when the most
the vector holds is known and small, over [array](../array/README.md) when the count changes.

## Template parameters

| Parameter | Description |
|---|---|
| `T` | The type of the elements: an object type, not a reference or an array. |
| `N` | The most elements the vector holds; 0 makes an empty class with no room. |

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
| [(constructor)](inplace_vector.md) | constructs the vector, empty or from elements |
| `(destructor)` | destroys the elements; trivial for a trivially destructible `T` |
| [operator=](operator_assign.md) | replaces the elements |
| [assign](assign.md) | replaces the elements by copies of a value or a range |
| [assign_range](assign_range.md) | replaces the elements by a range |

#### Element access

| Function | Description |
|---|---|
| [at](at.md) | access an element, with bounds checking |
| [operator[]](operator_at.md) | access an element |
| [front](front.md) | access the first element |
| [back](back.md) | access the last element |
| [data](data.md) | the elements as a plain pointer |
| [as_span](as_span.md) | the elements as a `span`; for an `inplace_vector<byte, N>` the `as_span()` of `family::bytes` |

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
| [empty](empty.md) | checks whether the vector is empty |
| [size](size.md) | the number of elements |
| [max_size](max_size.md) | the largest number of elements, `N` |
| [capacity](capacity.md) | the room for elements, `N` |
| [resize](resize.md) | changes the number of elements |
| [reserve](reserve.md) | checks that `n` elements fit (`bad_alloc` past `N`) |
| [shrink_to_fit](shrink_to_fit.md) | does nothing |

#### Modifiers

| Function | Description |
|---|---|
| [emplace_back](emplace_back.md) | makes an element at the end (`bad_alloc` when full) |
| [push_back](push_back.md) | appends an element (`bad_alloc` when full) |
| [try_emplace_back](try_emplace_back.md) | makes an element at the end, or answers `nullptr` when full |
| [try_push_back](try_push_back.md) | appends an element, or answers `nullptr` when full |
| [unchecked_emplace_back](unchecked_emplace_back.md) | makes an element at the end, the room not checked |
| [unchecked_push_back](unchecked_push_back.md) | appends an element, the room not checked |
| [append_range](append_range.md) | appends the elements of a range |
| [try_append_range](try_append_range.md) | appends as many elements of a range as fit |
| [pop_back](pop_back.md) | removes the last element |
| [emplace](emplace.md) | makes an element at a position |
| [insert](insert.md) | inserts elements at a position |
| [insert_range](insert_range.md) | inserts the elements of a range at a position |
| [erase](erase.md) | removes elements |
| [swap](swap.md) | exchanges the elements with another vector |
| [clear](clear.md) | removes every element |

#### From mixin::container_ops

The questions asked of the elements, the order of the whole range and the writes over every element, carried by
every sequence of the library ([mixin::container_ops](../mixin/container_ops/README.md)).

| Function | Description |
|---|---|
| [contains](../mixin/container_ops/contains.md) | checks whether an element is equal to a value |
| [index_of](../mixin/container_ops/index_of.md), [find_if](../mixin/container_ops/find_if.md), [count_of](../mixin/container_ops/count_of.md), [min](../mixin/container_ops/min.md), [max](../mixin/container_ops/max.md), [for_each](../mixin/container_ops/for_each.md) | the other questions asked of the elements |
| [sort](../mixin/container_ops/sort.md), [stable_sort](../mixin/container_ops/stable_sort.md), [is_sorted](../mixin/container_ops/is_sorted.md), [binary_search](../mixin/container_ops/binary_search.md), [lower_bound](../mixin/container_ops/lower_bound.md) | the order of the elements |
| [fill](../mixin/container_ops/fill.md), [reverse](../mixin/container_ops/reverse.md) | the writes over every element |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator\<=\>](operator_cmp.md) | compare the elements lexicographically |
| [swap](swap2.md) | exchanges the elements of two vectors |
| [erase, erase_if](erase_if.md) | removes the elements equal to a value or accepted by a predicate |

## Complexity

- Access to an element, `push_back`, `pop_back`: constant.
- `insert`, `erase`: linear in the elements after the position; `swap`: linear in the size.
- A copy, a move: linear in the size, and in `N` for an element that may hold a tracked word, whose slots the new
  vector zeroes first; for a trivially copyable `T`, one copy of the whole object, its `N` slots and the size,
  whatever the size (an `inplace_vector<int, 16>` holding one element copies its 68 bytes).

## Iterator invalidation

An iterator, a pointer or a reference to an element stays valid until the element moves: `insert` and `emplace`
invalidate those at and after the position, `erase` those at and after the first removed, `pop_back`,
`resize` and `clear` those of the elements removed. `swap` keeps every iterator pointing into its own vector.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/core/inplace_vector.h>
#include <sgcl/io.h>

using namespace sgcl;

struct Node {
    int value = 0;
    inplace_vector<tracked_ptr<Node>, 4> children;  // inside the node, traced with it
};

int main() {
    tracked_ptr root = make_tracked<Node>();
    for (int i : range(1, 5)) {
        root->children.push_back(make_tracked<Node>(i));
    }
    auto& children = root->children;
    println("{} children, full {}", children.size(), children.size() == children.capacity());
    println("{}", root->children.try_push_back(nullptr) == nullptr);

    // a fixed field list, no allocation
    inplace_vector<int, 8> fields = {7, 3, 9};
    fields.insert(fields.begin() + 1, 5);
    fields.sort();
    println("{} max {}", fields, fields.max());
}
```

Output:

```text
4 children, full true
true
[3, 5, 7, 9] max 9
```

## See also

- [vector](../vector/README.md): a buffer that grows
- [array](../array/README.md): a fixed count of elements, all alive
- [dynamic_array](../dynamic_array/README.md): a count fixed at creation, in a managed buffer
- [README: Containers](../README.md#containers)
