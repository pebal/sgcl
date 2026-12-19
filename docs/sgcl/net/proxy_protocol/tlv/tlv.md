[sgcl](../../../README.md) › [net](../../README.md) › [proxy_protocol](../README.md) › [tlv](README.md)

# sgcl::net::proxy_protocol::tlv::tlv

```cpp
tlv() noexcept = default;                          // (1)
tlv(uint8_t type, vector<byte> value) noexcept;    // (2)
tlv(uint8_t type, string_view text) noexcept;      // (3)
tlv(uint8_t type, std::nullptr_t) = delete;        // (4)
```

1. Type 0, no bytes.
2. The type and the bytes, taken by value (a vector's move does not copy them).
3. The type and the text's bytes, as they are, copied into the TLV's own value. The text is given as a
   [string_view](../../../core/aliases.md), which every text converts to: a string or a piece of one, a `std::string`,
   a `char*`, a `const char*` or a literal or an array of `char` (`{tlv_type::alpn, "h2"}`) up to its NUL.
4. Deleted: `net::proxy_protocol::tlv(type, nullptr)` does not compile, nor does `net::proxy_protocol::tlv(type, 0)`,
   which would otherwise reach the text's view.

## Parameters

| Parameter | Description |
|---|---|
| `type` | one of [tlv_type](../tlv_type.md), or a type of the balancer's own |
| `value` | the bytes |
| `text` | the text whose bytes are the value |

## Complexity

- (1–2) Constant.
- (3) Linear in the text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>
#include <sgcl/net/proxy_protocol.h>

using namespace sgcl;

int main() {
    net::proxy_protocol::tlv empty;
    net::proxy_protocol::tlv alpn(net::proxy_protocol::tlv_type::alpn, "h2");
    net::proxy_protocol::tlv raw(0xE0, vector<byte>(3));
    println("{} {} {}", empty.value.size(), alpn.value.size(), raw.value.size());
}
```

Output:

```text
0 2 3
```

## See also

- [tlv](README.md)
