[sgcl](../../README.md) › [core](../README.md) › mixin

# sgcl::mixin

```cpp
#include <sgcl/core/mixin/mixin.h>   // namespace sgcl::mixin; or <sgcl/core.h>
#include <sgcl/core/family.h>        // namespace sgcl::family; or <sgcl/core.h>
```

Three families of names with one purpose each, in namespaces of their own so that the names are the plain words
and never meet a type's: `family::ordered` in a class's `families` line, `mixin::container_ops` in its list of
bases, `req::declares<family::ordered<>>` in a parameter.

A **mixin** (`namespace sgcl::mixin`, this directory) is a **provider**: a base class that carries the shared code
of a family once, which a class derives naming itself as the first argument and its element type as the second
(`class vector : public mixin::comparable<vector<T>, T>, public mixin::container_ops<vector<T>, T>`) — a flat CRTP
base, no virtual method, no state, its default constructor public and its copy constructor and assignment
protected, so that an aggregate of the program initializes it with braces and nothing takes it by value. It
gives the class its methods — `v.contains(x)`, `v.sort()`, `m.get(key)` — over what the family's contract
promises (`begin()`, `end()`, `find(key)`, the container `c`), and nothing else: a provider declares nothing, and
a class's own method of the same name hides the provider's by ordinary lookup.

A **family** (`namespace sgcl::family`, [the families](../family/README.md)) is the declaration: a tag with a
contract, which a class lists in one line,
`using families = sgcl::families<family::contiguous<T>, family::sequence<T>, family::ordered<T>>;`, and which a
function asks for through
[req::declares](../req/declares.md): `const req::declares<family::enumerable<>> auto& r` takes any range of the
library. Membership is nominal — the class said so, and meets the contract — so `std::vector` is not a member
however much it iterates, and `range(v.begin(), v.end())` ([range](../range/README.md)) is how it enters. A
family and its provider are two things: `vector` declares `family::ordered<T>` and derives
`mixin::container_ops` for the sorts; a class of the program's may declare the family and write the members
itself, or derive the provider to get them. A requirement of a value ([req::equatable](../req/equatable.md),
[req::comparable](../req/comparable.md)) is structural, because a value need not be the library's: an `int`, a
`std::pair`, a class with a `<=>` of its own pass on what they can do; `mixin::comparable` is the provider of a
container's `==` and `<=>` and not a family.

The families of the ranges — `enumerable`, `bidirectional`, `random_access`, `contiguous`, `sequence`, `ordered`
— share one provider, [container_ops](container_ops/README.md): the questions asked of the elements, the order
of the whole range and the writes over every element, with the path chosen by what the class's iterators are
(the back walk of `last_index_of` where the iterator is bidirectional, the O(log n) searches where it is random
access), never by a chain of bases. The maps read by their key have [lookup](lookup/README.md). Two families of
core have operations of their own and no iteration of a range: the adapters of `std`
([container_adapter](container_adapter/README.md): `queue`, `stack`, `priority_queue`) and the containers of objects
held by weak pointers ([weak_container](weak_container/README.md): `weak_map`, `weak_multimap`, `weak_set` and the
two of concurrent). One family of core is no container: the errors of the library ([family::error](../family/error.md)),
the `E` of every `expected` it returns, whose members share the meaning of `message()` and no code, so it has no
provider.

[mixin::text](text/README.md) is the provider of [family::text](../family/text.md): it works over the
contract — the class's `as_string()` or `as_slice()`, at least one its own, and the optional `as_string_view()` —
and gives a member the form it lacks, `is_string()`, `as_span()` (the contract of
[family::bytes](../family/bytes.md)), the read side of a string and the comparisons; a string, a text slice and a
class of the program's derive it beside the line that declares the family. `string_view`, the standard's view
under the library's name, derives nothing and declares nothing: it is text that is read, not a member.

## The rules

