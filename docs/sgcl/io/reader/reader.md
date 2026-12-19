[sgcl](../../README.md) › [io](../README.md) › [reader](README.md)

# sgcl::io::reader::reader

```cpp
reader() noexcept = default;                 // (1)
template<class H>
reader(const H& h) noexcept;                 // (2)
template<class T>
reader(const tracked_ptr<T>& p) noexcept;    // (3)
template<class T>
reader(const root_ptr<T>& p) noexcept;       // (4)
template<class T>
reader(unique_ptr<T>&& u) noexcept;          // (5)
template<class R>
reader(R&& r) noexcept(/* see below */);     // (6)
template<class S>
reader(S& s) noexcept;                       // (7)
template<class R>
reader(R&) = delete;                         // (8)
reader(const stream& s) noexcept;            // (9)
reader(const reader&) noexcept = default;    // (10)
reader(reader&&) noexcept = default;         // (11)
```

Constructs a reader. Every form but (1) and (9–11) takes part only for a type that declares
[family::reader](../family/reader.md) and meets its contract: a class with the line and `read` or `async_read`, a
callable of that shape, a type with a `sgcl::family_traits` specialization. Not explicit: such a stream converts to a
reader wherever one is taken. (3–5) to a `const` object take part only where every primitive the reader calls through it
— `read`, `async_read`, `close`, `async_close`, those the class has — is callable on a const object: every handle's of
the library are; a class with a mutable `read` is refused, a compile error, since the reader would write through the
`const`. Every call the reader makes through a const object is made on it as const: a class's const overload where it
has two, its own [read_full](read_full.md), [read_all](read_all.md) or [fd](fd.md) only where that is const (a
mutable own `fd` is not called: [fd](fd.md) answers -1, no descriptor), the reader's own body over the const `read`
in place of a mutable `read_full` or `read_all`.

1. An empty reader: it holds no stream, `bool(r)` is `false`, and only [operator bool](operator_bool.md) and
   [==](operator_cmp.md) may be called on it: every other operation, [close](close.md) and the observers included,
   throws `std::logic_error`, an async form at the call, before a task is made.
2. A handle of the library (a `file`, a `buffer`, a `buffered_reader`, a `net::connection`, a `follower`): its
   state is bound, the object the copies of the handle share, never the handle object, so the handle may go first.
   An empty handle (a default-constructed `buffered_reader`) makes an empty reader.
3. A `tracked_ptr` to a stream of the program's: held by it; a null pointer makes an empty reader.
4. A `root_ptr` to one: held, by a `tracked_ptr` of its object; null makes an empty reader.
5. A `unique_ptr` from `make_tracked`, given as a temporary: taken over.
6. A temporary of a class of the program's, or a callable (a lambda that fills the buffer and says how much, a
   function object): moved or copied into a managed object of its own, which the reader owns.
7. A stream the library keeps for the life of the process — `io::stdin`, `io::stdout`, `io::stderr`,
   `io::discard` — bound with no owner, as it stands.
8. An lvalue of any other object — a stream or a lambda of the program's on a stack or in a field, a `const`
   one, a `unique_ptr` not given as a temporary — does not bind: a program's stream is made with `make_tracked`
   and passed as a `tracked_ptr`, or given as a temporary. A raw pointer, and a type with the methods and no
   `families` line, have no constructor at all.
9. A [stream](../stream/README.md): its reader half, the owner shared ([as_reader](../stream/as_reader.md)); an empty
   stream makes an empty reader.
10. A copy: the same stream, the three words copied.
11. A move: the same as a copy.

## Parameters

| Parameter | Description |
|---|---|
| `h` | a handle of the library that is a reader |
| `p` | a pointer to a stream of the program's |
| `u` | a `unique_ptr` from `make_tracked`, as a temporary |
| `r` | a stream of the program's or a callable, as a temporary |
| `s` | a stream of the library's that lives as long as the process; (9) a stream value |

## Complexity

Constant: one barrier store for (2–5) and (9), one allocation and the copy or move of `r` for (6), none for the
rest.

## Exceptions

- (6) What the copy or the move of `r` into its managed object throws; none when that is noexcept, and so the
  constructor is.
- The rest: none.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

struct countdown {
    using families = sgcl::families<io::family::reader>;

    int n = 3;

    size_t read(span<byte> b) {
        if (n == 0 || b.empty()) {
            return 0;
        }
        b[0] = byte('0' + --n);
        return 1;
    }
};

int main() {
    io::reader empty;
    io::reader handle = io::buffer("from a buffer\n");  // the buffer's state is bound
    io::reader standard = io::stdin;                    // the process's stream, no owner

    tracked_ptr held = make_tracked<countdown>();
    io::reader pointer = held;                          // held by the tracked_ptr
    io::reader taken = make_tracked<countdown>();       // a unique_ptr temporary, taken over
    io::reader temporary = countdown{};                 // copied into a managed object of its own
    io::reader lambda = [](span<byte>) -> size_t { return 0; };

    println("{} {} {} {} {} {} {}", bool(empty), bool(handle), bool(standard), bool(pointer),
            bool(taken), bool(temporary), bool(lambda));
    io::copy(io::stdout, handle);
    println("{} {} {}", pointer.read_all_text().value(), taken.read_all_text().value(),
            temporary.read_all_text().value());
    println("{} {}", std::is_constructible_v<io::reader, countdown&>,
            std::is_constructible_v<io::reader, countdown*>);
}
```

Output:

```text
false true true true true true true
from a buffer
210 210 210
false false
```

## See also

- [operator bool](operator_bool.md): whether a reader holds a stream
- [writer](../writer/writer.md): the writer's constructors
- [sgcl::io::reader](README.md)
