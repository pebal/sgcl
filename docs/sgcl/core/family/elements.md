[sgcl](../../README.md) › [core](../README.md) › [family](README.md)

# sgcl::family::elements\<T\>

```cpp
#include <sgcl/core/family.h>   // or <sgcl/core.h>

namespace sgcl::family {
    template<class T = void>
    struct elements;  // the class gives its elements with their owner: as_slice(); T the element type, or void
}
```

The family of the objects that give their elements with their owner: a [slice](../slice/README.md) of them,
which keeps the buffer they lie in alive for as long as the slice lives, wherever it goes. Its members are the
contiguous containers of the library whose elements lie in a managed buffer — [vector](../vector/README.md) and
[dynamic_array](../dynamic_array/README.md) — the slice itself, and every class of the program that declares it ([the families](README.md)). The kind `T` is the element type:
`family::elements<int>` is what a `vector<int>` declares, and `family::elements<>`, asked without the kind, holds
for every element type. An [array](../array/README.md) and an [inplace_vector](../inplace_vector/README.md) are
no members: their elements lie inside the value, where no owner is known, and they give them as a `span`.

A `slice<const T>` is made of any member of `elements<T>` through its `as_slice()`, with the owner carried over
([constructor](../slice/slice.md)): that is the one way a slice is made of another object. A function that keeps
elements takes the family, `const req::declares<family::elements<T>> auto&`, and keeps the member's `as_slice()`,
so every member shares its owner through the one name the contract gives; beside it, a
[span](../aliases.md)`<const T>` for elements from anywhere else — an `array`, an `inplace_vector`, a
`std::vector`, a stack array — which it copies into a `vector` of its own, as a function that keeps text or bytes
takes its family and the view. A function that only reads elements takes the span alone, the standard's view
under the library's name, which every contiguous container converts to. The family is static: a function over it
takes the full class and calls its operations through its own type.

## Contract

What a function over `const req::declares<family::elements<>> auto&` may call.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `as_slice()` | `slice<const T> as_slice() const` (a `slice<T>` is taken too) | the elements with their owner: a vector's or a `dynamic_array`'s buffer, a slice's owner | required; `T` the element type, or any for `elements<>` | constant |

The contract asks for no `noexcept`; every member of the library's is `noexcept`.

## Implications

`elements<T>` implies nothing and is implied by nothing: the containers that declare it declare `contiguous<T>`,
`sequence<T>` and `ordered<T>` beside it, and `vector<byte>` and its kin declare [bytes](bytes.md) as well. A
`string` is not `elements<char>`: its elements are its text, and [text](text.md) gives the same slice.

## Provider

None. What its members share is a buffer, and the slice is the shared form of it. What the
library builds on the contract is the constructor of `slice<const T>` from a member — the member's `as_slice()` as
it is, the owner carried over, constant, no copy; every member's `as_slice()` is its own, so the constructor is
implicit and a container is passed where a `const slice<const T>&` is taken, as it is — and the keep form of a
function, which takes the member as the full class and keeps that slice.

## Value

None. The family is static: a function keeps the member's slice, `slice<const T>` with the member's owner, never
an erased object (DESIGN 786).

## The form of a function

- A function that keeps elements takes the family and the span, as a function that keeps text or bytes does:
  `const req::declares<family::elements<T>> auto&` for every member — a `vector`, a `dynamic_array`, a slice, a
  class of the program's — whose `as_slice()` it keeps, the owner carried over, no copy; and `span<const T>` for
  elements from anywhere else (an `array`, an `inplace_vector`, a `std::vector`, a `std::array`, a stack array),
  which it copies into a `vector` of its own. A member is an exact match of the family form, so no conversion
  competes with the span; a type that declares nothing reaches the span alone. A span is never a field, a member
  of a kept value or a capture of a deferred call, and what goes to another thread is a slice
  ([the rules](../README.md#the-rules)).
- A function that only reads elements takes `span<const T>` alone, which every contiguous container of the
  library and of the standard converts to. A sink or a coroutine takes the member by value, the whole object.
- A test checks membership with `static_assert(req::declares<C, family::elements<int>>)`, and its negation for a
  type outside the family (`array<int, N>`, `std::vector<int>`, `list<int>`, `string` for `elements<char>`) and for
  the wrong kind.

## A class of the program

A class joins by the line, `using families = sgcl::families<family::elements<int>>;`, and `as_slice()` returning a
`slice<const int>` (or `slice<int>`) of its elements with their owner — a slice of a `vector` member, which holds
the buffer. A type the program cannot change joins through one specialization of `family_traits`, and gives
`as_slice()` under that name.

## Satisfied by

- [vector](../vector/README.md)`<T>` and [dynamic_array](../dynamic_array/README.md)`<T>`, for `elements<T>` and
  `elements<>`;
- [slice](../slice/README.md)`<T>` and `slice<const T>`, for `elements<T>` (the kind is the value type);
- a class of the program's with the line and `as_slice()`.

Not by `string` (its elements are text: `text` gives the same slice, and `elements<char>` is false for it); nor by
`deque`, `list` and the other containers whose elements lie in no one block; nor by
[array](../array/README.md)`<T, N>` or [inplace_vector](../inplace_vector/README.md)`<T, N>`, whose elements lie
inside the value with no owner (their `as_span()` reads them); nor by `std::vector<int>`,
`std::array<int, N>` or a `span`, which declare nothing (they reach a function through its `span` overload); nor
by `vector<int>` for `elements<long>`, the wrong kind.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <vector>

using namespace sgcl;

// Reads elements: a span, which every contiguous container converts to
int sum(span<const int> values) {
    int total = 0;
    for (int x : values) {
        total += x;
    }
    return total;
}

// Keeps elements: the family form takes any member of elements<int> and
// keeps its slice, with the owner it has; the span form copies elements
// from anywhere else into a vector of its own
struct series {
    slice<const int> values;

    explicit series(const req::declares<family::elements<int>> auto& v) : values(v) {}
    explicit series(span<const int> v) : values(vector<int>(from_range, v)) {}
};

// The program's own elements: the line and the contract, over a vector
// member whose buffer the slice holds
class ring {
public:
    using families = sgcl::families<family::elements<int>>;

    void add(int x) { _values.push_back(x); }
    slice<const int> as_slice() const noexcept { return _values.as_slice(); }

private:
    vector<int> _values;
};

int main() {
    const vector numbers = {1, 2, 3};
    array<int, 2> fixed = {4, 5};
    std::vector<int> plain = {6};
    ring r;
    r.add(7);
    r.add(8);
    println("{} {} {} {}", sum(numbers), sum(fixed), sum(plain), sum(r.as_slice()));

    series a(numbers), b(fixed), c(r);
    println("{} {} {}", a.values.owner() == numbers.as_slice().owner(), b.values, c.values);
    println("{} {} {}", req::declares<vector<int>, family::elements<int>>,
            req::declares<array<int, 2>, family::elements<>>,
            req::declares<ring, family::elements<int>>);
    println("{} {} {}", req::declares<vector<int>, family::elements<char>>,
            req::declares<string, family::elements<char>>,
            req::declares<std::vector<int>, family::elements<>>);
}
```

Output:

```text
6 9 6 15
true [4, 5] [7, 8]
true false true
false false false
```

## See also

- [The families](README.md)
- [text](text.md), [bytes](bytes.md): the other two data families
- [slice](../slice/README.md): the shared form of the elements, made of any member; [as_slice](../vector/as_slice.md)
  of a vector
- [span](../aliases.md): the view that reads elements
- [contiguous](contiguous.md): the family of the same containers as ranges
- [req::declares](../req/declares.md)
