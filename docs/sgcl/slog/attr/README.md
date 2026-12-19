[sgcl](../../README.md) › [slog](../README.md)

# sgcl::slog::attr

```cpp
#include <sgcl/slog/record.h>   // or <sgcl/slog.h>

namespace sgcl::slog {
    class attr;
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::slog::attr` is an attribute of a [record](../record/README.md) as a handler reads it, slog's `Attr`: its key and its
[value](../value/README.md). The range of a record and of a group's value ([value::as_group](../value/as_group.md)) gives them
by value. A program makes one for a hook of [options](../options.md)`::replace_attr`, which gives it back in place of the
attribute it was shown.

## Rules

- An attribute of a record is a view of the record's, valid while the record is: in the record a handler is given,
  while `handle` runs; in a [clone](../record/clone.md), while the clone is.
- An attribute the program makes ([(constructor)](attr.md)) owns a copy of its key and value.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](attr.md) | an attribute of the program's, for a replace_attr hook |

#### Observers

| Function | Description |
|---|---|
| [key](key.md) | the key |
| [value](value.md) | the value |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/slog.h>

using namespace sgcl;

int main() {
    slog::memory kept;
    slog::logger(kept).info("m", "port", 8080, slog::group("tls", "on", true));
    for (auto a : kept.records()[0]) {
        println("{} -> {}", a.key(), a.value().json());
    }
}
```

Output:

```text
port -> 8080
tls -> {"on":true}
```

## See also

- [record](../record/README.md), [value](../value/README.md)
- [attr_path](../attr_path/README.md), [options](../options.md): the hook that sees attributes
- [sgcl::slog](../README.md)
