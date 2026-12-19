[sgcl](../../README.md) › [core](../README.md)

# sgcl::slice\<T\>

```cpp
#include <sgcl/core/slice.h>   // or <sgcl/core.h>

namespace sgcl {
    template<class T>
    class slice {
    public:
        // V is std::remove_cv_t<T>; so for a T not const: no sequence<V> for a const T,
        // and family::text besides for string_slice, family::bytes for slice<const byte>
        using families = sgcl::families<family::contiguous<V>, family::sequence<V>, family::ordered<V>,
                                        family::elements<V>>;
    };

    using string_slice = slice<const char>;   // sgcl/core/slice.h
}
```

**Requires [box](../box/README.md) outside a stack or a managed object.**

`sgcl::slice<T>` is the elements `[begin, end)` of some contiguous storage and the managed object they lie in, kept
alive by the slice for as long as the slice exists: what a slice is in Go (a piece of the array that shares it and
holds it), and what `std::span` and `std::string_view` are not (a range with no duty to keep its memory). Three
words: the owner, a `tracked_ptr` to the object — a [string](../string/README.md), the buffer of a [vector](../vector/README.md), the
block of a [buffered_reader](../../io/buffered_reader/README.md) — and two raw pointers into it. A slice always holds its owner: it is
made of what holds a `tracked_ptr` to its memory — a string, a vector, a managed array, another slice, a member of
a data family through its `as_slice()` (`s.as_slice()`, `v.as_slice()`, a line of `read_line`, a string's `substr`
and `trim`) — or of an owner given by whoever knows it, never guessed from an address (a pointer into an object
finds the object only within its first page). Only an empty slice has no owner: a default one and every empty
piece, which keeps nothing alive; a piece with elements holds the same owner as what it was cut from. Memory
without one — a stack array, a `std::vector`, a `std::string`, a literal — is read through a `span` or a
`string_view`, and copied into a `vector` or a `string` to be kept.

What it is for: a piece of a string with no copy — a token, a field, a line, the pieces of `split` — kept in a
container or a managed object as it is, the source alive for as long as any piece is; a line of a file handed out
by a reader without an allocation, valid after the reader has moved on to the next block; a fragment of a buffer
given to an asynchronous `read`, the buffer held by the argument while the task waits, or sent to another thread.
`string_slice`, the slice of `const char`, is text and the spelling of a piece of text wherever it is written (it is
declared in `slice.h`, beside the class, and `string.h` includes it); it has the read interface of a string
([mixin::text](../mixin/text/README.md): `find`, `starts_with`, `compare`, …, and `trim`, `substr` of its own); `slice<byte>` is a buffer to read into,
`slice<const byte>` data to write; `slice<T>` of anything else is a span with an owner.

A slice is the shared form of the data families ([the families](../family/README.md)): every `slice<T>` declares
[elements](../family/elements.md)`<T>` beside `contiguous<T>` and `ordered<T>` (and `sequence<T>` where `T` is not
`const`), `string_slice` declares [text](../family/text.md) (and so [bytes](../family/bytes.md)), and
`slice<const byte>` declares `bytes`. A `slice<const T>` is made of any member of these families — a `string`, a
`vector`, a managed array, a class of the program's — through the member's `as_slice()`, with the owner carried
over ([constructor](slice.md)); a slice's own `as_slice()` is itself, `as_string_view()` the characters of a text
slice as a view, `as_span()` the bytes of a byte or a text slice.

What it costs: a slice is a `tracked_ptr`'s copy — the write barrier, and the registration of the thread's stack
the first time a managed word lands on it. The empty slice is three word stores: a null owner roots nothing. The
rule the paths keep is that a non-null owner never lands on a stack the collector does not know: the constructor
from an owner, and the copy and the assignment from a slice with one, register.

## Rules

- A slice is made only of what holds its memory: a member of a data family, another slice, or an owner given with
  the range. Unmanaged memory makes none: a function that only reads it takes a `span<const T>` or a
  `string_view`, and what keeps it copies it into a `vector` or a `string` first. What goes into unmanaged memory
  is a `std::span` of the slice ([operator std::span](operator_conv.md)), valid while the slice lives.
- The owner is explicit: `slice(owner, first, last)` with the object the elements lie in; a null owner with
  elements is refused (`std::invalid_argument`), and in a debug build the constructor asserts that `[first, last)`
  lies in it. A slice of a `string` or a `vector` comes from the container (`as_slice`), which knows its object.
