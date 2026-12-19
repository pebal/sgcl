[sgcl](../../../README.md) › [net](../../README.md) › [mqtt](../README.md) › [message](README.md)

# sgcl::net::mqtt::message::message

```cpp
message() = default;                                                                             // (1)
template<class B> requires req::declares<B, sgcl::family::bytes>
message(const string& topic, const B& payload, mqtt::qos q = mqtt::qos::at_most_once,            // (2)
        bool retain = false) noexcept(noexcept(slice<const byte>(payload)));
template<class B, class E> requires req::declares<B, sgcl::family::bytes>
message(const string& topic, const expected<B, E>& payload,                                      // (3)
        mqtt::qos q = mqtt::qos::at_most_once, bool retain = false);
message(const string& topic, span<const byte> payload, mqtt::qos q = mqtt::qos::at_most_once,    // (4)
        bool retain = false) noexcept;
message(const string& topic, string_view payload, mqtt::qos q = mqtt::qos::at_most_once,         // (5)
        bool retain = false) noexcept;
message(const string& topic, std::nullptr_t, mqtt::qos q = mqtt::qos::at_most_once,              // (6)
        bool retain = false) = delete;
```

1. An empty message: no topic, no payload, QoS 0.
2. A message of the topic and the payload of an object of the [bytes](../../../core/family/bytes.md) family — a
   `string`, a `string_slice`, a `vector<byte>`, a `dynamic_array<byte>`, a `slice<const byte>`, a class of the
   program that declares it — kept with its owner. The template takes a class whose `families` line lists the
   family, directly or through one that implies it (a text).
3. An [expected](../../../core/expected/README.md) of such an object, passed whole
   (`message("t", io::read_file(p))`), taken as its value: kept as the object of (2) is, with no `*` at the call;
   without a value, `bad_expected_access<E>` with the error's message.
4. A message of the topic and bytes without an owner, a [span](../../../core/aliases.md): a
   `std::vector<std::byte>`, a `std::array`, a buffer on the stack, a `slice<byte>`.
5. A message of the topic and text without an owner, a [string_view](../../../core/aliases.md): a literal, a `char`
   array (read to its NUL), a `const char*`, a `std::string`, a `std::string_view`.
6. `nullptr`, `0` and `NULL` do not compile: no payload is `""`.

- (2–5) With the QoS and the retain flag; the properties empty. The topic is kept: a string given is shared, not
  copied.

## How it works

(2) keeps the object's `as_slice()`: no copy, the message holding the object the bytes lie in. A piece keeps its
whole owner alive for as long as the message holds it, and a `vector<byte>` is shared, not a snapshot: what the
program writes into it later is what the message sends. A member without an `as_slice()` of its own (an
`array<byte, N>`, whose bytes lie inside it) is copied once, as a span is. (3) is (2) on the value:
`message("t", io::read_file(p))` makes one large allocation, the read, and no copy. (4) and (5) copy the bytes once,
into a byte buffer of their size class: at most about 1.55 times the bytes below 32 752 bytes (1000 bytes take 1024,
1400 take 2048), at most twice from there to 128 KiB (40000 take 64 KiB), the bytes and one 64 KiB granule above (1
MiB takes 1088 KiB). A message's [text](text.md) of a whole string is that string; of anything else it is a copy.

## Parameters

| Parameter | Description |
|---|---|
| `topic` | the topic |
| `payload` | the payload |
| `q` | the QoS |
| `retain` | the retain flag |

## Complexity

- (1) Constant.
- (2–3) Constant for a member with an `as_slice()` of its own, linear in the bytes otherwise.
- (4–5) Linear in the payload.

## Exceptions

- (2) What the object's `as_slice()` throws (its `as_span()` for one without); the library's members throw nothing.
- (3) What (2) throws; `bad_expected_access<E>` with the error's message when `payload` holds no value.
- (1), (4–5) None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/mqtt.h>

using namespace sgcl;

int main() {
    net::mqtt::message m("lights/hall", "on", net::mqtt::qos::at_least_once, true);
    println("{} {} {} {}", m.topic, m.payload.size(), int(m.qos), m.retain);
    vector<byte> reading{byte(0x01), byte(0x2C)};
    net::mqtt::message raw("sensors/hall", reading);  // the vector's buffer, shared
    println("{} {}", raw.payload.size(), int(raw.payload[1]));
}
```

Output:

```text
lights/hall 2 1 true
2 44
```

## See also

- [text](text.md)
- [message](README.md)
