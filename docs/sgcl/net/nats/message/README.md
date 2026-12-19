[sgcl](../../../README.md) › [net](../../README.md) › [nats](../README.md)

# sgcl::net::nats::message

```cpp
#include <sgcl/net/nats/types.h>   // or <sgcl/net/nats.h>

namespace sgcl::net::nats {
    struct message {
        string subject;
        string reply;
        slice<const byte> data;
        vector<pair<string, string>> headers;
        int status = 0;
        string description;

        message();
        template<class B> requires req::declares<B, sgcl::family::bytes>
        message(const string& subject, const B& data) noexcept(noexcept(slice<const byte>(data)));
        message(const string& subject, span<const byte> data) noexcept;
        message(const string& subject, string_view data) noexcept;
        message(const string& subject, std::nullptr_t) = delete;

        string text() const;
        string header(string_view name) const;

        friend bool operator==(const message&, const message&) noexcept = default;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::nats::message` is a message of NATS: its subject, the subject a reply goes to, its data, and the headers
of NATS/1.0 with the status a server may set ("503" no responders). A plain value, what
[publish](../client/publish.md) takes and a [subscription](../subscription/README.md) gives. Its data is bytes, a
[slice](../../../core/slice/README.md) that holds the object they lie in: a received message's own string, or what
the program made it of, kept as it was given ([constructor](message.md)); [text](text.md) reads them as text.

## Rules

- A copy of a message shares its data, and a piece of a larger object keeps the whole object alive for as long as
  the message holds it. A message made of a `vector<byte>` shares the vector, not a snapshot of it: a write to the
  vector is seen through the message.
- `==` compares every field, the data by its bytes.

## Member objects

| Member | Description |
|---|---|
| `subject` | the subject |
| `reply` | the subject a reply goes to; empty: none asked for |
| `data` | the bytes, a `slice<const byte>` with the object that keeps them: of a message received, a string of its own |
| `headers` | the headers in their order, a name given more than once kept so; none: PUB and MSG |
| `status` | the status of the header block; 0 for none |
| `description` | the status's text ("No Responders") |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](message.md) | an empty message, or one of a subject and data |
| [text](text.md) | the data as text |
| [header](header.md) | the first value of a header |

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/nats.h>

using namespace sgcl;

int main() {
    net::nats::client nc = net::nats::client::connect("nats://localhost:4222").value();
    net::nats::subscription sub = nc.subscribe("audit").value();
    net::nats::message m("audit", "user deleted");
    m.headers = {{"Actor", "admin"}, {"Trace-Id", "4bf92f35"}};
    nc.publish(m).value();
    auto got = sub.receive().value();
    for (auto& [name, value] : got.headers) {
        println("{}: {}", name, value);
    }
}
```

Output:

```text
Actor: admin
Trace-Id: 4bf92f35
```

## See also

- [publish](../client/publish.md)
- [subscription](../subscription/README.md)
- [slice](../../../core/slice/README.md), [family::bytes](../../../core/family/bytes.md): what the data is and what
  it is made of
