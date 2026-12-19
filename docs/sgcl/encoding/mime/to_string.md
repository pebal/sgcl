[sgcl](../../README.md) › [encoding](../README.md) › [mime](README.md)

# sgcl::encoding::mime::to_string

```cpp
string to_string() const noexcept;
```

The text of the type: `type/subtype` and `; name=value` for each parameter in its order. A value that is a token is
written as it is, one with a character past ASCII as RFC 2231's extended form, `name*=utf-8''%C5%BC`, and any other in
quotes, `"` written `\"` and `\` written `\\`. What [parse](parse.md) reads back as the same type, and, for one
parameter, the text Go's `mime.FormatMediaType` writes.

## Parameters

None.

## Return value

The text; empty for the empty type.

## Complexity

Linear in the size of the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::mime type("text/plain");
    println(type.with_param("charset", "utf-8").to_string());
    println(type.with_param("name", "a b.txt").to_string());
    println(type.with_param("name", "żółw.txt").to_string());
}
```

Output:

```text
text/plain; charset=utf-8
text/plain; name="a b.txt"
text/plain; name*=utf-8''%C5%BC%C3%B3%C5%82w.txt
```

## See also

- [parse](parse.md)
- [sgcl::encoding::mime](README.md)