- `data()` is not terminated: a slice is a range, not a C string; `str()` for a `std::string`, `string(s)` for a
  string. `slice(nullptr)` and a text slice of `0` do not compile.
- A text slice is made, with its owner, of a `string` and of every other member of
  [family::text](../family/text.md): implicitly where the member's `as_slice()` is its own, by a spelled
  construction, `string_slice(t)`, where the class has none of its own — the provider's, or none at all (a text
  built on each call gives a slice of the string it builds, which the slice holds). A literal, a `std::string_view` or a `std::string` is no member: it is
  read as a `string_view`, or copied into a `string` (`string("…")`) where a slice of it is wanted. A slice may be
  kept wherever a `tracked_ptr` may — a field, a coroutine, another thread — since it holds what it shows.
- A slice's elements are `T`: a `slice<int>` writes through, a `slice<const int>` does not; `slice<T>` converts to
  `slice<const T>`, the owner carried over.
- A text is bytes where bytes are kept: `slice<const byte>` is made, implicitly, from every member of
  [family::bytes](../family/bytes.md) with an `as_slice()` of its own — a `string` or a text slice (its characters'
  bytes, the owner carried over), a `vector<byte>` or a `dynamic_array<byte>` (its buffer), a class of the
  program's (its `as_slice()`) — and a member without `as_slice()`, an `array<byte, N>` or an
  `inplace_vector<byte, N>` among them, whose bytes lie inside the object, has its `as_span()` copied into a
  buffer of the slice's own by an explicit construction, `slice<const byte>(a)`, so the copy stands at the call
  ([slice](slice.md)). Nothing goes the other way: bytes are not text, and a `slice<byte>` to write into is made
  from nothing of this. A function that only reads bytes takes a `span<const byte>` and a text beside it, so a
  literal and a `std::string` are given as they are: `hex::encode("abc")`, `crc32::of(message)`.
