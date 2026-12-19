[sgcl](../../../README.md) › [net](../../README.md) › [amqp](../README.md) › [field](README.md)

# sgcl::net::amqp::field::as_bytes

```cpp
optional<slice<const byte>> as_bytes() const noexcept;
```

The bytes of a field of bytes or of a string, as a [slice](../../../core/slice/README.md) of the string the field
keeps them in: shared, no copy, valid for as long as the slice lives, whatever becomes of the field.

## Parameters

None.

## Return value

The bytes; none for a value of another type.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/amqp.h>

using namespace sgcl;

int main() {
    auto key = net::amqp::field::bytes("\x01\x02\x03");
    auto bytes = key.as_bytes();
    auto none = net::amqp::field(42).as_bytes();
    println("{} {} {}", bytes->size(), int(bytes->front()), none.has_value());
}
```

Output:

```text
3 1 false
```

## See also

- [bytes](bytes.md)
- [as_string](as_string.md)
- [field](README.md)
