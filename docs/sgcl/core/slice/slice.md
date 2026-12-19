[sgcl](../../README.md) › [core](../README.md) › [slice](README.md)

# sgcl::slice\<T\>::slice

```cpp
slice() noexcept;                                                                         // (1)
slice(const tracked_ptr<const void>& owner, T* first, T* last);                           // (2)
slice(const tracked_ptr<const void>& owner, T* first, size_type n);                       // (3)
slice(std::nullptr_t) = delete;                                                           // (4)
template<class U>
requires (!std::is_same_v<U, T>) && std::is_convertible_v<U (*)[], T (*)[]>
slice(const slice<U>& o) noexcept;                                                        // (5)
template<class X>
explicit(/* see below */) slice(const X& x) noexcept(/* see below */);                    // (6)
template<class U>
requires std::is_same_v<T, const byte> && std::is_same_v<std::remove_const_t<U>, char>
slice(const slice<U>& text) noexcept;                                                     // (7)
slice(const slice& o) noexcept;                                                           // (8)
slice(slice&& o) noexcept;                                                                // (9)
```

Constructs a slice. Every slice but the empty one holds its owner, the managed object its elements lie in. (6)
takes part only for a `slice<const T>` and an `X` that is a member of the data family of `T`
([the families](../family/README.md)): [text](../family/text.md) for `const char`, [bytes](../family/bytes.md) for
`const byte`, [elements](../family/elements.md)`<T>` for any `T`; never for another slice, which (5), (7) and (8)
take, and never for a `slice<T>` of a non-const `T`.

1. An empty slice, with no owner.
2. The elements `[first, last)` of the managed object `owner`, which the slice holds. A null `owner` with elements
   is refused: `std::invalid_argument`; a null `owner` with an empty range makes an empty slice. A debug build
   asserts that the elements lie in the owner.
3. The elements `[first, first + n)` of `owner`, the same way: `n` is tested first, so a count of 0 makes an empty
   slice whatever `first` is, and a count without an owner is refused before `first + n` is formed.
4. Deleted: `slice(nullptr)` does not compile, for a slice of any type, nor does a text slice of `0`.
5. The elements of another slice whose pointer converts to `T*` (a `slice<int>` to a `slice<const int>`), the
   owner carried over.
6. The data of a member of the family of `T`, through its `as_slice()`, the owner carried over: a `string`'s
   characters with its object (`string_slice s = text`), and its characters' bytes for a `slice<const byte>`; a
   `vector`'s or a `dynamic_array`'s elements with its buffer; a class of the program's slice. Implicit where the
   member's `as_slice()` is its own, so a function that takes a `const slice<const T>&` takes such a member as it
   is. Explicit where the member has no `as_slice()` of its own — none, or only the one the provider derives —
   since the construction may allocate: a text with `as_string()` or `as_string_view()` alone gives a slice of the
   string it builds, which the slice holds, and a member of `bytes` without `as_slice()` — an `array<byte, N>` or
   an `inplace_vector<byte, N>`, whose bytes lie inside the object, a class of the program's with `as_span()`
   alone — has its `as_span()` copied into a managed buffer of the slice's own; the copy is spelled at the call,
   `slice<const byte>(a)`, `string_slice(t)`. The one constructor of a slice from an object of another type.
7. The bytes of a text slice, for a `slice<const byte>`, the owner carried over.
8. A copy: the same elements, the same owner. A null owner is copied without the registration of the thread; a
   non-null one through `tracked_ptr`'s copy, which registers the thread's stack the first time.
9. The same as the copy: the source keeps its elements and its owner.

- (5) and (7) are implicit, and so is (6) for a member whose `as_slice()` is its own, so a function that takes a
  slice takes these as they are; (6) for a member without one is explicit, so the copy stands at the call.

Memory without an owner — a stack array, a `std::vector`, a `std::array`, a `std::string`, a literal, a pointer —
makes no slice: it is read through a `span<const T>` or a `string_view`, and copied into a `vector` or a `string`
to be kept. A slice of the elements of an [array](../array/README.md) is made of an array in an object of its own,
`make_tracked<array<T, N>>()`, with that object as the owner (2).

