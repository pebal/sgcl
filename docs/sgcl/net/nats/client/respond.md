[sgcl](../../../README.md) › [net](../../README.md) › [nats](../README.md) › [client](README.md)

# sgcl::net::nats::client::respond, async_respond

```cpp
expected<void, io::error> respond(const message& to,                                                                // (1)
                                  const req::declares<sgcl::family::bytes> auto& data) const;
async::task<expected<void, io::error>> async_respond(const message& to,                                             // (2)
                                                     const req::declares<sgcl::family::bytes> auto& data) const;
template<class B, class E> requires req::declares<B, sgcl::family::bytes>
expected<void, io::error> respond(const message& to, const expected<B, E>& data) const;                             // (3)
template<class B, class E> requires req::declares<B, sgcl::family::bytes>
async::task<expected<void, io::error>> async_respond(const message& to,                                             // (4)
                                                     const expected<B, E>& data) const;
expected<void, io::error> respond(const message& to, span<const byte> data) const;                                  // (5)
async::task<expected<void, io::error>> async_respond(const message& to,                                             // (6)
                                                     span<const byte> data) const;
expected<void, io::error> respond(const message& to, string_view data) const;                                       // (7)
async::task<expected<void, io::error>> async_respond(const message& to, string_view data) const;                    // (8)
expected<void, io::error> respond(const message& to, std::nullptr_t) const = delete;                                // (9)
async::task<expected<void, io::error>> async_respond(const message& to,                                             // (10)
                                                     std::nullptr_t) const = delete;
```

A reply to a message received: the data to its reply subject, written at once. `respond` waits on the calling
thread; a task awaits `async_respond`. The data is bytes, as [publish](publish.md) takes them:

- (1–2) An object of the [bytes](../../../core/family/bytes.md) family: a `string`, a `string_slice`, a
  `vector<byte>`, a `dynamic_array<byte>`, a `slice<const byte>`, a class of the program that declares it; a received
  message's own data, sent back with no copy.
- (3–4) An [expected](../../../core/expected/README.md) of such an object, passed whole
  (`respond(m, io::read_file(p))`), taken as its value: read (3) or kept (4) as the object of (1–2) is, with no `*`
  at the call; without a value, `bad_expected_access<E>` with the error's message, at the call.
- (5–6) Bytes without an owner, a [span](../../../core/aliases.md): a `std::vector<std::byte>`, a `std::array`, a
  buffer on the stack, a `slice<byte>`.
- (7–8) Text without an owner, a [string_view](../../../core/aliases.md): a literal, a `char` array (read to its
  NUL), a `const char*`, a `std::string`, a `std::string_view`.
- (9–10) `nullptr`, `0` and `NULL` do not compile: no data is `""`.

## How it works

`respond` (1), (3), (5), (7) makes the PUB of the caller's bytes during the call, which holds them, and writes it:
whatever form the data comes in, its bytes are read where they lie (a member's `as_span()`) and copied only into the
PUB; no message and no slice are made. `async_respond` (2), (4), (6), (8) makes the message at the call, before its
task, so its arguments may be temporaries, and holds it until the task ends: until the PUB is written and, when the
client's outbox is past its limit, until its writer has made room:

- an object of the family is kept with its owner, no copy (a piece keeps its whole owner alive that long, a
  `vector<byte>` is shared, not a snapshot); a member without an `as_slice()` of its own is copied once, as a span
  is;
- a span or a text is copied once, into a byte buffer of its size class: at most about 1.55 times the bytes below
  32 752 bytes (1000 bytes take 1024, 1400 take 2048), at most twice from there to 128 KiB (40000 take 64 KiB), the
  bytes and one 64 KiB granule above (1 MiB takes 1088 KiB).

## Parameters

| Parameter | Description |
|---|---|
| `to` | the message replied to |
| `data` | the reply's bytes |

## Return value

Nothing; `errc::invalid_subject` for a message without a reply subject, the connection's end.

## Complexity

Linear in the data.

## Exceptions

- (1–8) `std::logic_error` when the handle is empty (default-constructed); (2), (4), (6) and (8) throw it at the
  call, before a task is made.
- (1), (3), (5), (7) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (1–2) What the object's `as_slice()` throws (its `as_span()` for one without); the library's members throw
  nothing.
- (3–4) What (1–2) throw; `bad_expected_access<E>` with the error's message when `data` holds no value, at the
  call, before a task is made.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/nats.h>

using namespace sgcl;

int main() {
    net::nats::client nc = net::nats::client::connect("nats://localhost:4222").value();
    net::nats::subscription echo = nc.subscribe("echo").value();
    auto server = async::spawn(
        [](net::nats::client nc, net::nats::subscription echo) -> async::task<> {
            auto m = co_await echo.async_receive();
            co_await nc.async_respond(*m, m->data);  // the received data itself, no copy
        }(nc, echo));
    println("{}", nc.request("echo", "ping").value().text());
    server.wait();
}
```

Output:

```text
ping
```

## See also

- [request](request.md)
- [client](README.md)
