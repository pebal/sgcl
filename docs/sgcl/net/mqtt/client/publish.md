[sgcl](../../../README.md) › [net](../../README.md) › [mqtt](../README.md) › [client](README.md)

# sgcl::net::mqtt::client::publish, async_publish

```cpp
expected<void, io::error> publish(const string& topic,                                                          // (1)
                                  const req::declares<sgcl::family::bytes> auto& payload,
                                  mqtt::qos q = mqtt::qos::at_most_once, bool retain = false) const;
async::task<expected<void, io::error>> async_publish(const string& topic,                                       // (2)
                                                     const req::declares<sgcl::family::bytes> auto& payload,
                                                     mqtt::qos q = mqtt::qos::at_most_once,
                                                     bool retain = false) const;
template<class B, class E> requires req::declares<B, sgcl::family::bytes>
expected<void, io::error> publish(const string& topic, const expected<B, E>& payload,                           // (3)
                                  mqtt::qos q = mqtt::qos::at_most_once, bool retain = false) const;
template<class B, class E> requires req::declares<B, sgcl::family::bytes>
async::task<expected<void, io::error>> async_publish(const string& topic, const expected<B, E>& payload,        // (4)
                                                     mqtt::qos q = mqtt::qos::at_most_once,
                                                     bool retain = false) const;
expected<void, io::error> publish(const string& topic, span<const byte> payload,                                // (5)
                                  mqtt::qos q = mqtt::qos::at_most_once, bool retain = false) const;
async::task<expected<void, io::error>> async_publish(const string& topic, span<const byte> payload,             // (6)
                                                     mqtt::qos q = mqtt::qos::at_most_once,
                                                     bool retain = false) const;
expected<void, io::error> publish(const string& topic, string_view payload,                                     // (7)
                                  mqtt::qos q = mqtt::qos::at_most_once, bool retain = false) const;
async::task<expected<void, io::error>> async_publish(const string& topic, string_view payload,                  // (8)
                                                     mqtt::qos q = mqtt::qos::at_most_once,
                                                     bool retain = false) const;
expected<void, io::error> publish(const string& topic, std::nullptr_t,                                          // (9)
                                  mqtt::qos q = mqtt::qos::at_most_once,
                                  bool retain = false) const = delete;
async::task<expected<void, io::error>> async_publish(const string& topic, std::nullptr_t,                       // (10)
                                                     mqtt::qos q = mqtt::qos::at_most_once,
                                                     bool retain = false) const = delete;
expected<void, io::error> publish(const message& m) const;                                                      // (11)
async::task<expected<void, io::error>> async_publish(const message& m) const;                                   // (12)
```

A message to a topic (MQTT 5 §3.3): QoS 0 written and gone, QoS 1 waited for until PUBACK, QoS 2 until
PUBCOMP (PUBREC, PUBREL, PUBCOMP). A retained message is kept by the broker for those who subscribe later; an empty
retained message deletes the one kept. Under MQTT 5 a topic sent again goes by its alias when the broker allows
aliases. QoS 1 and 2 publications in flight are at most the broker's receive maximum: one past it waits. The topic
is kept: a string given is shared, not copied. The payload is bytes, in the form they come in:

- (1–2) An object of the [bytes](../../../core/family/bytes.md) family: a `string`, a `string_slice`, a
  `vector<byte>`, a `dynamic_array<byte>`, a `slice<const byte>`, a class of the program that declares it; a
  received message's own payload, passed on with no copy.
- (3–4) An [expected](../../../core/expected/README.md) of such an object, passed whole
  (`publish("t", io::read_file(p))`), taken as its value: read (3) or kept (4) as the object of (1–2) is, with no
  `*` at the call; without a value, `bad_expected_access<E>` with the error's message, at the call.
- (5–6) Bytes without an owner, a [span](../../../core/aliases.md): a `std::vector<std::byte>`, a `std::array`, a
  buffer on the stack, a `slice<byte>`.
