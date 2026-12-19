[sgcl](../../README.md) › [encoding](../README.md) › [data_url](README.md)

# sgcl::encoding::data_url::type, bytes, text

```cpp
mime type() const noexcept;                  // (1)
slice<const byte> bytes() const noexcept;    // (2)
string text() const noexcept;                // (3)
```

1. The media type.
2. The bytes; the slice keeps them alive.
3. The bytes as text, for a type of text.

## Parameters

None.

## Return value

The type, the bytes, the text.

## Complexity

1. Constant.
2. Constant.
3. Linear in the bytes.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::data_url url("data:image/png;base64,iVBORw0KGgo=");
    println("{} {} {}", url.type().essence(), url.bytes().size(), encoding::hex::encode(url.bytes()));
}
```

Output:

```text
image/png 8 89504e470d0a1a0a
```

## See also

- [sgcl::encoding::data_url](README.md)
