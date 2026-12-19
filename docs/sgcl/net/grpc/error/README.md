[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md)

# sgcl::net::grpc::error

```cpp
#include <sgcl/net/grpc/error.h>   // or <sgcl/net/grpc.h>

namespace sgcl::net::grpc {
    class error {
    public:
        using families = sgcl::families<sgcl::family::error>;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::grpc::error` is what a gRPC call that did not end well ends with, the module's error type: one of the
protocol's [codes](../code.md), the text of `grpc-message` and the details of `grpc-status-details-bin` (a
`google.rpc.Status` in the wire format, as it came). Go's `status.Status`. A handler returns one to end its call
with it; a client gets one in the `expected` of its call, made by the server or on the way: a deadline that passed,
a stop, a connection lost (`unavailable`, the network's message as its text), a message that does not decode. An
error quotes the URL without its user and password. A URL that parses with a host loses exactly the user, the
password and the `@` its parse found, and where it had them the rest is shown as its `to_string()` writes it, so
`https://joe:s3cret@example.com/` reads `https://example.com/`; an `@` of its path, query or fragment stays. A text
that does not parse, or parses without a host, loses everything from after the scheme's `://` (from its start
without one) through its last `@`, so there an `@` of a path or query takes the host with it. The error drops what
the URL's form marks as user information, nothing else: a URL mistyped so that its password parses as a path,
`http://u://x:pw@host/`, is shown whole, the password in it.

## Rules

- Declares [family::error](../../../core/family/error.md), the family of the library's errors: a function over any of them,
  `const req::declares<family::error> auto&`, takes it, and the text they share is the error's own
  [message](message.md).
- A value: a copy is a copy. Two members of the library's own types, a string and a vector, so it lives where a
  string does.
- `message()` is the code's name and the text, what every error type of the library gives for a log line;
  `description()` is the text alone, as it went in `grpc-message`.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](error.md) | an error of a code, a text and details |

#### Observers

| Function | Description |
|---|---|
| [code](code.md) | the code |
| [description](description.md) | the text, `grpc-message` |
| [message](message.md) | the code's name and the text |
| [details](details.md) | the bytes of `grpc-status-details-bin` |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net.h>

using namespace sgcl;

struct user {
    int32_t id = 0;
    string name;

    void describe(field_list& f) {
        f.add("id", id).number(1);
        f.add("name", name).number(2);
    }
};

expected<user, net::grpc::error> find_user(net::grpc::context, user u) {
    if (u.id != 7) {
        string text = "no user " + to_string(u.id);
        return unexpected(net::grpc::error(net::grpc::code::not_found, text));
    }
    return user{7, "Ann"};
}

int main() {
    net::grpc::server srv;
    srv.unary<user, user>("/demo.Users/Find", find_user);
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    println("{}", ch.call<user, user>("/demo.Users/Find", {7})->name);
    auto missing = ch.call<user, user>("/demo.Users/Find", {8});
    println("{}", missing.error().message());
    srv.close();
}
```

Output:

```text
Ann
NOT_FOUND: no user 8
```

## See also

- [code](../code.md): the codes
- [sgcl::net::grpc](../README.md)
- [family::error](../../../core/family/error.md): the family of the library's errors, taken by `const req::declares<family::error> auto&`
