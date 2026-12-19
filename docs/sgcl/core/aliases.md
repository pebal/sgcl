[sgcl](../README.md) › [core](README.md)

# sgcl::optional\<T\>, pair\<T1, T2\>, tuple\<Ts...\>, error_code, string_view, span\<T\>, byte, this_thread, source_location, the exceptions

```cpp
#include <sgcl/core/aliases.h>   // or <sgcl/core.h>

namespace sgcl {
    using std::optional;  using std::nullopt;  using std::nullopt_t;  using std::make_optional;
    using std::pair;      using std::make_pair;
    using std::tuple;     using std::make_tuple;  using std::tie;  using std::forward_as_tuple;
    using std::tuple_size;  using std::tuple_size_v;
    using std::tuple_element;  using std::tuple_element_t;
    using std::error_code;  using std::error_category;  using std::error_condition;
    using std::string_view;  using std::basic_string_view;
    using std::span;
    using std::byte;
    using std::logic_error;  using std::out_of_range;  using std::length_error;
    using std::invalid_argument;  using std::domain_error;  using std::runtime_error;
    using std::bad_alloc;
    using std::source_location;
    namespace this_thread = std::this_thread;
}
```

The standard types that hold a `tracked_ptr` or a `weak_ptr` correctly as they are, under the library's names so
that the safe set is one namespace. Nothing is added and nothing wrapped: `sgcl::optional<T>` is `std::optional<T>`,
`sgcl::pair` is `std::pair`, `sgcl::tuple` is `std::tuple`, with their helpers (`make_optional`, `make_pair`,
`make_tuple`, `tie`, `forward_as_tuple`, `tuple_size`, `tuple_element`). What makes them safe is their layout: each
keeps every value at a fixed offset of its own, one value per place, so a pointer inside never shares its word with
data, and the collector's pointer map, built by elimination, finds a pointer or null at that offset in every object
and keeps following it ([Pointer maps](../../garbage_collector/overview.md#pointer-maps)). `std::variant`,
`std::any`, `std::function` and `std::expected` do not lay their contents out that way, and the library has types
of its own for them: [variant](variant/README.md), [any](any/README.md), [function](function/README.md), [expected](expected/README.md).
Nothing here for `std::shared_ptr` and `std::weak_ptr`: a managed object is held by a `tracked_ptr`, and shared from
unmanaged memory through `tracked_ptr::to_shared()`.

Where the library hands one back: `optional<T>` from [channel](../async/channel/README.md)'s `receive` and `try_receive`
(empty once the channel is closed and drained), from `try_pop` of [concurrent::queue](../concurrent/queue/README.md) and
[concurrent::stack](../concurrent/stack/README.md), and from `co_await g.next()` of an `async::generator`
([task](../async/task/README.md); empty at the end); `pair` is what the maps hold; `tuple` is what
[when_all](../async/when_all.md) returns.

`error_code` (with `error_category` and `error_condition`) is the standard's error code under the library's name, so
that the public interface of a module names no `std` type: what an [io::error](../io/error/README.md) carries — a value of
`errno` in the system category, or a code of a category of the module's own — compared with `std::errc` conditions
as `std::error_code` is.

`string_view` (with `basic_string_view` for the other character types) is `std::string_view` under the library's
name: the parameter of a function that only reads a text and whose result points into nothing of it, as the
searches of [txt](../txt/README.md) take it. Two words and no owner, no tracked word: a call pays no barrier, whatever
text it is given. A [string](string/README.md) and a text [slice](slice/README.md) convert to it implicitly, reading
their `data()` and `size()` ([operator view_type](mixin/text/as_string_view.md), through their own
[as_string_view](string/as_string_view.md)), and a string is made of it only explicitly, `string(sv)`, a copy spelled
at the call. Its constructors are the standard's, and so are its promises: made of a pointer or an array it reads up
to a NUL, so a null pointer is no text and an array without a NUL is read past its end — where a function that takes
a slice or a `const string&` reads a null pointer as the empty text and an array up to its first NUL or its end. It
declares nothing: it is not a member of [family::text](family/text.md), the family of the objects that give their
text, but the view every other text reaches a function through; a function that keeps text takes a `const string&`, so
that a text that is a string already is kept without a copy.

`span<T>` is the standard's `std::span<T>` under the library's name: the parameter of a function that only reads
bytes or elements of contiguous memory, `span<const byte>`, `span<const int>`, which every contiguous container of
the library and of the standard converts to (`std::span`'s range constructor), and what `as_span()` of a member of
[family::bytes](family/bytes.md) gives — a `string`'s and a text slice's characters as bytes, a `vector<byte>`'s
elements. A pointer and a count, no owner, no tracked word: a call pays no barrier, and the span is valid while
what it views is. It declares nothing. A function that keeps bytes or elements takes the data's family and the
span: the member's `as_slice()` kept with its owner, a [slice](slice/README.md) made of any member of
[family::bytes](family/bytes.md) or [family::elements](family/elements.md), the span copied.

`byte` is the standard's `std::byte` under the library's name: the element of every buffer the library hands out or
takes, `slice<byte>` to read into and `slice<const byte>` to write from.

`this_thread` is `std::this_thread` under the library's name (`yield`, `sleep_for`, `sleep_until`, `get_id`); the
thread itself is the library's own, [thread](thread/README.md), whose callable lives in a managed node.

`source_location` is `std::source_location` under the library's name: the place of a call in the source, its file,
line, column and function. A parameter whose default argument is `source_location::current()` takes the place where
the call is written: [buggify](buggify.md) and [buggify_value](buggify_value.md) name their site by it, and a
[slog::message](../slog/message/README.md) keeps the place of the verb's call, which a handler reads through
[record::source](../slog/record/source.md). It is the same type, so a program may name it either way.

The exceptions the library throws have the library's names as well: `out_of_range` (an index outside a container,
`at`), `length_error` (a size past a container's or a string's maximum), `invalid_argument` and `domain_error` (an
argument outside what a function takes), `logic_error`, `runtime_error`. They are the standard's classes, so
`catch (const std::out_of_range&)` catches what `sgcl::out_of_range` names. `bad_alloc` has the library's name too,
but running out of memory is not something the library reports: out of managed memory, the program ends with a
diagnostic ([collector](collector/README.md#the-memory-limit)).

## Rules

- An `optional`, a `pair` or a `tuple` with a `tracked_ptr` inside lives where a `tracked_ptr` may: on a stack or in
  a managed object, never in unmanaged memory ([README: The rules](README.md#the-rules), 1). It is the pointer's
  rule, and these types add none.
- A `tracked_ptr` in an `optional` that is empty is not there: the word holds nothing the collector follows, and the
  object it held is released with `reset()` or the assignment of `nullopt`, as it would be by a `tracked_ptr` reset.
- A `string_view` views text it does not own, valid while that text lives: it is a parameter, never a field, a
  member of a kept value or a capture of a deferred call. A function that keeps text takes a text of the library
  or the program, `const req::declares<family::text> auto&`, and a `string_view`, which it copies into a `string`
  at the call.
- A `span` views elements it does not own, the same way: a parameter, never a field or a capture of a deferred
  call, and what goes to another thread is a `slice`. A function that keeps bytes takes
  `const req::declares<family::bytes> auto&` and a `span<const byte>`; one that keeps elements
  `const req::declares<family::elements<T>> auto&` and a `span<const T>`: the member's `as_slice()` kept, the span
  copied into a `vector`.
- Thread safety is `std`'s: none. A value shared between threads is held by an [atomic](atomic.md) or handed over
  through a [channel](../async/channel/README.md).

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <span>
#include <type_traits>

using namespace sgcl;

struct Node {
    int value;
    tracked_ptr<Node> next;
};

// The first node with a value above the limit, or nothing: an optional of a tracked_ptr, the
// pointer at a fixed offset of its own, so that the node found stays alive while the optional
// holds it
optional<tracked_ptr<Node>> first_above(tracked_ptr<Node> n, int limit) {
    for (; n; n = n->next) {
        if (n->value > limit) {
            return n;
        }
    }
    return nullopt;
}

int main() {
    tracked_ptr head = make_tracked<Node>(1);
    head->next = make_tracked<Node>(5);
    head->next->next = make_tracked<Node>(9);

    if (auto found = first_above(head, 4)) {
        println("{}", (*found)->value);
    }
    println("{}", first_above(head, 10).has_value());

    pair<tracked_ptr<Node>, int> counted{head, 3};  // each in a word of its own
    auto [node, count] = counted;
    println("{} {}", node->value, count);
    println("{} {} {}", std::is_same_v<optional<int>, std::optional<int>>,
            std::is_same_v<string_view, std::string_view>,
            std::is_same_v<span<const byte>, std::span<const std::byte>>);
}
```

Output:

```text
5
false
1 3
true true true
```

## See also

- [variant](variant/README.md), [any](any/README.md), [function](function/README.md), [expected](expected/README.md): the `std` types that
  needed a version of their own
- [tracked_ptr](tracked_ptr/README.md): the pointer these types hold
- [string](string/README.md), [slice](slice/README.md), [family::text](family/text.md): the text of the library,
  which a `string_view` reads; [family::bytes](family/bytes.md), [family::elements](family/elements.md): what a
  `span` reads
- [channel](../async/channel/README.md), [concurrent::queue](../concurrent/queue/README.md): where an `optional` comes from
- [buggify](buggify.md), [slog::message](../slog/message/README.md): where a `source_location` is taken
- [Pointer maps](../../garbage_collector/overview.md#pointer-maps), [README: The rules](README.md#the-rules)
