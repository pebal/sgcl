[sgcl](../../../README.md) › [net](../../README.md) › [amqp](../README.md) › [channel](README.md)

# sgcl::net::amqp::channel::publish, async_publish

```cpp
expected<void, io::error> publish(const string& exchange, const string& routing_key,                         // (1)
                                  const req::declares<sgcl::family::bytes> auto& body,
                                  const properties& p = {}, const publish_options& o = {}) const;
async::task<expected<void, io::error>> async_publish(const string& exchange,                                 // (2)
                                                     const string& routing_key,
                                                     const req::declares<sgcl::family::bytes> auto& body,
                                                     const properties& p = {},
                                                     const publish_options& o = {}) const;
template<class B, class E> requires req::declares<B, sgcl::family::bytes>
expected<void, io::error> publish(const string& exchange, const string& routing_key,                         // (3)
                                  const expected<B, E>& body, const properties& p = {},
                                  const publish_options& o = {}) const;
template<class B, class E> requires req::declares<B, sgcl::family::bytes>
async::task<expected<void, io::error>> async_publish(const string& exchange,                                 // (4)
                                                     const string& routing_key,
                                                     const expected<B, E>& body,
                                                     const properties& p = {},
                                                     const publish_options& o = {}) const;
expected<void, io::error> publish(const string& exchange, const string& routing_key,                         // (5)
                                  span<const byte> body, const properties& p = {},
                                  const publish_options& o = {}) const;
async::task<expected<void, io::error>> async_publish(const string& exchange,                                 // (6)
                                                     const string& routing_key,
                                                     span<const byte> body,
                                                     const properties& p = {},
                                                     const publish_options& o = {}) const;
expected<void, io::error> publish(const string& exchange, const string& routing_key,                         // (7)
                                  string_view body, const properties& p = {},
                                  const publish_options& o = {}) const;
async::task<expected<void, io::error>> async_publish(const string& exchange,                                 // (8)
                                                     const string& routing_key, string_view body,
                                                     const properties& p = {},
                                                     const publish_options& o = {}) const;
expected<void, io::error> publish(const string& exchange, const string& routing_key, std::nullptr_t,         // (9)
                                  const properties& p = {},
                                  const publish_options& o = {}) const = delete;
async::task<expected<void, io::error>> async_publish(const string& exchange,                                 // (10)
                                                     const string& routing_key, std::nullptr_t,
                                                     const properties& p = {},
                                                     const publish_options& o = {}) const = delete;
```

basic.publish: the message to the exchange with the routing key; "" is the default exchange, whose routing key is
a queue's name. The [properties](../properties.md) go beside the body. Without confirms the message is handed to
the connection's writer and the call returns (written with the ones beside it in one write); with
[confirm](confirm.md), the call waits for the broker's acknowledgement. A mandatory message no queue takes comes back
to [receive_returned](receive_returned.md). `publish` waits on the calling thread; a task awaits `async_publish`.
The body is bytes, in the form they come in:

- (1–2) An object of the [bytes](../../../core/family/bytes.md) family: a `string`, a `string_slice`, a
  `vector<byte>`, a `dynamic_array<byte>`, a `slice<const byte>`, a class of the program that declares it; a
  delivery's own body, passed on with no copy.
- (3–4) An [expected](../../../core/expected/README.md) of such an object, passed whole
  (`publish("", "q", io::read_file(p))`), taken as its value: read (3) or kept (4) as the object of (1–2) is, with
  no `*` at the call; without a value, `bad_expected_access<E>` with the error's message, at the call.
- (5–6) Bytes without an owner, a [span](../../../core/aliases.md): a `std::vector<std::byte>`, a `std::array`, a
  buffer on the stack, a `slice<byte>`.
- (7–8) Text without an owner, a [string_view](../../../core/aliases.md): a literal, a `char` array (read to its
  NUL), a `const char*`, a `std::string`, a `std::string_view` (an embedded NUL goes with the rest). A text built on
  each call, a document's node, is given as `.as_string()`.
