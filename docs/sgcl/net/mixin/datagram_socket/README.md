[sgcl](../../../README.md) › [net](../../README.md) › [mixin](../README.md)

# sgcl::net::mixin::datagram_socket\<D\>

```cpp
#include <sgcl/net/mixin/datagram_socket.h>   // or <sgcl/net.h>

namespace sgcl::net::mixin {
    template<class D>
    class datagram_socket;
}
```

`sgcl::net::mixin::datagram_socket<D>` is the provider of the sockets of datagrams: messages sent and received
whole or not at all, with no stream between them. The class has what is its own — `send` and `receive` and
their `async_` forms, `close`, `is_closed`, the two endpoints, the deadline of each direction
(`set_read_deadline`, `set_write_deadline`) — and the provider gives the one deadline of both directions,
[set_deadline](set_deadline.md), Go's `SetDeadline` of a `net.PacketConn`.

The class declares [family::datagram_socket](../../family/datagram_socket.md) in its own `families` line; the
provider declares nothing. [udp::socket](../../udp-socket/README.md) and
[dtls::connection](../../dtls/connection/README.md) derive it: [the family's page](../../family/datagram_socket.md)
says how a function takes a plain UDP socket and a DTLS association alike.

## Rules

- `D` names itself as the argument (`class socket : public mixin::datagram_socket<socket>`), declares
  [family::datagram_socket](../../family/datagram_socket.md) in its own line and has `set_read_deadline(time_point)`
  and `set_write_deadline(time_point)`, which the provider calls.
- The provider has no state and nothing virtual; its default constructor is public, its copy constructor and
  assignment protected, so that nothing takes it by value.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The socket that derives the provider and names itself as the argument. It declares [family::datagram_socket](../../family/datagram_socket.md) in its own line and has `set_read_deadline` and `set_write_deadline`. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | public and default; the copy constructor and the assignment protected |

#### Deadlines

| Function | Description |
|---|---|
| [set_deadline](set_deadline.md) | sets the deadline of both directions |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;
using namespace std::chrono_literals;

// A socket of the program: a UDP socket with a receive of text of its own. It declares the family and
// gives its members, the deadline of each direction among them; the provider gives set_deadline.
class text_socket
    : public net::mixin::datagram_socket<text_socket> {
public:
    using families = sgcl::families<net::family::datagram_socket>;

    explicit text_socket(const net::udp::socket& s) : _s(s) {}

    expected<size_t, io::error> receive(span<byte> in) const { return _s.receive(in); }
    async::task<expected<size_t, io::error>> async_receive(const slice<byte>& in) const {
        return _s.async_receive(in);
    }
    expected<size_t, io::error> send(span<const byte> out) const { return _s.send(out); }
    async::task<expected<size_t, io::error>> async_send(const slice<const byte>& out) const {
        return _s.async_send(out);
    }
    expected<void, io::error> close() const { return _s.close(); }
    bool is_closed() const { return _s.is_closed(); }
    net::endpoint local_endpoint() const { return _s.local_endpoint(); }
    net::endpoint remote_endpoint() const { return _s.remote_endpoint(); }
    void set_read_deadline(time_point t) const { _s.set_read_deadline(t); }
    void set_write_deadline(time_point t) const { _s.set_write_deadline(t); }
    time_point read_deadline() const { return _s.read_deadline(); }
    time_point write_deadline() const { return _s.write_deadline(); }

    // its own: a message as text, or what kept it from coming
    string receive_text() const {
        vector<byte> room(64);
        auto n = _s.receive(room);
        if (!n) {
            return n.error().is_timeout() ? "nothing in time" : n.error().message();
        }
        return string(room.as_slice(0, *n));
    }

private:
    net::udp::socket _s;
};

int main() {
    text_socket in(net::udp::bind("127.0.0.1:0"));
    net::udp::socket out = net::udp::connect(in.local_endpoint().to_string());
    out.send(string("ping").as_span());
    in.set_deadline(clock::now() + 1s);
    println("{}", in.receive_text());
    in.set_deadline(clock::now() + 20ms);
    println("{}", in.receive_text());  // nobody sends
}
```

Output:

```text
ping
nothing in time
```

## See also

- [family::datagram_socket](../../family/datagram_socket.md): what `D` declares and has, and what a function over any member takes
- [req::declares](../../../core/req/declares.md): how a function takes a member and a test checks one
- [udp::socket](../../udp-socket/README.md), [dtls::connection](../../dtls/connection/README.md): the members
- [the mixins of net](../README.md)
