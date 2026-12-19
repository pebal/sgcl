[sgcl](../../README.md) › [io](../README.md) › [writer](README.md)

# sgcl::io::writer::writer

```cpp
writer() noexcept = default;                 // (1)
template<class H>
writer(const H& h) noexcept;                 // (2)
template<class T>
writer(const tracked_ptr<T>& p) noexcept;    // (3)
template<class T>
writer(const root_ptr<T>& p) noexcept;       // (4)
template<class T>
writer(unique_ptr<T>&& u) noexcept;          // (5)
template<class W>
writer(W&& w) noexcept(/* see below */);     // (6)
template<class S>
writer(S& s) noexcept;                       // (7)
template<class W>
writer(W&) = delete;                         // (8)
writer(const stream& s) noexcept;            // (9)
writer(const writer&) noexcept = default;    // (10)
writer(writer&&) noexcept = default;         // (11)
```

Constructs a writer. Every form but (1) and (9–11) takes part only for a type that declares
[family::writer](../family/writer.md) and meets its contract: a class with the line and `write` or `async_write`,
a callable of that shape, a type with a `sgcl::family_traits` specialization. Not explicit: such a stream converts
to a writer wherever one is taken. (3–5) to a `const` object take part only where every primitive the writer calls
through it — `write`, `async_write`, `close`, `async_close`, those the class has — is callable on a const object:
every handle's of the library are; a class with a mutable `write` is refused, a compile error, since the writer would
write through the `const`. Every call the writer makes through a const object is made on it as const: a class's const
overload where it has two, its own `read_from` or [fd](fd.md) only where that is const (a mutable own `fd` is not
called: [fd](fd.md) answers -1, no descriptor), the writer's own loop over the const `write` in place of a mutable
`read_from`.

1. An empty writer: it holds no stream, `bool(w)` is `false`, and only [operator bool](operator_bool.md) and
   [==](operator_cmp.md) may be called on it: every other operation, [close](close.md) and the observers included,
   throws `std::logic_error`, an async form at the call, before a task is made.
2. A handle of the library (a `file`, a `buffer`, a `buffered_writer`, a `net::connection`, a
   `slog::rotating_file`): its state is bound, the object the copies of the handle share, never the handle object,
   so the handle may go first. An empty handle (a default-constructed `buffered_writer`) makes an empty writer.
3. A `tracked_ptr` to a stream of the program's: held by it; a null pointer makes an empty writer.
4. A `root_ptr` to one: held, by a `tracked_ptr` of its object; null makes an empty writer.
5. A `unique_ptr` from `make_tracked`, given as a temporary: taken over.
6. A temporary of a class of the program's, or a callable (a lambda that takes the bytes, a function object):
   moved or copied into a managed object of its own, which the writer owns.
7. A stream the library keeps for the life of the process — `io::stdout`, `io::stderr`, `io::stdin`,
   `io::discard` — bound with no owner, as it stands.
8. An lvalue of any other object — a stream or a lambda of the program's on a stack or in a field, a `const`
   one, a `unique_ptr` not given as a temporary — does not bind: a program's stream is made with `make_tracked`
   and passed as a `tracked_ptr`, or given as a temporary. A raw pointer, and a type with the methods and no
   `families` line, have no constructor at all.
9. A [stream](../stream/README.md): its writer half, the owner shared ([as_writer](../stream/as_reader.md)); an empty
   stream makes an empty writer.
10. A copy: the same stream, the three words copied.
11. A move: the same as a copy.

## Parameters

| Parameter | Description |
|---|---|
| `h` | a handle of the library that is a writer |
| `p` | a pointer to a stream of the program's |
| `u` | a `unique_ptr` from `make_tracked`, as a temporary |
| `w` | a stream of the program's or a callable, as a temporary |
| `s` | a stream of the library's that lives as long as the process; (9) a stream value |

## Complexity

Constant: one barrier store for (2–5) and (9), one allocation and the copy or move of `w` for (6), none for the
rest.

## Exceptions

- (6) What the copy or the move of `w` into its managed object throws; none when that is noexcept, and so the
  constructor is.
- The rest: none.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

struct counter {
    using families = sgcl::families<io::family::writer>;

    size_t total = 0;

    expected<size_t, io::error> write(span<const byte> b) {
        total += b.size();
        return b.size();
    }
};

int main() {
    io::writer empty;
    io::writer terminal = io::stdout;  // the process's stream, no owner

    io::buffer kept;
    io::writer memory = kept;  // the buffer's state, shared with kept

    tracked_ptr held = make_tracked<counter>();
    io::writer pointer = held;  // held by the tracked_ptr
    io::writer lambda = [&](span<const byte> data) { held->total += data.size(); };  // cannot fail

    println("{} {} {} {}", bool(empty), bool(terminal), bool(memory), bool(pointer));
    memory.write("into the buffer");
    pointer.write("12345");
    lambda.write("678");
    println("{}, {} bytes counted", kept.text(), held->total);
    println("{} {}", std::is_constructible_v<io::writer, counter&>,
            std::is_constructible_v<io::writer, counter>);
}
```

Output:

```text
false true true true
into the buffer, 8 bytes counted
false true
```

## See also

- [operator bool](operator_bool.md): whether a writer holds a stream
- [reader](../reader/reader.md): the reader's constructors
- [sgcl::io::writer](README.md)
