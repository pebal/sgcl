[sgcl](../../README.md) › [txt](../README.md) › [number_parse_error](README.md)

# sgcl::txt::number_parse_error::message

```cpp
string message() const noexcept;
```

The sentence: what is wrong, and at which byte of the text.

## Parameters

None.

## Return value

The sentence.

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
    println(txt::parse_number("abc", txt::locale("en")).error().message());
}
```

Output:

```text
sgcl::txt: digits expected (at byte 0 of the text)
```

## See also

- [sgcl::txt::number_parse_error](README.md)
