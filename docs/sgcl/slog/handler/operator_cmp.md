[sgcl](../../README.md) › [slog](../README.md) › [handler](README.md)

# sgcl::slog::operator== (sgcl::slog::handler)

```cpp
friend bool operator==(const handler& a, const handler& b) noexcept;
```

Checks whether `a` and `b` hold the same handler: the same object. Two handlers made of one `tracked_ptr` are equal,
and a copy of a handler equals it. Two made of one handle of
the library ([memory](../memory/README.md), [os_log_handler](../os_log_handler/README.md),
[syslog](../syslog/README.md), [journald](../journald/README.md)), or of the handle and a copy of it, bind its one
state and are equal. Two made of temporaries of the program's are not: each is copied into an object of its own.
Two empty handlers are equal; an empty one never equals a held one. `!=` is the negation.

## Parameters

| Parameter | Description |
|---|---|
| `a`, `b` | the handlers to compare |

## Return value

`true` when both hold the same object, or both are empty.

## Complexity

Constant.

## Exceptions

None.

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
    sgcl::tracked_ptr kept = make_tracked<counter>();
    slog::handler a = kept;
    slog::handler b = kept;
    slog::handler c = counter();
    slog::handler d = counter();
    println("{} {} {}", a == b, c == d, slog::handler() == slog::handler());

    slog::memory records;
    slog::memory same = records;  // the same state
    println("{}", slog::handler(records) == slog::handler(same));
}
```

Output:

```text
true false true
true
```

## See also

- [operator bool](operator_bool.md)
- [sgcl::slog::handler](README.md)