A [vector](../vector/README.md), a [dynamic_array](../dynamic_array/README.md) and a
[string](../string/README.md) of the library convert to a slice by themselves, with their object as the owner:
`f(v)`, `f(s)` for a function that takes a slice. Their conversion operators (`operator slice<const T>`,
`operator slice_type`) stand beside (6): a copy-initialization takes the operator, a direct one the constructor,
and the slice is the same.

## Parameters

| Parameter | Description |
|---|---|
| `first`, `last` | the elements, as a range of pointers |
| `n` | the number of elements |
| `owner` | the managed object the elements lie in |
| `x` | the member of the family of `T` whose data is taken |
| `o` | the slice whose elements are taken |
| `text` | the text slice whose bytes are taken |

## Complexity

Constant; (6) what the member's `as_slice()` costs where it is its own (constant for the members of the library
that have one: a `string`, a `vector`, a `dynamic_array`); the building of a string for a text with no `as_slice()`
of its own: what its `as_string()` costs (the library's document nodes, which have `as_string()` alone and no
provider, and a class whose `as_slice()` the provider derives from `as_string()`), or, for the provider's form over
`as_string_view()`, linear in the characters with one allocation; and linear in the bytes, one allocation, for a
member of `bytes` without `as_slice()`.

## Exceptions

- (2), (3) `std::invalid_argument` for a null `owner` with a non-empty range (a count other than 0 in (3)).
- (6) What the member's `as_slice()` throws, its `as_string()` for a text without one, or its `as_span()` for a
  member of bytes without one (the copy of the span itself never throws); none, and the constructor `noexcept`,
  when that method is.
- The others: none.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <vector>

using namespace sgcl;

int main() {
    vector v = {7, 8, 9};
    slice<int> of_vector = v;  // the buffer as the owner
    slice<const int> read_only = of_vector;  // the owner carried over

    string text = "key=value";
    string_slice word = text;  // the string's object as the owner
    slice<const byte> bytes = text;  // a member of family::bytes: the same owner
    slice<const byte> of_word = word;  // the bytes of a text slice

    tracked_ptr fixed = make_tracked<array<int, 3>>();
    fixed->fill(1);
    slice<int> of_array(fixed, fixed->data(), fixed->size());  // the array's object as the owner

    array<byte, 2> inline_bytes = {byte{1}, byte{2}};
    slice<const byte> copied(inline_bytes);  // no as_slice() of its own: a copy, spelled

    println("{} {} {}", of_vector, read_only, of_array);
    println("{} {} {}", word, bytes.size(), of_word.owner() == word.owner());
    println("{} {} {}", copied.size(), copied.owner() != nullptr,
            std::is_convertible_v<array<byte, 2>, slice<const byte>>);
    println("{} {} {}", slice<int>().owner() == nullptr,
            std::is_constructible_v<slice<const int>, std::vector<int>>,
            std::is_constructible_v<string_slice, const char*>);
}
```

Output:

```text
[7, 8, 9] [7, 8, 9] [1, 1, 1]
key=value 9 true
2 true false
true false false
```

An owner given with elements is never null; with nothing in the range, a null one makes the empty slice:

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <stdexcept>

using namespace sgcl;

int main() {
    tracked_ptr numbers = make_tracked<array<int, 3>>();
    tracked_ptr<const void> none;
    slice<int> empty(none, numbers->data(), numbers->data());
    println("{} {}", empty.empty(), empty.owner() == nullptr);
    try {
        slice<int> refused(none, numbers->data(), 3);
    } catch (const std::invalid_argument& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
true true
sgcl::slice: elements without an owner
```

## See also

- [as_slice](../vector/as_slice.md): the slice of a vector, or of a part of it
- [subslice](subslice.md): a piece of a slice, the same owner
- [owner](owner.md): the managed object the elements lie in
- [sgcl::slice\<T\>](README.md)
