[sgcl](../../../README.md) › [net](../../README.md) › [nats](../README.md) › [message](README.md)

# sgcl::net::nats::message::message

```cpp
message();                                                                                    // (1)
template<class B> requires req::declares<B, sgcl::family::bytes>
message(const string& subject, const B& data) noexcept(noexcept(slice<const byte>(data)));    // (2)
template<class B, class E> requires req::declares<B, sgcl::family::bytes>
message(const string& subject, const expected<B, E>& data);                                   // (3)
message(const string& subject, span<const byte> data) noexcept;                               // (4)
message(const string& subject, string_view data) noexcept;                                    // (5)
message(const string& subject, std::nullptr_t) = delete;                                      // (6)
```

1. An empty message.
2. A message of the subject and the data of an object of the [bytes](../../../core/family/bytes.md) family — a
   `string`, a `string_slice`, a `vector<byte>`, a `dynamic_array<byte>`, a `slice<const byte>`, a class of the
   program that declares it — kept with its owner. The template takes a class whose `families` line lists the
   family, directly or through one that implies it (a text).
3. An [expected](../../../core/expected/README.md) of such an object, passed whole
   (`message("s", io::read_file(p))`), taken as its value: kept as the object of (2) is, with no `*` at the call;
   without a value, `bad_expected_access<E>` with the error's message.
4. A message of the subject and bytes without an owner, a [span](../../../core/aliases.md): a
   `std::vector<std::byte>`, a `std::array`, a buffer on the stack, a `slice<byte>`.
5. A message of the subject and text without an owner, a [string_view](../../../core/aliases.md): a literal, a
   `char` array (read to its NUL), a `const char*`, a `std::string`, a `std::string_view`.
6. `nullptr`, `0` and `NULL` do not compile: no data is `""`.

- (2–5) Without a reply subject or headers. The subject is kept: a string given is shared, not copied.

## How it works

(2) keeps the object's `as_slice()`: no copy, the message holding the object the bytes lie in. A piece keeps its
whole owner alive for as long as the message holds it, and a `vector<byte>` is shared, not a snapshot: what the
program writes into it later is what the message sends. A member without an `as_slice()` of its own (an
`array<byte, N>`, whose bytes lie inside it) is copied once, as a span is. (3) is (2) on the value:
`message("s", io::read_file(p))` makes one large allocation, the read, and no copy. (4) and (5) copy the bytes once,
into a byte buffer of their size class: at most about 1.55 times the bytes below 32 752 bytes (1000 bytes take 1024,
1400 take 2048), at most twice from there to 128 KiB (40000 take 64 KiB), the bytes and one 64 KiB granule above (1
MiB takes 1088 KiB). A message's [text](text.md) of a whole string is that string; of anything else it is a copy.

## Parameters

| Parameter | Description |
|---|---|
| `subject` | the subject |
| `data` | the bytes |

## Complexity

- (1) Constant.
- (2–3) Constant for a member with an `as_slice()` of its own, linear in the bytes otherwise.
- (4–5) Linear in the data.

## Exceptions

- (2) What the object's `as_slice()` throws (its `as_span()` for one without); the library's members throw nothing.
- (3) What (2) throws; `bad_expected_access<E>` with the error's message when `data` holds no value.
- (1), (4–5) None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/nats.h>

using namespace sgcl;

int main() {
    net::nats::message empty;
    string order = "{\"id\":7}";
    net::nats::message kept("orders.new", order);  // the string itself, shared
    net::nats::message copied("orders.new", "{}");  // the literal's bytes, copied once
    vector<byte> raw{byte(0xCA), byte(0xFE)};
    net::nats::message bytes("blobs", raw);  // the vector's buffer, shared
    println("[{}] {} {} {}", empty.subject, kept.text(), copied.text(), bytes.data.size());
}
```

Output:

```text
[] {"id":7} {} 2
```

## See also

- [publish](../client/publish.md)
- [text](text.md)
- [message](README.md)