- (7–8) Text without an owner, a [string_view](../../../core/aliases.md): a literal, a `char` array (read to its
  NUL), a `const char*`, a `std::string`, a `std::string_view` (an embedded NUL goes with the rest). A text built on
  each call, a document's node, is given as `.as_string()`.
- (9–10) `nullptr`, `0` and `NULL` do not compile: no payload is `""`, which deletes a retained message.
- (11–12) A [message](../message/README.md) with its properties.

## How it works

`publish` (1), (3), (5), (7) makes the PUBLISH of the caller's bytes in the task it waits for, the call holding them
to its end: whatever form the payload comes in, its bytes are read where they lie (a member's `as_span()`, an
`array<byte, N>` and a class with `as_span()` alone included) and copied only into the packet; no message and no
slice are made, nothing goes into managed memory. `async_publish` (2), (4), (6), (8) makes the message at the call,
before its task, so its arguments may be temporaries:

- an object of the family is kept with its owner, no copy. The task holds the message until it ends, and a piece
  keeps its whole owner alive that long: at QoS 0 until the PUBLISH is written, at QoS 1 until PUBACK, at QoS 2
  until PUBCOMP. A `vector<byte>` is shared, not a snapshot: it is read when the packet is made, so a write into it
  before that is sent; a copy of the vector keeps the bytes as they were. A member without an `as_slice()` of its
  own (an `array<byte, N>`) is copied once, as a span is;
- a span or a text is copied once, into a byte buffer of its size class: at most about 1.55 times the bytes below
  32 752 bytes (1000 bytes take 1024, 1400 take 2048), at most twice from there to 128 KiB (40000 take 64 KiB), the
  bytes and one 64 KiB granule above (1 MiB takes 1088 KiB).

A program that publishes large payloads from a thread uses `publish`, and from a task a `string` or a
`vector<byte>`: then nothing is copied but into the packet. (11) and (12) take the message as it is.

## Parameters

| Parameter | Description |
|---|---|
| `topic` | the topic, without a wildcard |
| `payload` | the payload |
| `q` | the [qos](../qos.md) |
| `retain` | whether the broker keeps the message |
| `m` | the message |

## Return value

Nothing; `errc::topic_invalid` for a topic with a wildcard or none; `errc::publish_refused` for a refusal (0x87
not authorized, 0x97 quota exceeded, and without a packet sent: 0x9B a QoS past the broker's maximum, 0x9A retain
not available); `errc::packet_too_large`, nothing sent, past the broker's maximum packet size or for a field past
65535 bytes (the topic, the content type, the response topic, the correlation data, a user property); the session's
end.

## Complexity

One packet for QoS 0, a round trip for QoS 1, two for QoS 2.

## Exceptions

- (1–8), (11–12) `std::logic_error` when the client has no session (default-constructed); (2), (4), (6), (8)
  and (12) throw it at the call, before a task exists.
- (1), (3), (5), (7), (11) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be
  started.
- (1–2) What the object's `as_slice()` throws (its `as_span()` for one without); the library's members throw
  nothing.
- (3–4) What (1–2) throw; `bad_expected_access<E>` with the error's message when `payload` holds no value, at the
  call, before a task exists.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/mqtt.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::mqtt::broker b;
    b.allow_anonymous = true;  // every client: this program's own, on the loopback
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(b.async_serve(l));
    string url = string::concat("mqtt://", l.local_endpoint().to_string());
    net::mqtt::client c = net::mqtt::client::connect(url).value();
    c.publish("config/mode", "eco", net::mqtt::qos::exactly_once, true);
    net::mqtt::client later = net::mqtt::client::connect(url).value();
    later.subscribe("config/#");
    net::mqtt::message m = later.receive().value();
    println("{} {} retained: {}", m.topic, m.text(), m.retain);
    c.disconnect();
    later.disconnect();
    b.close();
    serving.wait();
}
```

Output:

```text
config/mode eco retained: true
```

## See also

- [message](../message/README.md), [subscribe](subscribe.md)
- [client](README.md)
