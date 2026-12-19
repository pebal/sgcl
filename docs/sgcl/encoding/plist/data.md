[sgcl](../../README.md) › [encoding](../README.md) › [plist](README.md)

# sgcl::encoding::plist::data, uid

```cpp
static plist data(span<const byte> bytes) noexcept;    // (1)
static plist uid(uint64_t v) noexcept;                 // (2)
```

1. Data, a copy of the bytes: `<data>` in base64 in the XML form.
2. A UID, NSKeyedArchiver's reference to an object: a value of the binary form, which the XML form writes as a dictionary of `CF$UID`.

## Parameters

| Parameter | Description |
|---|---|
| `bytes` | the bytes |
| `v` | the UID |

## Return value

The value.

## Complexity

(1) Linear in the bytes; (2) constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto d = encoding::plist::data(encoding::hex::decode("cafe").value());
    println(encoding::hex::encode(*d.as_data()));
    println(encoding::plist::uid(7).as_uid().value());
}
```

Output:

```text
cafe
7
```

## See also

- [as_string, as_data, as_uid](as_string.md)
- [sgcl::encoding::plist](README.md)