- Every condition is on a method, never on the class: `D` is not yet complete when the base is instantiated, so
  a method exists (`requires`, checked at the call) only for the elements and the families that allow it, and a
  class that derives `mixin::container_ops` over elements without `<` simply has no `sort()`, with one line of
  diagnostic when it is called. The element type is the second argument of the provider for the same reason: a
  node that holds a `vector<node>` names it before it is complete.
- A provider is flat and independent — none inherits another, none is a parameter type; a container lists in its
  class head every one it derives — and a name lives in one provider only, because a name found in two bases is
  ambiguous: every `sort` and every `contains` of a value is `mixin::container_ops`'s, every `get` is
  `mixin::lookup`'s.
- A provider that needs to know a family of the class asks `req::declares<D, family::x<>>`: the sorts, `fill` and
  `reverse` of `mixin::container_ops` exist only on a class that declares `family::sequence`, the sorts also only
  where the iterator is random access and `reverse` where it is bidirectional. A class of the program with
  writable iterators and no `family::sequence` line gets no sort, no `fill` and no `reverse`. Each provider's
  page says which families it looks at.
- A container whose own answer is better hides the provider's with a method of the same name: a `sorted_set`'s
  `contains` by the key, its `min()` as `*begin()`, its `lower_bound` down the tree. Hiding hides every overload
  of the name, so a container that keeps the provider's other overloads re-exposes them with a using-declaration,
  or, as the sets do, defines its own.
- The order without a comparator is [sgcl::less](../less/README.md): every type by its `<`, a `char` as an
  `unsigned char`, in `min`, `max`, `is_sorted`, the binary searches, the sorts and the `<=>` of two containers.
- Every provider of core compares its own type equal to itself (`==` and `<=>` of two bases of one type), so that
  a defaulted `==` or `<=>` of a class of the program works beside it and compares the fields; the operators of
  two containers are `mixin::comparable`'s alone, and a class derived from a container of the library compares
  through no operator of the base ([mixin::comparable](comparable/README.md)).
