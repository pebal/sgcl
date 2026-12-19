[sgcl](../../README.md) › [crypto](../README.md) › [secret_text](README.md)

# sgcl::crypto::format_value (sgcl::crypto::secret_text)

```cpp
void format_value(txt::format_sink& out, const secret_text& secret,
                  const txt::format_spec& spec) noexcept;
```

Writes `[REDACTED]` for [txt::format](../../txt/format.md) and everything built on it — `println`, `print`, a log's
attribute under any key ([slog::options](../../slog/options.md)), a mapper's text — which find it beside the class:
whatever the field says, a width, a fill, an alignment, a type or a precision, the text is those ten characters,
nothing of the secret is read, and nothing is allocated. `secret_bytes` and `secret<N>` are written the same. A
program that means to write the text passes [as_string_view](as_string_view.md) itself.

## Parameters

| Parameter | Description |
|---|---|
| `out` | where the text is written |
| `secret` | the secret, not read |
| `spec` | the specification of the field, not read |

## Return value

None.

## Complexity

Constant: ten bytes written.

## Exceptions

None.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::secret_text password = "hunter2";
    println("{} [{:>14}] [{:x}]", password, password, password);
    println("{}", password.as_string_view());  // written on purpose, by name
}
```

Output:

```text
[REDACTED] [[REDACTED]] [[REDACTED]]
hunter2
```

## See also

- [as_string_view](as_string_view.md): the text, where a program means to write it
- [txt::format](../../txt/format.md): the patterns and the fields
- [sgcl::crypto::secret_text](README.md)