- (9–10) `nullptr`, `0` and `NULL` do not compile: no body is `""`.

## How it works

`publish` (1), (3), (5), (7) makes the frames of the caller's bytes during the call, which holds them: whatever form
the body comes in, its bytes are read where they lie (a member's `as_span()`, an `array<byte, N>` and a class with
`as_span()` alone included) and copied only into the frames; no slice is made, nothing goes into managed memory.
`async_publish` (2), (4), (6), (8) keeps the body at the call, before its task, so its arguments may be temporaries:

- an object of the family is kept with its owner, no copy. The task holds the body until it ends, and a piece keeps
  its whole owner alive that long: until the frames are in the channel's outbox (written at once when nothing else is
  being written) and, with [confirm](confirm.md) on, until the broker's ack or nack. A `vector<byte>` is shared, not a
  snapshot: it is read when the frames are made, so a write into it before that is sent; a copy of the vector keeps
  the bytes as they were. A member without an `as_slice()` of its own (an `array<byte, N>`) is copied once, as a span
  is;
- a span or a text is copied once, into a byte buffer of its size class: at most about 1.55 times the bytes below
  32 752 bytes (1000 bytes take 1024, 1400 take 2048), at most twice from there to 128 KiB (40000 take 64 KiB), the
  bytes and one 64 KiB granule above (1 MiB takes 1088 KiB).

A program that publishes large bodies from a thread uses `publish`, and from a task a `string` or a `vector<byte>`:
then nothing is copied but into the frames.

## Parameters

| Parameter | Description |
|---|---|
| `exchange` | the exchange; "" the default |
| `routing_key` | the key the exchange routes by |
| `body` | the message's bytes |
| `p` | the properties |
| `o` | mandatory |

## Return value

Nothing; with confirms `errc::nacked` for a message the broker refused, its path the routing key, and `ETIMEDOUT`
when its ack has not come within the client's [timeout](../client-options.md) after the write (the channel goes on);
the channel's end
(a publication to an exchange that is not there closes the channel: the next call has the error);
`errc::syntax_error` for an exchange, a key, a property or a header's name past 255 bytes, `errc::frame_error` for
properties (a headers table) that would pass the connection's `frame_max` in their frame; both refused before
anything is sent. A body up to the client's [max_body](../client-options.md) (128 MiB by default) goes in as many
frames as it needs; one past it is `errc::content_too_large` ("a body past options::max_body"), refused before
anything is written, and the channel goes on: what a client publishes, a client of the same options reads back. The
check is one comparison a publication.

## Complexity

Linear in the body.

## Exceptions

- (1–8) `std::logic_error` when the handle is empty (default-constructed); (2), (4), (6) and (8) throw it at the
  call, before a task is made.
- (1), (3), (5), (7) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (1–2) What the object's `as_slice()` throws (its `as_span()` for one without); the library's members throw
  nothing.
- (3–4) What (1–2) throw; `bad_expected_access<E>` with the error's message when `body` holds no value, at the
  call, before a task is made.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/amqp.h>

using namespace sgcl;

int main() {
    net::amqp::client c = net::amqp::client::connect("amqp://guest:guest@localhost:5672/").value();
    net::amqp::channel ch = c.open_channel().value();
    ch.declare_queue("mail").value();
    net::amqp::properties p;
    p.content_type = "application/json";
    p.headers = {{"attempt", net::amqp::field(1)}};
    ch.publish("", "mail", "{\"to\":\"alice\"}", p).value();
    auto d = ch.get("mail", true).value();
    auto attempt = net::amqp::find(d->properties.headers, "attempt")->as_int();
    println("{} {} {}", d->properties.content_type, *attempt, d->text());
}
```

Output:

```text
application/json 1 {"to":"alice"}
```

## See also

- [properties](../properties.md)
- [confirm](confirm.md)
- [consume](consume.md)
- [channel](README.md)
