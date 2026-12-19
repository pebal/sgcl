[sgcl](../../README.md) › [slog](../README.md) › [family](README.md)

# sgcl::slog::family::handler

```cpp
#include <sgcl/slog/family.h>   // or <sgcl/slog.h>

namespace sgcl::slog::family {
    struct handler;  // handle(const record&) on a const object; enabled(level) -> bool optional;
                     // a callable void(const record&) through family_traits
}
```

The family of what takes records: whatever has `handle(const record&)`, called on a `const` object from every thread
that logs, and declares the family in one line. It is Go's `slog.Handler`, asked of the class by the compiler
instead of implemented, with one method where Go has four: the [record](../record/README.md) says it all, the
logger's attributes arriving inside it as a tree. Its members are the handlers of the library —
[memory](../memory/README.md), [os_log_handler](../os_log_handler/README.md), [syslog](../syslog/README.md),
[journald](../journald/README.md) — the value [slog::handler](../handler/README.md), every class of the program that
declares it, and a callable of the same shape, which the library declares for it. The family is dynamic: every
operation is called per buffer, record or message, never per element, and a member may be the program's or kept past
the call by code that does not know its type.

## Contract

What the value's table calls. The contract asks for no `noexcept`: what a handler of the program throws reaches the
call that logged.

| Member | Signature | Meaning | Condition | Complexity |
|---|---|---|---|---|
| `handle(r)` | `void handle(const record& r) const`; any result | the record taken: written, kept as a [clone](../record/clone.md), counted; the record valid for the call only | required: a method on the `const` object, or the adapter of a `family_traits` specialization | the handler's |
| `enabled(l)` | `bool enabled(slog::level l) const`; anything convertible | whether the handler wants records of the level, asked before a record is made | optional: without one, every level | the handler's, expected constant |

## Implications

`handler` implies nothing and is implied by nothing: a handler is not a [writer](../../io/family/writer.md) of io,
which takes the lines a logger makes without one.

## Provider

None. A handler has one operation, and nothing is derived from it.

## Value

[slog::handler](../handler/README.md): made from a handle of slog (its state bound), a `tracked_ptr` or a
`root_ptr`, a `unique_ptr` from `make_tracked` given as a temporary, a temporary or a callable (copied into a
managed object of its own), a type through `family_traits`; never from an lvalue of a plain object. It is itself a
member of the family, so a handler of handlers takes it.

A lambda or a function object that takes a `const record&` and returns `void` is a member through the library's
specialization of `sgcl::family_traits`, every level enabled. A class with a `handle` of its own is never taken for
a callable, and a callable that returns a value is not a handler.

## The form of a function

- A function over any handler takes the value: `const slog::handler&` on a thread ([logger](../logger/logger.md)),
  `slog::handler` by value in a field ([options](../options.md)`::handler`) or a task. Each record costs one indirect
  call through the table, about 2 ns.
- A test checks membership with `static_assert(req::declares<T, slog::family::handler>)`, and its negation for a type
  outside the family: a class with `handle` and no line, a lambda that returns a value, an `io::writer`.

## A class of the program

A class joins by the line, `using families = sgcl::families<slog::family::handler>;`, and
`void handle(const slog::record&) const`, `enabled` beside it where it filters levels. It is made with
`make_tracked` and passed as a `tracked_ptr`, or given as a temporary. A type the program cannot change joins
through one specialization of `sgcl::family_traits<T>`, with the adapter `handle(T&, const slog::record&)`.

## Satisfied by

- [memory](../memory/README.md), [os_log_handler](../os_log_handler/README.md), [syslog](../syslog/README.md),
  [journald](../journald/README.md), [handler](../handler/README.md);
- a class with the line and `handle` on a `const` object; a callable `void(const record&)`.

Not by a class with `handle` and no line, nor by one whose `handle` is not `const`, nor by a callable that returns a
value, nor by an [io::writer](../../io/writer/README.md).

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

// A handler of the program's: the line and handle; enabled optional
struct printer {
    using families = sgcl::families<slog::family::handler>;

    void handle(const slog::record& r) const {
        println("printed: {}", r.message());
    }

    bool enabled(slog::level l) const {
        return l >= slog::level::info;
    }
};

// The same method, no line: not a handler
struct look_alike {
    void handle(const slog::record&) const {
    }
};

int main() {
    slog::logger(printer()).info("by a temporary of the program's");
    slog::logger([](const slog::record& r) { println("seen: {}", r.message()); }).info("by a lambda");

    auto counting = [](const slog::record&) { return 1; };
    println("{} {} {}", req::declares<printer, slog::family::handler>,
            req::declares<look_alike, slog::family::handler>,
            req::declares<decltype(counting), slog::family::handler>);
    println("{} {}", req::declares<slog::memory, slog::family::handler>,
            req::declares<io::writer, slog::family::handler>);
}
```

Output:

```text
printed: by a temporary of the program's
seen: by a lambda
true false false
true false
```

## See also

- [The families of slog](README.md)
- [slog::handler](../handler/README.md): any handler held as a value
- [record](../record/README.md): what a handler is given
- [memory](../memory/README.md): a handler that keeps the records
- [req::declares](../../core/req/declares.md)
