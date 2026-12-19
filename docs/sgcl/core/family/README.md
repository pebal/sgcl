[sgcl](../../README.md) › [core](../README.md) › family

# sgcl::family

```cpp
#include <sgcl/core/family.h>   // namespace sgcl::family; or <sgcl/core.h>

namespace sgcl {
    template<class... F> struct families;      // the list a class declares in one line
    template<class T> struct family_traits;    // the same list for a type the program cannot change

    namespace family {
        template<class T = void> struct enumerable;
        template<class T = void> struct bidirectional;
        template<class T = void> struct random_access;
        template<class T = void> struct contiguous;
        template<class T = void> struct sequence;
        template<class T = void> struct ordered;
        template<class T = void> struct lookup;
        template<class T = void> struct immutable;
        template<class T = void> struct container_adapter;
        template<class T = void> struct weak_container;
        struct error;
        struct text;                                    // the data families: what an object gives
        struct bytes;
        template<class T = void> struct elements;
    }

    namespace req {
        template<class T, class F> concept declares;   // T lists F and meets its contract
    }
}
```

A **family** is what two or more public types of the library have in common: the same operations with the same
meaning — every container that iterates, every map read by its key, every error of a failed operation, every
object that gives its text, its bytes or its elements with their owner. A family is a declaration and a
contract, never a base class. Its **tag** is an empty type in the namespace
`sgcl::family` (`family::enumerable<int>`, `family::error`), and a class says which families it belongs to in
one line in its body:

`using families = sgcl::families<family::contiguous<int>, family::sequence<int>, family::ordered<int>>;`

Each tag carries its **contract**, the members the family requires of the full class, and a function that takes
any member of the family asks for the declaration and the contract together,
[req::declares](../req/declares.md): `const req::declares<family::enumerable<>> auto& r`. Membership is
nominal: a type with the right members and no declaration is refused in one line at the call, and a type that
lists a family it does not honour is refused as well. The declaration is an alias, not a base: it adds no
subobject, changes no size and no layout (`vector<int>` stays three words, an error type stays standard-layout),
and costs nothing at run time; `req::declares` is answered at compile time only.

A **provider**, `mixin::<name><D, T>` ([the mixins](../mixin/README.md)), is where the shared code of a family
lives: `mixin::container_ops` gives every range `contains`, `index_of`, `min`, `max`, `for_each`, the sorts and the
binary searches, choosing its path by what the class's iterators are; `mixin::lookup` the reads of a map;
`mixin::text` the read side of a string over the contract of `text`. A member derives the providers it wants and
keeps the line that declares its families; a provider declares nothing. The families of the ranges share the one
provider: `bidirectional`, `random_access` and `contiguous` have no code of their own beyond the paths
`container_ops` chooses by the iterator; `immutable`, `error`, `bytes` and `elements` have no provider at all.

## The rules

