[sgcl](../../../README.md) › [net](../../README.md) › [nats](../README.md) › [client](README.md)

# sgcl::net::nats::client::publish, async_publish

```cpp
expected<void, io::error> publish(const string& subject,                                                            // (1)
                                  const req::declares<sgcl::family::bytes> auto& data) const;
async::task<expected<void, io::error>> async_publish(const string& subject,                                         // (2)
                                                     const req::declares<sgcl::family::bytes> auto& data) const;
template<class B, class E> requires req::declares<B, sgcl::family::bytes>
expected<void, io::error> publish(const string& subject, const expected<B, E>& data) const;                         // (3)
template<class B, class E> requires req::declares<B, sgcl::family::bytes>
async::task<expected<void, io::error>> async_publish(const string& subject,                                         // (4)
                                                     const expected<B, E>& data) const;
expected<void, io::error> publish(const string& subject, span<const byte> data) const;                              // (5)
async::task<expected<void, io::error>> async_publish(const string& subject,                                         // (6)
                                                     span<const byte> data) const;
expected<void, io::error> publish(const string& subject, string_view data) const;                                   // (7)
async::task<expected<void, io::error>> async_publish(const string& subject, string_view data) const;                // (8)
expected<void, io::error> publish(const string& subject, std::nullptr_t) const = delete;                            // (9)
async::task<expected<void, io::error>> async_publish(const string& subject,                                         // (10)
                                                     std::nullptr_t) const = delete;
expected<void, io::error> publish(const message& m) const;                                                          // (11)
async::task<expected<void, io::error>> async_publish(const message& m) const;                                       // (12)
```

PUB, or HPUB with headers: the data to the subject, for every subscription that matches it. Buffered and written
with the publications beside it; the call does not wait for the server (NATS's core is at most once):
[flush](flush.md) waits until the server read it. The data is bytes, in the form they come in:

- (1–2) An object of the [bytes](../../../core/family/bytes.md) family: a `string`, a `string_slice`, a
  `vector<byte>`, a `dynamic_array<byte>`, a `slice<const byte>`, a class of the program that declares it.
- (3–4) An [expected](../../../core/expected/README.md) of such an object, passed whole
  (`publish("s", io::read_file(p))`), taken as its value: read (3) or kept (4) as the object of (1–2) is, with no
  `*` at the call; without a value, `bad_expected_access<E>` with the error's message, at the call.
- (5–6) Bytes without an owner, a [span](../../../core/aliases.md): a `std::vector<std::byte>`, a `std::array`, a
  buffer on the stack, a `slice<byte>`.
- (7–8) Text without an owner, a [string_view](../../../core/aliases.md): a literal, a `char` array (read to its
  NUL), a `const char*`, a `std::string`, a `std::string_view` (an embedded NUL goes with the rest). A text built on
  each call, a document's node, is given as `.as_string()`.
- (9–10) `nullptr`, `0` and `NULL` do not compile: no data is `""`.
- (11–12) A whole [message](../message/README.md): its reply subject and its headers.

## How it works

`publish` (1), (3), (5), (7) makes the PUB of the caller's bytes during the call, which holds them: whatever form
the data comes in, its bytes are read where they lie (a member's `as_span()`, an `array<byte, N>` and a class with
`as_span()` alone included) and copied only into the PUB; no message and no slice are made, nothing goes into
managed memory. `async_publish` (2), (4), (6), (8) makes the message at the call, before its task, so its arguments
may be temporaries:

- an object of the family is kept with its owner, no copy. The task holds the message until it ends, and a piece keeps
  its whole owner alive that long: until the PUB is in the client's outbox (written at once when nothing else is being
  written, as `respond`'s is) and, when the outbox is past its limit, until its writer has made room. A `vector<byte>`
  is shared, not a snapshot: it is read when the PUB is made, so a write into it before that is sent; a copy of the
  vector keeps the bytes as they were. A member without an `as_slice()` of its own (an `array<byte, N>`) is copied
  once, as a span is;
- a span or a text is copied once, into a byte buffer of its size class: at most about 1.55 times the bytes below
  32 752 bytes (1000 bytes take 1024, 1400 take 2048), at most twice from there to 128 KiB (40000 take 64 KiB), the
  bytes and one 64 KiB granule above (1 MiB takes 1088 KiB).

A program that publishes the same large data many times does it from a thread with `publish`, or from a task with
a `string` or a `vector<byte>`: then nothing is copied but into the PUB. (11) and (12) take the message as it is.

## Parameters

| Parameter | Description |
|---|---|
| `subject` | the subject; no wildcard |
| `data` | the bytes |
| `m` | the message |

## Return value

Nothing; `errc::invalid_subject` for a subject with a wildcard or white space; `errc::max_payload` past the
server's limit, which covers the header block and the data together (HPUB's total) and is checked before the PUB
is made; `errc::malformed` for a header with CR, LF or a ':' in its name; `errc::server_error` for headers to a server
that takes none; the connection's end.

## Complexity

Linear in the data.

## Exceptions

- (1–8), (11–12) `std::logic_error` when the handle is empty (default-constructed); (2), (4), (6), (8) and (12)
  throw it at the call, before a task is made.
- (1), (3), (5), (7), (11) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be
  started.
- (1–2) What the object's `as_slice()` throws (its `as_span()` for one without); the library's members throw
  nothing.
- (3–4) What (1–2) throw; `bad_expected_access<E>` with the error's message when `data` holds no value, at the
  call, before a task is made.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/nats.h>

using namespace sgcl;

int main() {
    net::nats::client nc = net::nats::client::connect("nats://localhost:4222").value();
    net::nats::subscription sub = nc.subscribe("orders").value();
    net::nats::message m("orders", "{\"id\":7}");
    m.headers = {{"Content-Type", "application/json"}};
    nc.publish(m).value();
    auto got = sub.receive().value();
    println("{} {}", got.header("content-type"), got.text());
}
```

Output:

```text
application/json {"id":7}
```

## See also

- [message](../message/README.md)
- [flush](flush.md)
- [client](README.md)
