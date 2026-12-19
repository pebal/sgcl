[sgcl](../../README.md) › [txt](../README.md) › [number_parse_error](README.md)

# sgcl::txt::number_parse_error::offset

```cpp
size_t offset() const noexcept;
```

The byte of the text where the reading stopped.

## Parameters

None.

## Return value

The byte.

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
    println(txt::parse_number("1,5 kg", txt::locale("pl")).error().offset());
}
```

Output:

```text
3
```

## See also

- [sgcl::txt::number_parse_error](README.md)