- The elements a slice points at are the memory of that moment: a reader reuses its block for the
  next lines, a vector overwrites its buffer, so a slice kept across such a change reads what was written since,
  not what it read before (what a vector's elements are then is on [as_slice](../vector/as_slice.md)). A slice kept
  for its text is copied first (`string(line)`).
- Inside a managed object, the raw `begin` and `end` are words the collector's pointer map traces like any
  address-holding word, so the destructor nulls them: a container slot a slice was destroyed in keeps nothing alive.
- Threads share a slice the way they share a `tracked_ptr` ([The rules](../README.md#the-rules), 6): a slice variable
  that one thread replaces while others read it needs the program's synchronization (three words: not an atomic).
- A slice of `char` orders its elements as `unsigned char` on every platform — `<=>`, `min`, `max`, `sort`, the
  binary searches — as text does, unlike a `std::span<char>` compared element by element with the platform's
  `char` ([sgcl::less](../less/README.md)).

## Template parameters

| Parameter | Description |
|---|---|
| `T` | The type of the elements, `const` for a slice that does not write. A character type gives the text interface to `slice<const T>`; `byte` and `const byte` are the buffers of the library. |

## Member types

| Type | Definition |
|---|---|
| `element_type` | `T` |
| `value_type` | `std::remove_cv_t<T>` |
| `size_type` | `size_t` |
| `difference_type` | `ptrdiff_t` |
| `pointer` | `T*` |
| `const_pointer` | `const T*` |
| `reference` | `T&` |
| `const_reference` | `const T&` |
| `iterator` | `T*` |
| `const_iterator` | `const T*` |
| `reverse_iterator` | `std::reverse_iterator<iterator>` |
| `const_reverse_iterator` | `std::reverse_iterator<const_iterator>` |
| `basic_iterator<K>` | the iterator of the kind `K` that [begin](begin.md)`<K>()` and [end](end.md)`<K>()` walk on a slice of bytes of text, `K = value_type` by default: `iterator` for the default kind, [runes::iterator](../runes-iterator/README.md) for `char32_t`, the code points decoded from UTF-8 |
| `view_type` | the standard's view of the characters of a slice of a character type `CharT`, `std::basic_string_view<CharT>` (`string_view` for `string_slice`), which [as_string_view](as_string_view.md) returns and the text members take; for a slice of other elements, where those members take no part, a type no argument converts to |

## Member objects

| Member | Description |
|---|---|
| `npos` | `static constexpr size_type`, `size_type(-1)`: "to the end" as a count, "not found" as a position |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](slice.md) | constructs a slice of an owner, of another slice or of a member of a data family |
| `(destructor)` | nulls the two raw pointers; the owner is released as a `tracked_ptr` is |
| [operator=](operator_assign.md) | assigns another slice |

#### Element access

| Function | Description |
|---|---|
| [operator[]](operator_at.md) | access the element at a position |
| [front](front.md) | access the first element |
| [back](back.md) | access the last element |
| [data](data.md) | the elements as a plain pointer |

#### Iterators

| Function | Description |
|---|---|
| [begin, cbegin](begin.md) | an iterator to the beginning; on a text slice `begin<char32_t>()` to the first code point, the iterator of `runes()` |
| [end, cend](end.md) | an iterator to the end; on a text slice `end<char32_t>()` past the last code point |
| [rbegin, crbegin](rbegin.md) | a reverse iterator to the beginning |
| [rend, crend](rend.md) | a reverse iterator to the end |

#### Capacity

| Function | Description |
|---|---|
| [empty](empty.md) | checks whether the slice is empty |
| [size](size.md) | the number of elements |
| [size_bytes](size_bytes.md) | the size of the elements in bytes |

#### Observers

| Function | Description |
|---|---|
| [owner](owner.md) | the managed object the elements lie in, null for a default slice and every empty piece |

#### Subslices

| Function | Description |
|---|---|
| [subslice](subslice.md) | the elements `[pos, pos + n)`, a slice of the same owner |
| [subspan](subspan.md) | the same, `std::span`'s name |
| [first](first.md) | the first `n` elements |
| [last](last.md) | the last `n` elements |
| [as_slice](as_slice.md) | the slice itself, the question every container with a buffer answers: the `as_slice()` of `family::elements`, `text` and `bytes` |

#### Modifiers

| Function | Description |
|---|---|
| [remove_prefix](remove_prefix.md) | narrows the slice from the start |
| [remove_suffix](remove_suffix.md) | narrows the slice from the end |
| [swap](swap.md) | swaps two slices |

#### Text

The members of `slice<const CharT>` for a character type `CharT`: each piece is a slice of the same owner, nothing
copied, and an empty piece the empty slice, without an owner.

| Function | Description |
|---|---|
| [substr](substr.md) | the characters `[pos, pos + n)`, `std::string_view`'s name for `subslice` |
| [trim](trim.md) | the text without white space, or the given characters, at both ends |
| [trim_left](trim_left.md) | the same at the start |
| [trim_right](trim_right.md) | the same at the end |
| [trim_prefix](trim_prefix.md) | the text without a prefix, when it is there |
| [trim_suffix](trim_suffix.md) | the text without a suffix, when it is there |
| [contains](contains.md) | checks for a substring or a character; for other elements, for an element |

#### Conversions

| Function | Description |
|---|---|
| [operator std::span](operator_conv.md) | the elements as a `std::span`, without the owner |
| [as_string_view](as_string_view.md) | the characters of a slice of characters as a `basic_string_view`, without the owner: the `as_string_view()` of `family::text` |
| [as_span](as_span.md) | the bytes of a byte slice, or of a text slice's characters, as a `span<const byte>`: the `as_span()` of `family::bytes` |

#### From mixin::text

The read side of `std::string_view`, for `slice<const CharT>` ([mixin::text](../mixin/text/README.md)), read
through `as_string_view()` with nothing copied.

| Function | Description |
|---|---|
| [as_string](../mixin/text/as_string.md) | the characters as a `string`: the same object for the whole of a string, a copy for a piece |
| [is_string](../mixin/text/is_string.md) | `true`: the text is a string value of its own |
| [operator view_type](../mixin/text/as_string_view.md) | the characters as a `std::basic_string_view` |
| [str](../mixin/text/str.md) | a `std::basic_string` of the characters |
| [length](../mixin/text/length.md), [at](../mixin/text/at.md) | the number of characters, the character at a position with bounds checking |
| [compare](../mixin/text/compare.md), [starts_with](../mixin/text/starts_with.md), [ends_with](../mixin/text/ends_with.md), [equal_fold](../mixin/text/equal_fold.md) | compare the text |
| [find](../mixin/text/find.md), [rfind](../mixin/text/rfind.md), [find_first_of](../mixin/text/find_first_of.md), [find_last_of](../mixin/text/find_last_of.md), [find_first_not_of](../mixin/text/find_first_not_of.md), [find_last_not_of](../mixin/text/find_last_not_of.md) | search the text |
| [copy](../mixin/text/copy.md) | copies characters out |
| [runes](../mixin/text/runes.md), [rune_count](../mixin/text/rune_count.md), [decode](../mixin/text/decode.md), [is_valid_utf8](../mixin/text/is_valid_utf8.md) | the code points of a UTF-8 text |

#### From mixin::container_ops

The questions asked of the elements, the order of the whole range and the writes over every element, carried by
every container of the library ([mixin::container_ops](../mixin/container_ops/README.md)). The sorts, `fill` and `reverse`
only for a slice whose elements are not `const`; `char` elements order as `unsigned char` on every platform.

| Function | Description |
|---|---|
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
| [binary_search](../mixin/container_ops/binary_search.md) | checks whether a sorted slice holds a value |
| [lower_bound](../mixin/container_ops/lower_bound.md), [upper_bound](../mixin/container_ops/upper_bound.md) | the first element not less than, greater than a value, in a sorted slice |
| [sorted_index_of](../mixin/container_ops/sorted_index_of.md) | the position of a value in a sorted slice |
| [fill](../mixin/container_ops/fill.md) | assigns a value to every element |
| [reverse](../mixin/container_ops/reverse.md) | reverses the order of the elements |

## Non-member functions

| Function | Description |
|---|---|
| [as_bytes, as_writable_bytes](as_bytes.md) | the bytes of the elements, a slice of the same owner |
| `operator==`, `operator<=>` | compare the elements lexicographically, in the element's category ([mixin::comparable](../mixin/comparable/README.md)) for a slice of elements that are not characters, a `slice<T>` with a `slice<const T>` both ways; a text slice compares as text, bytes as `unsigned char`, with another text slice, a `string`, a class of the program that is a text, a `std::string_view`, a `std::string`, a literal and a C string ([mixin::text](../mixin/text/operator_cmp.md)) |
| [operator+](../string/operator_arith.md) | a new string of a text slice and a string, another text slice, a literal, a pointer or a character |
| `operator<<` | writes a text slice to a `std::basic_ostream` |

## Specializations

`std::hash<slice<const CharT>>`, `std::equal_to<slice<const CharT>>` and `std::less<slice<const CharT>>` are
transparent: a slice hashes as a `string` of the same characters does, and a map keyed by slices is looked up by a
`string`, a `std::string_view`, a `std::string`, a literal or a pointer without a copy.

## Complexity

Every member function is constant, but the text's searches and trims, linear in the characters they read, and the
mixins' questions, linear in the elements (logarithmic for the binary searches). The constructor from a member of
`bytes` without `as_slice()` is linear in the bytes it copies.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

// A tokenizer whose tokens are slices of the text: nothing copied, the text alive for as long as
// any token is, wherever the tokens go
struct Token {
    string_slice text;
    int line;
};

vector<Token> tokenize(const string& source) {
    vector<Token> tokens;
    int line = 1;
    for (auto raw : source.split('\n')) {  // each piece a slice of source
        for (auto word : string(raw).fields()) {  // a string of the line: one allocation per line
            tokens.push_back({word, line});
        }
        ++line;
    }
    return tokens;
}

int main() {
    vector<Token> tokens;
    {
        string source = "let x = 1\nlet y = x + 2";  // dies at the brace, as a variable
        tokens = tokenize(source);
    }
    collector::force_collect();  // optional, to show the result at once
    for (auto& t : tokens) {  // the texts live on: each slice holds its line
        println("{}: {}", t.line, t.text);
    }
    println("{} tokens, {}", tokens.size(), tokens[0].text.owner() ? "held" : "not held");
}
```

Output:

```text
1: let
1: x
1: =
1: 1
2: let
2: y
2: =
2: x
2: +
2: 2
10 tokens, held
```

## See also

- [string](../string/README.md): `as_slice`, `split` and `fields` hand out slices; a string of a slice
- [vector](../vector/README.md): `as_slice` over the buffer
- [family::text](../family/text.md), [family::bytes](../family/bytes.md), [family::elements](../family/elements.md):
  the families a slice declares and is made of
- [buffered_reader](../../io/buffered_reader/README.md): lines as slices of the block; [reader](../../io/reader/README.md), [writer](../../io/writer/README.md): `async_read`
  and `async_write` take slices, `read` and `write` spans
- [utf8, unicode, runes](../utf8/README.md): the code points of a text slice
- [tracked_ptr](../tracked_ptr/README.md): the owner's word and its barrier
- [README: Text](../README.md#text): the rules of text in and text out
- [README: The rules](../README.md#the-rules)