- **One line declares.** A class lists every family it belongs to in its own `using families =
  sgcl::families<…>;`, after its first `public:`. A type the program cannot change (a vendor's, a `std` type)
  gets the same line from a specialization of `family_traits`, the one place that knows the vendor's spelling:

  `template<> struct sgcl::family_traits<Vendor> { using families = sgcl::families<family::contiguous<int>>; };`

  The specialization declares; the contract is still asked of the type itself, so the type has the contract's
  members under the contract's names (`begin()`, `end()`, `size()`; `message()`). Where a class has a line of its
  own, that line wins over a specialization. In a class that declares, `families` is the alias and nothing
  else: a field or a function of that name is the same hard error as an ambiguous alias.
- **The kind.** A family of containers is kinded by its element type: `family::contiguous<char>` is "a contiguous
  range of `char`", and a function that asks for it takes a `string_slice` and not a `vector<int>`. Asked
  without the kind, `family::contiguous<>`, it holds for every element type. The kind of the families of the
  ranges is the element type the iterator of `begin()` gives (`std::iter_value_t`); of `container_adapter` the
  adapter's `value_type`; of `weak_container` the `key_type`, the type of the objects held. `family::error` has no
  kind.
- **Implications.** A tag may state what it implies, and then a class that lists it is a member of the implied
  families too, transitively: `contiguous<T>` ⇒ `random_access<T>` ⇒ `bidirectional<T>` ⇒ `enumerable<T>`;
  `sequence<T>`, `ordered<T>`, `lookup<T>`, `immutable<T>` ⇒ `enumerable<T>`. A family implies another only when
  every member of the first is a full member of the second, contract included; `container_adapter`,
  `weak_container` and `error` imply nothing, because an adapter and a weak container do not iterate as a range
  of values and an error is no container. Of the data families, `text` ⇒ `bytes`: a text's characters are its
  bytes with the owner kept, never the reverse. The one implication a member may list without meeting: a text
  built on each call (`as_string()` alone) lists `bytes` and has no `as_span()` that could outlive the call, so
  `req::declares<T, family::bytes>` is false for it ([text](text.md)).
- **A class derived from a member** finds the member's line by ordinary lookup and is a member when it meets the
  contract itself. A class with two bases that each carry a `families` line declares a line of its own, whatever
  the two lists: its `families` is ambiguous, a hard error at the first `req::declares` asked of it, never a
  silent non-member (clang alone accepts two bases with the same list and no line; GCC refuses the lookup, as
  the language says). The one blind spot: a `final` class cannot be probed, so an ambiguous `families` in a
  `final` class is a silent non-member ([req::declares](../req/declares.md)). A `families` that is not an
  `sgcl::families<…>` is a hard error too.
- **The form of a function.** A function over a family takes the full class, never the provider:
  `const req::declares<F> auto&` where it reads, `req::declares<F> auto&` where it writes, by value in a sink or a
  coroutine; a function that needs two families takes their conjunction,
  `requires req::declares<C, A> && req::declares<C, B>`. In its body it calls the contract's and the provider's
  members by name, and the class's own method is the one that runs. A test checks membership with `static_assert(req::declares<T, F>)` and its
  negation for a type outside the family.
- **A program's own family** is a tag of the program's own, in a namespace of its own, with a `contract` of the
  same shape as the tags here; `req::declares` works on it unchanged, and a provider of the program's own may
  stand beside it. Two places for such a provider: a global `namespace mixin` makes `mixin::` ambiguous in a
  program that writes `using namespace sgcl;`, and a provider added to `sgcl::mixin` may collide with a name the
  library adds later.
- **The name `family`.** `sgcl::family` is a namespace, so a program that writes `using namespace sgcl;` and has a
  name `family` of its own (a type, a variable, a function) finds the two in conflict wherever it writes `family`
  unqualified; such a program writes `sgcl::family::enumerable<>` in full or keeps `using namespace sgcl` out of
  that scope.

## Families

The tags of core, each with its page: the contract as a table, the provider that gives the shared code, the
members, and the form a function and a test take.

| Family | Header | Description |
|---|---|---|
| [bidirectional\<T\>](bidirectional.md) | `family.h` | the elements are walked from the back too: `begin()` a bidirectional iterator; implies `enumerable` |
| [bytes](bytes.md) | `family.h` | the object gives its bytes, living as long as it does: `as_span()`; a slice with the owner through `as_slice()` where the class has it, else a copy spelled at the call |
| [container_adapter\<T\>](container_adapter.md) | `family.h` | an adapter of `std` over a container: `push`, `pop`, `empty`, `size`; no iteration |
| [contiguous\<T\>](contiguous.md) | `family.h` | the elements lie in one block: `begin()` a contiguous iterator, `size()`; implies `random_access` |
| [elements\<T\>](elements.md) | `family.h` | the object gives its elements with their owner: `as_slice()`, a `slice<const T>`; `vector`, `dynamic_array` and `slice` |
| [enumerable\<T\>](enumerable.md) | `family.h` | the elements are walked from `begin()` to `end()`: what every range of the library declares |
| [error](error.md) | `family.h` | the error of a failed operation, the `E` of an `expected`: `message()` |
| [immutable\<T\>](immutable.md) | `family.h` | a value that never changes: every change a new container sharing the old one; implies `enumerable` |
| [lookup\<T\>](lookup.md) | `family.h` | a map read by its key: `key_type`, `mapped_type`, `find(key)`; implies `enumerable` |
| [ordered\<T\>](ordered.md) | `family.h` | the range has an order the program asks about: `is_sorted`, `binary_search`, the sorts; implies `enumerable` |
| [random_access\<T\>](random_access.md) | `family.h` | an element is reached by its position in constant time: `begin()` random access, `size()`; implies `bidirectional` |
| [sequence\<T\>](sequence.md) | `family.h` | the elements can be written in place: the non-const `begin()` writes; implies `enumerable` |
| [text](text.md) | `family.h` | the object gives its characters, UTF-8: `as_string()` or `as_slice()`, at least one its own, the provider `mixin::text` derives the other; `as_string_view()` and `is_string()` optional; implies `bytes` |
| [weak_container\<T\>](weak_container.md) | `family.h` | a container of objects held by weak pointers, keyed by the object: `count`, `contains`, `sweep`; no range |

## What each class declares

The `families` line of every class of core, by its element type `T` (`value_type` where the class names it so):

| Class | Declares |
|---|---|
| [array](../array/README.md), [inplace_vector](../inplace_vector/README.md) | `contiguous<T>`, `sequence<T>`, `ordered<T>`; `bytes` when `T` is `byte` |
| [deque](../deque/README.md) | `random_access<T>`, `sequence<T>`, `ordered<T>` |
| [duration_error](../duration_error/README.md), [mapper_error](../mapper_error/README.md), [number_error](../number_error/README.md) | `error` |
| [dynamic_array](../dynamic_array/README.md), [vector](../vector/README.md) | `contiguous<T>`, `sequence<T>`, `ordered<T>`, `elements<T>`; `bytes` when `T` is `byte` |
| [flat_map](../flat_map/README.md), [flat_multimap](../flat_multimap/README.md) | `random_access<value_type>`, `lookup<value_type>` |
| [flat_set](../flat_set/README.md), [flat_multiset](../flat_multiset/README.md) | `contiguous<value_type>` |
| [forward_list](../forward_list/README.md) | `sequence<T>`, `ordered<T>` |
| [list](../list/README.md) | `bidirectional<T>`, `sequence<T>`, `ordered<T>` |
| [map](../map/README.md), [multimap](../multimap/README.md), [ordered_map](../ordered_map/README.md) | `lookup<value_type>` |
| [queue](../queue/README.md), [priority_queue](../priority_queue/README.md), [stack](../stack/README.md) | `container_adapter<value_type>` |
| [range](../range/README.md) | `contiguous<T>`, `random_access<T>`, `bidirectional<T>` or `enumerable<T>` by the iterator's concept; `ordered<T>`; `sequence<T>` when the iterator writes |
| [runes](../runes/README.md) | `bidirectional<char32_t>` (and so `enumerable<char32_t>`) |
| [set](../set/README.md), [multiset](../multiset/README.md), [ordered_set](../ordered_set/README.md) | `enumerable<value_type>` |
| [slice](../slice/README.md) | `contiguous<value_type>`, `ordered<value_type>`, `elements<value_type>`; `sequence<value_type>` for a `slice<T>` of a non-const `T`; `text` for `string_slice`, `bytes` for `slice<const byte>` |
| [sorted_map](../sorted_map/README.md), [sorted_multimap](../sorted_multimap/README.md) | `bidirectional<value_type>`, `lookup<value_type>` |
| [sorted_set](../sorted_set/README.md), [sorted_multiset](../sorted_multiset/README.md) | `bidirectional<value_type>` |
| [string](../string/README.md) | `text` (and so `bytes`), `contiguous<char>` (and so `random_access<char>`, `bidirectional<char>`, `enumerable<char>`), and not `bidirectional<char32_t>`: its walk is the characters, and `begin<char32_t>()` is a second kind of its iterator, the one of `runes()`, not a family; the wide strings (`u8string`, `u16string`, `u32string`, `wstring`) `contiguous<CharT>` alone |
| [weak_map](../weak_map/README.md), [weak_multimap](../weak_multimap/README.md), [weak_set](../weak_set/README.md) | `weak_container<Key>` |

[string_view](../aliases.md) and [span](../aliases.md), the standard's views under the library's names, declare
nothing: they are what a function that only reads text or elements takes, not objects that give data.

Outside core: the four containers of [immutable](../../immutable/README.md) declare `immutable<T>` (and
`immutable::vector` `random_access<T>`, `ordered<T>`; `immutable::list` `ordered<T>`; `immutable::map`
`lookup<pair<const Key, T>>`); the two weak containers of [concurrent](../../concurrent/README.md)
`weak_container<Key>`, and its queues, maps, sets and sketches the families of their own module
([concurrent::family](../../concurrent/family/README.md)), none of core's; the ranges of [txt](../../txt/README.md) `regex_matches` and `bidi_runs`
`enumerable<value_type>`, and its eight ranges of occurrences and segments
[txt::family::occurrences](../../txt/family/occurrences.md) or [txt::family::segments](../../txt/family/segments.md),
each of which implies `enumerable<string_slice>`; the error type of every module `error`.

## See also

- [req::declares](../req/declares.md): the concept that asks for a family; [req](../req/README.md): the
  requirements that are not families
- [the mixins](../mixin/README.md): the providers of the shared code
- `tests/core/mixin.cpp`, `tests/core/families_errors.cpp`, `tests/containers/families.cpp`,
  `tests/core/families_data.cpp`
