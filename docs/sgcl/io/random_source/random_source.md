[sgcl](../../README.md) › [io](../README.md) › [random_source](README.md)

# sgcl::io::random_source::random_source

```cpp
random_source() noexcept = default;                        // (1)
template<class H>
random_source(const H& h) noexcept;                        // (2)
template<class T>
random_source(const tracked_ptr<T>& p) noexcept;           // (3)
template<class T>
random_source(const root_ptr<T>& p) noexcept;              // (4)
template<class T>
random_source(unique_ptr<T>&& u) noexcept;                 // (5)
template<class S>
random_source(S&& s) noexcept(/* see below */);            // (6)
template<class S>
random_source(S& s) noexcept;                              // (7)
template<class S>
random_source(S&) = delete;                                // (8)
random_source(const random_source&) noexcept = default;    // (9)
random_source(random_source&&) noexcept = default;         // (10)
```

Constructs a random source. Every form but (1) and (9–10) takes part only for a type that declares both families
[reader_at](../family/reader_at.md) and [seeker](../family/seeker.md) and meets their contracts; not explicit, so
such a source converts wherever an `io::random_source` is taken. (3–5) to a `const` object take part only where
`read_at`, `seek`, `stream_size` and `async_read_at`, those the class has, are callable on a const object: every
handle's of the library are; a class with a mutable `read_at` or `seek` is refused, a compile error. Every call
through a const object is made on it as const.

1. An empty value: it holds no source, `bool(s)` is `false`, and only [operator bool](operator_bool.md) and
   [==](operator_cmp.md) may be called on it: every other operation, the observer included, throws
   `std::logic_error`, an async form at the call, before a task is made.
2. A handle of the library that is both (an [io::file](../file/README.md), a
   [net::sftp::file](../../net/sftp/file/README.md)): its state is bound, the object the copies of the handle share,
   so the handle may go first. An empty handle makes an empty value.
3. A `tracked_ptr` to a source of the program's: held by it; a null pointer makes an empty value.
4. A `root_ptr` to one: held, by a `tracked_ptr` of its object.
5. A `unique_ptr` from `make_tracked`, given as a temporary: taken over.
6. A temporary of a class of the program's: moved or copied into a managed object of its own, which the value owns.
7. A source the library keeps for the life of the process: bound with no owner. None of the library's
   process-lifetime streams declares the two families; the form is the family's.
8. An lvalue of any other object does not bind: a program's source is made with `make_tracked` and passed as a
   `tracked_ptr`, or given as a temporary. A type that lacks one of the two families (an
   [io::fs_file](../fs_file/README.md), which does not seek; an [io::buffer](../buffer/README.md), which is not
   read at positions; a class with `read_at` and `stream_size` but no `seek`) has no constructor at all.
9. A copy: the same source, the three words copied.
10. A move: the same as a copy.

## Parameters

| Parameter | Description |
|---|---|
| `h` | a handle of the library that is read at positions and seeks |
| `p` | a pointer to a source of the program's |
| `u` | a `unique_ptr` from `make_tracked`, as a temporary |
| `s` | a source of the program's as a temporary, or one of the library's that lives as long as the process |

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

struct memory_source {
    using families = sgcl::families<io::family::reader_at, io::family::seeker>;

    expected<size_t, io::error> read_at(span<byte>, uint64_t) { return 0; }
    expected<uint64_t, io::error> seek(int64_t offset, io::seek_from) { return uint64_t(offset); }
    expected<uint64_t, io::error> stream_size() { return 0; }
};

struct pread_only {  // read_at and stream_size, no seek: not a random source
    using families = sgcl::families<io::family::reader_at>;

    expected<size_t, io::error> read_at(span<byte>, uint64_t) { return 0; }
    expected<uint64_t, io::error> stream_size() { return 0; }
};

int main() {
    io::random_source empty;
    io::random_source file = io::create("source.bin").value();
    tracked_ptr held = make_tracked<memory_source>();
    io::random_source pointer = held;
    io::random_source temporary = memory_source{};
    println("{} {} {} {}", bool(empty), bool(file), bool(pointer), bool(temporary));
    println("{} {}", std::is_constructible_v<io::random_source, memory_source&>,
            std::is_constructible_v<io::random_source, tracked_ptr<pread_only>>);
}
```

Output:

```text
false true true true
false false
```

## See also

- [operator bool](operator_bool.md): whether a value holds a source
- [reader::reader](../reader/reader.md): the same forms for a reader
- [sgcl::io::random_source](README.md)
