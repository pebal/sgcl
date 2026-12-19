[sgcl](../../README.md) › [encoding](../README.md) › [cbor](README.md)

# sgcl::encoding::cbor::is_bytes

```cpp
bool is_bytes() const noexcept;
```

Whether the value has bytes [as_bytes](as_bytes.md) gives: a byte string, or a MessagePack
[extension](extension.md), whose data are bytes. A value of the kind `bytes` alone is
`type() == cbor::kind::bytes`, or `value_kind() == encoding::value_kind::bytes`.

## Parameters

None.

## Return value

`true` when it is a byte string or an extension.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::cbor c = encoding::cbor::array({encoding::cbor::bytes(vector<byte>(1)), "x",
                                              encoding::cbor::extension(1, vector<byte>(1))});
    for (auto& v : c.elements()) {
        println("{} {} {}", v.to_string(), v.is_bytes(), v.type() == encoding::cbor::kind::bytes);
    }
}
```

Output:

```text
h'00' true true
"x" false false
extension(1, h'00') true false
```

## See also

- [as_bytes](as_bytes.md): the bytes
- [type](type.md): the kind
- [sgcl::encoding::cbor](README.md)
