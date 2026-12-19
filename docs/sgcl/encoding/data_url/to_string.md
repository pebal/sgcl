[sgcl](../../README.md) › [encoding](../README.md) › [data_url](README.md)

# sgcl::encoding::data_url::to_string

```cpp
string to_string() const noexcept;
```

The URL: `data:`, the type without white space (a value of a parameter that is not a token percent-encoded),
`;base64,` and the bytes in base64. What [parse](parse.md) reads back as the same type and bytes.

## Parameters

None.

## Return value

The URL.

## Complexity

Linear in the bytes.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::data_url url(encoding::mime("text/csv").with_param("header", "present"), "a,b\n1,2\n");
    println(url.to_string());
}
```

Output:

```text
data:text/csv;header=present;base64,YSxiCjEsMgo=
```

## See also

- [parse](parse.md)
- [sgcl::encoding::data_url](README.md)
