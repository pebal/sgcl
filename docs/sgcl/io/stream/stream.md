[sgcl](../../README.md) › [io](../README.md) › [stream](README.md)

# sgcl::io::stream::stream

```cpp
stream() noexcept = default;                 // (1)
template<class H>
stream(const H& h) noexcept;                 // (2)
template<class T>
stream(const tracked_ptr<T>& p) noexcept;    // (3)
template<class T>
stream(const root_ptr<T>& p) noexcept;       // (4)
template<class T>
stream(unique_ptr<T>&& u) noexcept;          // (5)
template<class S>
stream(S&& s) noexcept(/* see below */);     // (6)
template<class S>
stream(S& s) noexcept;                       // (7)
template<class S>
stream(S&) = delete;                         // (8)
stream(const stream&) noexcept = default;    // (9)
stream(stream&&) noexcept = default;         // (10)
```

Constructs a stream. Every form but (1) and (9–10) takes part only for a type that declares the three families
[reader](../family/reader.md), [writer](../family/writer.md) and [closer](../family/closer.md) and meets their
contracts; not explicit, so such a stream converts wherever an `io::stream` is taken. (3–5) to a `const` object
take part only where the primitives of both halves and `close` are callable on a const object, as for an
[io::reader](../reader/reader.md): every handle's of the library are; a class with a mutable `read`, `write` or
`close` is refused. Every call through a const object is made on it as const, as for an io::reader.

1. An empty value: it holds no stream, `bool(s)` is `false`, and only [operator bool](operator_bool.md) and
   [==](operator_cmp.md) may be called on it: every other operation, [close](close.md), the observers and
   [as_reader, as_writer](as_reader.md) included, throws `std::logic_error`, an async form at the call, before a task
   is made. It converts to an empty `io::reader` or `io::writer`.
2. A handle of the library that is a stream (a [file](../file/README.md), a [pty](../pty/README.md), a
   [serial_port](../serial_port/README.md), a [net::connection](../../net/connection/README.md), a
   [net::sftp::file](../../net/sftp/file/README.md)): its state is bound, the object the copies of the handle
   share, never the handle object, so the handle may go first; a serial port binds the state of the file under it,
   whose read, write and close are the port's own. An empty handle makes an empty value, a port of nothing too.
3. A `tracked_ptr` to a stream of the program's: held by it; a null pointer makes an empty value.
4. A `root_ptr` to one: held, by a `tracked_ptr` of its object; null makes an empty value.
5. A `unique_ptr` from `make_tracked`, given as a temporary: taken over.
6. A temporary of a class of the program's: moved or copied into a managed object of its own, which the value owns.
7. A stream the library keeps for the life of the process: bound with no owner. None of the library's
   process-lifetime streams declares `closer`, so none is a stream today; the form is the family's.
8. An lvalue of any other object — a stream of the program's on a stack or in a field, a `const` one, a
   `unique_ptr` not given as a temporary — does not bind: a program's stream is made with `make_tracked` and passed
   as a `tracked_ptr`, or given as a temporary. A type that lacks one of the three families (an
   [io::buffer](../buffer/README.md), `io::stdout`, a type with the methods and no `families` line) has no
   constructor at all.
9. A copy: the same stream, the three words copied.
10. A move: the same as a copy.

## Parameters

| Parameter | Description |
|---|---|
| `h` | a handle of the library that is a stream |
| `p` | a pointer to a stream of the program's |
| `u` | a `unique_ptr` from `make_tracked`, as a temporary |
| `s` | a stream of the program's as a temporary, or a stream of the library's that lives as long as the process |

## Complexity

Constant: one barrier store for (2–5), one allocation and the copy or move of `s` for (6), none for the rest.

## Exceptions

- (6) What the copy or the move of `s` into its managed object throws; none when that is noexcept, and so the
  constructor is.
- The rest: none.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

struct echo_stream {
    using families = sgcl::families<io::family::reader, io::family::writer, io::family::closer>;

    io::buffer held;

    expected<size_t, io::error> read(span<byte> b) { return held.read(b); }
    expected<size_t, io::error> write(span<const byte> b) { return held.write(b); }
    expected<void, io::error> close() { return {}; }
};

int main() {
    io::stream empty;
    io::stream handle = io::create("stream.bin").value();        // the file's state is kept
    tracked_ptr held = make_tracked<echo_stream>();
    io::stream pointer = held;                                   // held by the tracked_ptr
    io::stream taken = make_tracked<echo_stream>();              // a unique_ptr temporary, taken
    io::stream temporary = echo_stream{};                        // copied into a managed object
    println("{} {} {} {} {}", bool(empty), bool(handle), bool(pointer), bool(taken),
            bool(temporary));
    println("{} {}", std::is_constructible_v<io::stream, echo_stream&>,
            std::is_constructible_v<io::stream, io::buffer>);
    if (auto done = handle.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
false true true true true
false false
```

## See also

- [operator bool](operator_bool.md): whether a value holds a stream
- [reader::reader](../reader/reader.md), [writer::writer](../writer/writer.md): the same forms for one half
- [sgcl::io::stream](README.md)
