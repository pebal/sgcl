[sgcl](../../README.md) › [txt](../README.md) › [number_parse_error](README.md)

# sgcl::txt::number_parse_error::number_parse_error

```cpp
number_parse_error(const string& message, size_t offset) noexcept;
```

Constructs the error from its sentence and the byte of the text it is about.

## Parameters

| Parameter | Description |
|---|---|
| `message` | the sentence |
| `offset` | the byte of the text |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    txt::number_parse_error e(string("digits expected"), 2);
    println("{} {}", e.message(), e.offset());
}
```

Output:

```text
digits expected 2
```

## See also

- [sgcl::txt::number_parse_error](README.md)
