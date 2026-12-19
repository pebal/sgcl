[sgcl](../../README.md) › [slog](../README.md) › family

# sgcl::slog::family

```cpp
#include <sgcl/slog/family.h>   // namespace sgcl::slog::family; or <sgcl/slog.h>

namespace sgcl::slog::family {
    struct handler;   // handle(const record&) on a const object; enabled(level) optional
}
```

The family of slog says what takes records: a **handler**, slog's `Handler`. A family is a declaration and a
contract, never a base class ([the families of core](../../core/family/README.md)): its tag is an empty type in
`sgcl::slog::family`, and a class says it belongs to it in one line in its body:

`using families = sgcl::families<slog::family::handler>;`

The tag carries its contract — `handle(const record&)` called on a `const` object, and `enabled(level)` where the
class would rather not be given some levels — and the value's constructors ask for the declaration and the contract
together, [req::declares](../../core/req/declares.md). Membership is nominal: a class with `handle` and no
line is not a handler. A lambda or a function object that takes a `const record&` and returns nothing is a handler by
its shape, through the library's one specialization of `sgcl::family_traits` for it.

The family is dynamic: a [logger](../logger/README.md) keeps its handler past every call and calls it once per
record, a handler of the program's among them, so it holds it as the value [slog::handler](../handler/README.md) —
three words, the object held by its owner, the two operations called through a table of the object's type. The
family has no provider: a handler has one operation, and nothing is derived from it.

## The rules

- **One line declares.** A class of the program lists `slog::family::handler` in its own `using families =
  sgcl::families<…>;`, after its first `public:`, and has `handle(const record&)` callable on a `const` object. The
  line is an alias, not a base: it adds no subobject and costs nothing at run time.
- **A callable is a member by its shape.** A lambda or a function object invocable with a `const record&` and
  returning `void`, without a `handle` of its own, is a handler; one that returns something is not.
- **A type the program cannot change** joins through one specialization of `sgcl::family_traits<T>`: its `families`
  line and a static adapter `handle(T&, const record&)`, which the value's table calls.
- **The value.** A function that keeps a handler takes [slog::handler](../handler/README.md): `const slog::handler&`
  on a thread ([logger](../logger/logger.md)), by value in a field ([options](../options.md)`::handler`). A member
  converts to it at the call — a handle of slog, a `tracked_ptr`, a temporary, a callable — and an lvalue of a plain
  object does not: a handler of the program's is made with `make_tracked` and passed as a `tracked_ptr`.
- **A test** checks membership with `static_assert(req::declares<T, slog::family::handler>)`, and its negation for a
  type outside the family: a class with `handle` and no line, a lambda that returns a value.

## Families

| Family | Header | Description |
|---|---|---|
| [handler](handler.md) | `family.h` | what takes records: `handle(const record&)`, `enabled(level)` optional; a callable `void(const record&)`; the value `slog::handler` |

## What each class declares

| Class | Declares |
|---|---|
| [handler](../handler/README.md) | `handler` |
| [journald](../journald/README.md) | `handler` |
| [memory](../memory/README.md) | `handler` |
| [os_log_handler](../os_log_handler/README.md) | `handler` |
| [syslog](../syslog/README.md) | `handler` |

Of io's families: [rotating_file](../rotating_file/README.md) and [audit_file](../audit_file/README.md) declare
`closer` and `writer` ([the families of io](../../io/family/README.md)).

## See also

- [req::declares](../../core/req/declares.md): the concept that asks for a family
- [the families of core](../../core/family/README.md): the model, `families` and `family_traits`
- [slog::handler](../handler/README.md): the value
- `tests/slog/families.cpp`
