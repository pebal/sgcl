[sgcl](../../../README.md) › [net](../../README.md) › [amqp](../README.md) › [field](README.md)

# sgcl::net::amqp::field::bytes

```cpp
static field bytes(const req::declares<sgcl::family::bytes> auto& v) noexcept(noexcept(slice<const byte>(v)));    // (1)
template<class B, class E> requires req::declares<B, sgcl::family::bytes>
static field bytes(const expected<B, E>& v);                                                                      // (2)
static field bytes(span<const byte> v) noexcept;                                                                  // (3)
static field bytes(string_view v) noexcept;                                                                       // (4)
static field bytes(std::nullptr_t) = delete;                                                                      // (5)
```

Bytes ('x', RabbitMQ's byte array): binary data, not text.

1. The bytes of an object of the [bytes](../../../core/family/bytes.md) family: a `string`, a `string_slice`, a
   `vector<byte>`, a `dynamic_array<byte>`, a `slice<const byte>`, a class of the program that declares it.
2. An [expected](../../../core/expected/README.md) of such an object, passed whole (`bytes(io::read_file(p))`),
   taken as its value: as the object of (1) is, with no `*` at the call; without a value, `bad_expected_access<E>`
   with the error's message.
3. Bytes without an owner, a [span](../../../core/aliases.md): a `std::vector<std::byte>`, a `std::array`, a
   buffer on the stack, a `slice<byte>`.
4. Text without an owner, a [string_view](../../../core/aliases.md): a literal, a `char` array (read to its NUL),
   a `const char*`, a `std::string`, a `std::string_view`.
5. `nullptr`, `0` and `NULL` do not compile: no bytes are `""`.

## How it works

A field keeps its bytes in a string of its own, as a string field keeps its text: the values of a table are small.
The whole of a `string` given to (1) or (2) is that string, shared, no copy; anything else, a piece, a vector's
bytes, a span or a text, is copied once into a new string. [as_bytes](as_bytes.md) and [as_string](as_string.md)
give that string back, without a copy.

## Parameters

| Parameter | Description |
|---|---|
| `v` | the bytes |

## Return value

The field.

## Complexity

Constant for a whole string, linear in the bytes otherwise.

## Exceptions

- (1) What the object's `as_slice()` throws (its `as_span()` for one without); the library's members throw nothing.
- (2) What (1) throws; `bad_expected_access<E>` with the error's message when `v` holds no value.
- (3–4) None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/amqp.h>

using namespace sgcl;

int main() {
    vector<byte> raw{byte(1), byte(2), byte(3)};
    auto key = net::amqp::field::bytes(raw);
    println("{} {}", key.as_bytes()->size(), key.type() == net::amqp::field::kind::bytes);
}
```

Output:

```text
3 true
```

## See also

- [as_bytes](as_bytes.md)
- [as_string](as_string.md)
- [field](README.md)
