[sgcl](../../README.md) › [encoding](../README.md) › [email](README.md)

# sgcl::encoding::email::has_header

```cpp
bool has_header(string_view name) const noexcept;                     // (1)
bool has_header(std::same_as<std::nullptr_t> auto) const = delete;    // (2)
```

Whether the message has a field of the name, its case aside.

2. Deleted: `nullptr` does not compile, which would otherwise reach the key's view: the keys are text, and a null
   pointer is none.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the field's name |

## Return value

`true` or `false`.

## Complexity

Linear in the number of fields.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto m = encoding::email::parse("X-Empty:\r\n\r\n").value();
    println("{} {}", m.has_header("x-empty"), m.has_header("Subject"));
}
```

Output:

```text
true false
```

## See also

- [header](header.md)
- [email](README.md)
