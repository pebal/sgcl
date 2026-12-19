[sgcl](../../README.md) › [encoding](../README.md) › [email](../email/README.md) › [part](README.md)

# sgcl::encoding::email::part::has_header

```cpp
bool has_header(string_view name) const noexcept;                     // (1)
bool has_header(std::same_as<std::nullptr_t> auto) const = delete;    // (2)
```

Whether the part has a field of the name.

2. Deleted: `nullptr` does not compile, which would otherwise reach the key's view: the keys are text, and a null
   pointer is none.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the field's name |

## Return value

`true` or `false`.

## Complexity

Linear in the size of the head.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::email::part p("text/plain", "x");
    println("{} {}", p.has_header("Content-Type"), p.has_header("Content-ID"));
}
```

Output:

```text
true false
```

## See also

- [set_header](set_header.md)
- [part](README.md)
