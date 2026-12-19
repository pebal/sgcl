[sgcl](../../README.md) › [slog](../README.md) › [handler](README.md)

# sgcl::slog::handler::handler

```cpp
handler() noexcept = default;                  // (1)
template<class H>
handler(const H& h) noexcept;                  // (2)
template<class T>
handler(const tracked_ptr<T>& p) noexcept;     // (3)
template<class T>
handler(const root_ptr<T>& p) noexcept;        // (4)
template<class T>
handler(sgcl::unique_ptr<T>&& u) noexcept;     // (5)
template<class R>
handler(R&& r) noexcept(/* see below */);      // (6)
template<class R>
handler(R&) = delete;                          // (7)
handler(const handler&) noexcept = default;    // (8)
handler(handler&&) noexcept = default;         // (9)
```

Constructs a handler. Every form but (1), (8) and (9) takes part only for a type that declares
[family::handler](../family/handler.md) and meets its contract: a class with the line and `handle(const record&)` on
a `const` object, a callable `void(const record&)`, a type with a `sgcl::family_traits` specialization. Not explicit:
such a handler converts wherever one is taken.

1. An empty handler: `bool(h)` is `false`, and only [operator bool](operator_bool.md) and [==](operator_cmp.md) may
   be called on it: its [handle](handle.md) and [enabled](enabled.md) throw `std::logic_error`. A logger is never
   made from one: [options](../options.md)`::handler` empty means lines on `out`.
2. A handle of the library that is a handler ([memory](../memory/README.md),
   [os_log_handler](../os_log_handler/README.md), [syslog](../syslog/README.md), [journald](../journald/README.md)),
   however given: its state is bound, never the handle object, so every handler made of the handle or of its copies
   is the same object, and the handle may go first.
3. A `tracked_ptr` to a handler of the program's: held by it; a null one makes an empty handler.
4. A `root_ptr` to one: held, by a `tracked_ptr` of its object; null makes an empty handler.
5. A `unique_ptr` from `make_tracked`, given as a temporary: taken over.
6. A temporary of a class of the program's, or a callable (a lambda that takes a `const record&`): moved or copied
   into a managed object of its own, which the handler owns.
7. An lvalue of any other object — a handler or a lambda of the program's on a stack or in a field, a `const` one, a
   `unique_ptr` not given as a temporary — does not bind: a handler of the program's is made with `make_tracked` and
   passed as a `tracked_ptr`, or given as a temporary. A raw pointer, and a type with `handle` and no `families`
   line, have no constructor at all.
8. A copy: the same handler, the three words copied.
9. A move: the same as a copy.

## Parameters

| Parameter | Description |
|---|---|
| `h` | a handle of the library that is a handler |
| `p` | a pointer to a handler of the program's |
| `u` | a `unique_ptr` from `make_tracked`, as a temporary |
| `r` | a handler of the program's or a callable, as a temporary |

## Complexity

Constant: one barrier store for (2–5), one allocation and the copy or move of `r` for (6), none for the rest.

## Exceptions

- (6) What the copy or the move of `r` into its managed object throws; none when that is noexcept, and so the
  constructor is.
- The rest: none.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

struct counter {
    using families = sgcl::families<slog::family::handler>;

    mutable int seen = 0;

    void handle(const slog::record&) const {
        ++seen;
    }
};

int main() {
    slog::handler empty;
    sgcl::tracked_ptr kept = make_tracked<counter>();
    slog::handler by_pointer = kept;
    slog::logger(by_pointer).info("one");
    slog::logger(by_pointer).info("two");

    int calls = 0;
    slog::handler by_lambda = [&calls](const slog::record&) { ++calls; };
    slog::logger(by_lambda).info("three");

    slog::memory records;
    slog::handler of_a_handle = records;  // the handle's state: the handle may go first
    slog::logger(of_a_handle).info("four");
    println("{} {} {} {}", bool(empty), kept->seen, calls, records.size());
}
```

Output:

```text
false 2 1 1
```

## See also

- [operator bool](operator_bool.md), [operator==](operator_cmp.md)
- [family::handler](../family/handler.md): what a handler is
- [io::reader::reader](../../io/reader/reader.md): the same rules for a reader
- [sgcl::slog::handler](README.md)
