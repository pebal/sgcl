[sgcl](../../README.md) › [encoding](../README.md) › [xml](README.md)

# sgcl::encoding::xml::save, async_save

```cpp
template<class T>
static expected<void, error> save(string_view path, string_view name, const T& value);     // (1)
template<class T>
static async::task<expected<void, error>> async_save(string path, string name, T value)    // (2)
    noexcept(/* see below */);
template<size_t N>
static async::task<expected<void, error>> async_save(string path, string name,             // (3)
                                                     const char (&value)[N]) noexcept;
expected<void, error> save(string_view path) const;                                        // (4)
template<class V, class T>
static expected<void, error> save(string_view path, string_view name, const V& value,      // (5)
                                  const mapper_view<T>& view);
template<class V, class T>
static async::task<expected<void, error>> async_save(string path, string name, V value,    // (6)
                                                     mapper_view<T> view)
    noexcept(/* see below */);
```

Writes a file whole, in one line: `xml::save("feed.xml", "feed", f)`, `doc.save("feed.xml")`. The file is made or
written over, and a new line follows the text.

1. The element `name` made of a program's `value`, as [stringify](stringify.md) writes it, compact.
2. (1) in a task: the file is written on a thread of the blocking pool, and the worker is given back meanwhile.
   The arguments are taken by value and made the task's own at the call, before the task exists: a task runs after
   the call that made it, and the caller's objects may be gone as soon as the call returns.
3. (2) for a literal or another array of `char`, taken by reference: its characters up to its first NUL or its end,
   whichever comes first, copied at the call into a `string` the task holds, so an array without a NUL is never read
   past its end.
4. This node, as [to_string](to_string.md) writes it, compact. Its form for a task, `doc.async_save("feed.xml")`, is
   [mixin::file_format's](../mixin/file_format/save.md), the node copied into the task and this save run on the
   blocking pool.
5. The element `name` of a value through a [view](../../core/mapper_view/README.md) of `T`, as
   [stringify](stringify.md)`(name, value, view)` writes it.
6. (5) in a task, the same way as (2).

## How it works

(2), (3) and (6) are plain calls that make the value the task's own and move it, the path and the name (and the view)
into the task, before the task exists; the writing is (1) or (5) on the
[blocking pool](../../async/spawn_blocking.md). A value that owns its data (a program's value, a `string`, a
`std::string`) is moved, no copy beyond the argument's own, and a text [slice](../../core/slice/README.md), which
holds its owner, is kept as it is; each is held until the task ends. A text that views characters it does not own is
copied at the call: a `string_view` (the standard's view) and a `char` pointer into a `string` of its characters, a
literal and another array of `char` (3) into a `string` of its characters up to its first NUL or its end. So the task
writes such a text as it was at the call and never reads the caller's memory, which may change or end as soon as the
call returns. That copy, linear in the length of the text, is the one cost beyond the writing.

Both forms take the same texts as the element's value, each written as the string of the same characters: a
`string`, a `std::string`, a `string_view` (`std::string_view`), a text slice, a literal
or another array of `char` (up to its first NUL or its end, whichever comes first) and a `char*` or a `const char*`
(up to its NUL; a null pointer is the empty text).

## Parameters

| Parameter | Description |
|---|---|
| `path` | the path of the file |
| `name` | the name of the element the value is written as |
| `value` | the value of a program's type, described by `describe(field_list&)`, or a text |
| `view` | (5–6) the view the `T`s are written through |

## Return value

Nothing; otherwise the [error](../error/README.md): `errc::io` when the file cannot be written, the error of the
file system in `io_error()`, with no place (its message is `input/output error: ` and the stream's message), and
(1–2), (5–6) what [stringify](stringify.md) fails with, `errc::unsupported_value` for a value with no form in XML.

## Complexity

Linear in the length of the text written.

## Exceptions

- (1), (5) What [stringify](stringify.md) throws.
- (2), (6) What the move constructor of the value throws, at the call; none — the call is noexcept — when it cannot
  throw, and for a text: a view or a pointer copied into a string, a slice kept. What (1) or (5) throws,
  the task's `co_await` or `wait()` throws again.
- (3) None at the call, which is noexcept. What (1) throws, the task's `co_await` or `wait()` throws again.
- (4) `length_error` when the text would pass `string::max_size()`.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

struct point {
    int x = 0;
    int y = 0;

    void describe(field_list& f) {
        f.add("x", x).attribute();
        f.add("y", y).attribute();
    }
};

async::task<> in_a_task(encoding::xml doc) {
    auto saved = co_await doc.async_save("doc.xml");
    println(saved.has_value());
}

int main() {
    encoding::xml::save("point.xml", "point", point{3, 4}).value();
    print(io::read_all_text(io::open("point.xml").value()).value());

    in_a_task(encoding::xml("doc", "text")).wait();
    print(io::read_all_text(io::open("doc.xml").value()).value());

    auto nowhere = encoding::xml("a").save("no/such/directory/a.xml");
    println(nowhere.error().code() == encoding::errc::io);
}
```

Output:

```text
<point x="3" y="4"/>
true
<doc>text</doc>
true
```

## See also

- [load](load.md): the way back
- [mixin::file_format::save](../mixin/file_format/save.md): the form of (4) for a task
- [to_string](to_string.md), [stringify](stringify.md): the text without a file
- [sgcl::encoding::xml](README.md)
