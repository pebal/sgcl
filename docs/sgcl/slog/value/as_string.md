[sgcl](../../README.md) › [slog](../README.md) › [value](README.md)

# sgcl::slog::value::as_string

```cpp
string as_string() const;
```

Returns the text of a value of kind `string`, whatever made it: a literal, a `string`, the message of an error of the library's ([family::error](../../core/family/error.md)) or of an `error_code`, an exception's text, or the text of a type that writes itself (`write_text`, `format_value`, `to_text`, `to_string`), written now; for an `encoding::json` given as the value, its compact text, made now, with the logger's [options](../options.md)`::redact` looking at its member names in a record a logging call hands out (`[REDACTED]` under one on the list). A value of another kind is a mistake of the program: a `logic_error`, where Go panics.

## Parameters

None.

## Return value

The text, a new [string](../../core/string/README.md).

## Complexity

Linear in the length of the text; for a document, linear in its size, with a copy of it when a member's name is on
the list.

## Exceptions

`logic_error` when [type](type.md) is not `string`: `sgcl::slog::value::as_string: a value of another kind`.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/slog.h>

using namespace sgcl;

int main() {
    slog::memory kept;
    auto peer = net::endpoint(net::ip_address::v4(10, 0, 0, 2), 443);
    slog::logger(kept).info("m", "name", "ala", "peer", peer);
    for (auto a : kept.records()[0]) {
        println("{} {}", a.key(), a.value().as_string());
    }
}
```

Output:

```text
name ala
peer 10.0.0.2:443
```

## See also

- [text](text.md)
- [kind](../value-kind.md): `string`
- [sgcl::slog::value](README.md)
