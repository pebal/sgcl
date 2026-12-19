[sgcl](../../../README.md) › [net](../../README.md) › [smtp](../README.md)

# sgcl::net::smtp::message

```cpp
#include <sgcl/net/smtp/server.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::smtp {
    class message : public io::mixin::reader<message> {
    public:
        using families = sgcl::families<io::family::reader>;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::smtp::message` is a message a [server](../server/README.md) received, as its handler gets it: the
[envelope](envelope.md) — the reverse path, the recipients, the parameters, what the session learned — and the
bytes of the message, its dots taken off and its line breaks CRLF, read whole before the handler runs. A reader of
those bytes ([read](read.md)), all of them at once ([bytes](bytes.md)), or the message parsed in one call
([email](email.md)).

## Rules

- A handle of one word: a copy, or a message moved from, is the same message and reads on from where the other
  stopped, and [operator==](operator_cmp.md) compares that identity, never the bytes.
- A message takes part in the atomics by its word: an [atomic](../../../core/atomic-handle/README.md) of a message,
  or an [atomic_ref](../../../core/atomic_ref-handle/README.md) over one, loads, stores, exchanges and compares
  messages by identity.
- It declares [io::family::reader](../../../io/family/reader.md), with `read` and its async form: `io::copy(file, m)`
  saves the message as it came, and an `io::reader` holds it.
- A message made by the default constructor holds none (`!m`), nor does a copy of one: `operator bool` and `==` work
  on it, two of them are equal, and every other operation, those of
  [mixin::reader](../../../io/mixin/reader/README.md) included, throws `std::logic_error` at the call, an async form
  before its task is made.

## How it works

Every operation reaches the message through the handle's one word, and its test for an empty handle is one
comparison of that word with null, on the word the call loads anyway. The throw is a call out of line, which an
operation on a handle that holds a message never makes.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](message.md) | a message that holds none, or a copy |
| [envelope](envelope.md) | the envelope |
| [read, async_read](read.md) | the next bytes of the message |
| [size](size.md) | the size in bytes |
| [bytes](bytes.md) | the whole message |
| [email](email.md) | the message parsed |
| [sender_verdict](sender_verdict.md) | what the server's checks of SPF, DKIM and DMARC found |
| [operator bool](operator_bool.md) | whether the handle holds a message |

#### From io::mixin::reader

| Function | Description |
|---|---|
| [read_full, async_read_full](../../../io/mixin/reader/read_full.md) | fills the whole buffer from the message |
| [read_all, async_read_all](../../../io/mixin/reader/read_all.md) | the rest of the message, as bytes |
| [read_all_text, async_read_all_text](../../../io/mixin/reader/read_all_text.md) | the rest of the message, as text |
| [copy_to, async_copy_to](../../../io/mixin/reader/copy_to.md) | the rest of the message, written to a writer |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles are the same message |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::smtp::server srv;
    srv.handle([](net::smtp::message m) {
        io::write_file("received.eml", m.bytes());
        println("{} bytes from {}", m.size() > 0, m.envelope().client.address().to_string());
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    string url = string::concat("smtp://", l.local_endpoint().to_string());
    net::smtp::send(url, encoding::email("a@example.com", {"b@example.org"}, "Saved", "Hello."));
    println("{}", encoding::email::load("received.eml")->subject());
    srv.close();
    serving.wait();
}
```

Output:

```text
true bytes from 127.0.0.1
Saved
```

## See also

- [server::handle](../server/handle.md)
- [smtp](../README.md)