- A class of your own declares its families in one line, derives the providers it wants — two arguments each,
  the final class and the element type — and gives `begin()` and `end()`; the functions over the families see it
  as they see `vector` ([mixin::comparable: Example](comparable/README.md#example),
  [mixin::container_ops: Example](container_ops/README.md#example)). The library writes the bases one per line, in
  alphabetical order of the provider's name, so that a reader finds one in a fixed place and a list never has to
  say why it is ordered as it is.

## Mixins

| Mixin | Header | Description |
|---|---|---|
| [comparable](comparable/README.md) | `sgcl/core/mixin/comparable.h` | `==` and `<=>` between two containers: equal elements in the same order, the lexicographic order; `==` for elements with `==`, `<=>` for elements with `<=>` or `<`, in the element's category (`int` strong, `double` partial, `<` alone weak, `char` strong as `unsigned char`); a class's own operator wins, a derived class gains none; not noexcept, as `std`'s; no family: comparison is structural ([req::comparable](../req/comparable.md)) |
| [container_adapter](container_adapter/README.md) | `sgcl/core/mixin/container_adapter.h` | `empty`, `size` over the protected container `c`: the provider of `family::container_adapter` |
| [container_ops](container_ops/README.md) | `sgcl/core/mixin/container_ops.h` | the one provider of `family::enumerable`, `bidirectional`, `random_access`, `contiguous`, `sequence` and `ordered`: the questions asked of the elements (`find_if`, `find_index`, `exists`, `all`, `count_of`, `for_each`; `contains`, `index_of`, `last_index_of` for elements with `==`; `min`, `max` for elements with `<`), the order of the whole range (`is_sorted`; `binary_search`, `sorted_index_of`, `lower_bound`, `upper_bound` not on a class that names a `hasher`; `sort`, `sort_by`, `stable_sort` where the class declares `sequence` and its iterator is random access) and the writes (`fill` where the class declares `sequence`, `reverse` where it does and the iterator is bidirectional); `last_index_of` from the back on a bidirectional range, the searches in O(log n) steps on a random-access one |
| [lookup](lookup/README.md) | `sgcl/core/mixin/lookup.h` | a map read by its key: `get`, `try_get`, `value_or`, `contains_key`, `keys`, `values`, `values_of`: the provider of `family::lookup` |
| [text](text/README.md) | `sgcl/core/mixin/text.h` | the provider of `family::text`, over the class's `as_string()`, `as_slice()` and `as_string_view()`: the form of the contract the class lacks, `is_string()`, `as_span()`; the read side of `std::string_view` (`find`, `starts_with`, `contains`, `compare`…), `as_string_view()` and the implicit conversion to `string_view` over stable characters; the comparisons with another text of the family, a view, a literal, a pointer and a `std::basic_string`; for `string`, `slice<const CharT>` and a class of the program |
| [weak_container](weak_container/README.md) | `sgcl/core/mixin/weak_container.h` | `contains` of an object, over the class's `count`: the provider of `family::weak_container` |

## Who derives what

The providers each container of the library derives; what it declares is in
[the families](../family/README.md#what-each-class-declares). A container that derives `container_ops`
has every member of it whose conditions its elements and iterators meet, less those it hides with its own.

| Class | Mixin | What it gives the class |
|---|---|---|
| [array](../array/README.md) | [comparable](comparable/README.md), [container_ops](container_ops/README.md) | `==` and `<=>`; the walks, searches and sorts (`fill` its own) |
| [deque](../deque/README.md) | [comparable](comparable/README.md), [container_ops](container_ops/README.md) | `==` and `<=>`; the walks, searches and sorts |
| [dynamic_array](../dynamic_array/README.md) | [comparable](comparable/README.md), [container_ops](container_ops/README.md) | `==` and `<=>`; the walks, searches and sorts |
| [flat_map](../flat_map/README.md), [flat_multimap](../flat_multimap/README.md) | [comparable](comparable/README.md), [container_ops](container_ops/README.md), [lookup](lookup/README.md) | `==` and `<=>`; the walks, searches and sorts (`contains`, `min`, `max`, `lower_bound`, `upper_bound` its own); `get`, `try_get`, `value_or`, `contains_key`, `keys`, `values`, `values_of` |
| [flat_set](../flat_set/README.md), [flat_multiset](../flat_multiset/README.md) | [comparable](comparable/README.md), [container_ops](container_ops/README.md) | `==` and `<=>`; the walks, searches and sorts (`contains`, `min`, `max`, `lower_bound`, `upper_bound` its own) |
| [forward_list](../forward_list/README.md) | [comparable](comparable/README.md), [container_ops](container_ops/README.md) | `==` and `<=>`; the walks, searches and sorts (`sort`, `reverse` its own) |
| [immutable::list](../../immutable/list/README.md) | [comparable](comparable/README.md), [container_ops](container_ops/README.md) | `==` and `<=>` (its own `==`); the walks, searches and sorts (no sort, no write) |
| [immutable::map](../../immutable/map/README.md) | [container_ops](container_ops/README.md), [lookup](lookup/README.md) | the walks and the searches by value or predicate (`contains` its own; no search of a sorted range: the walk is a hash table's); `get`, `try_get`, `value_or`, `contains_key`, `keys`, `values`, `values_of`; its own `==` |
| [immutable::set](../../immutable/set/README.md) | [container_ops](container_ops/README.md) | the walks and the searches by value or predicate (`contains` its own; no search of a sorted range: the walk is a hash table's); its own `==` |
| [immutable::vector](../../immutable/vector/README.md) | [comparable](comparable/README.md), [container_ops](container_ops/README.md) | `==` and `<=>` (its own `==`); the walks, searches and sorts (no sort, no write) |
| [inplace_vector](../inplace_vector/README.md) | [comparable](comparable/README.md), [container_ops](container_ops/README.md) | `==` and `<=>`; the walks, searches and sorts |
| [list](../list/README.md) | [comparable](comparable/README.md), [container_ops](container_ops/README.md) | `==` and `<=>`; the walks, searches and sorts (`sort`, `reverse` its own) |
| [map](../map/README.md), [multimap](../multimap/README.md), [ordered_map](../ordered_map/README.md) | [container_ops](container_ops/README.md), [lookup](lookup/README.md) | the walks and the searches by value or predicate (`contains` its own; no search of a sorted range: the walk is a hash table's); `get`, `try_get`, `value_or`, `contains_key`, `keys`, `values`, `values_of`; its own `==` |
| [range](../range/README.md) | [comparable](comparable/README.md), [container_ops](container_ops/README.md) | `==` and `<=>`; the walks, searches and sorts (the writes when the iterator writes) |
| [runes](../runes/README.md) | [container_ops](container_ops/README.md) | the walks, searches and sorts (`container_ops<runes, char32_t>`) |
| [set](../set/README.md), [multiset](../multiset/README.md), [ordered_set](../ordered_set/README.md) | [container_ops](container_ops/README.md) | the walks and the searches by value or predicate (`contains` its own; no search of a sorted range: the walk is a hash table's); its own `==` |
| [slice\<const T\>](../slice/README.md), [slice\<T\>](../slice/README.md), `T` not a character | [comparable](comparable/README.md), [container_ops](container_ops/README.md) | `==` and `<=>`; the walks, searches and sorts (no write for a `const T`) |
| [sorted_map](../sorted_map/README.md), [sorted_multimap](../sorted_multimap/README.md) | [comparable](comparable/README.md), [container_ops](container_ops/README.md), [lookup](lookup/README.md) | `==` and `<=>`; the walks, searches and sorts (`contains`, `min`, `max`, `lower_bound`, `upper_bound` its own); `get`, `try_get`, `value_or`, `contains_key`, `keys`, `values`, `values_of` |
| [sorted_set](../sorted_set/README.md), [sorted_multiset](../sorted_multiset/README.md) | [comparable](comparable/README.md), [container_ops](container_ops/README.md) | `==` and `<=>`; the walks, searches and sorts (`contains`, `min`, `max`, `lower_bound`, `upper_bound` its own) |
| [string](../string/README.md) | [text](text/README.md) | the text's members and operators; a string enters the ranges as `as_slice()` |
| [string_slice](../slice/README.md), [slice\<char\>](../slice/README.md) | [text](text/README.md), [container_ops](container_ops/README.md) | the text's members and operators; the walks, searches and sorts (`contains` the text's) |
| [vector](../vector/README.md) | [comparable](comparable/README.md), [container_ops](container_ops/README.md) | `==` and `<=>`; the walks, searches and sorts |

Not in the table: the adapters (`stack`, `queue`, `priority_queue`), `expiry_queue`, the weak containers and the
concurrent ones — none iterates as a range of values. The adapters derive
[mixin::container_adapter](container_adapter/README.md), the weak containers
[mixin::weak_container](weak_container/README.md), and the concurrent ones declare the families of their own module
([concurrent::family](../../concurrent/family/README.md)), the rings and the maps deriving its two providers
([concurrent::mixin](../../concurrent/mixin/README.md)); `expiry_queue` derives none. Outside core, the ranges of
[txt](../../txt/README.md) (`bidi_runs`, `collated_matches`, `regex_matches`, the matches of a search, the segments
of a text, `line_breaks`) derive `container_ops` beside the providers of their own module.

## See also

- [the families](../family/README.md): the tags, their contracts and implications, `families` and `family_traits`
- [req](../req/README.md): the requirements that are not families, and their rules
- [sgcl::less](../less/README.md): the order of the elements and the keys
- [core](../README.md): the containers that derive the providers
- `tests/core/mixin.cpp`, `tests/core/families_containers.cpp`, `tests/containers/mixins.cpp`
