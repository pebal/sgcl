[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md)

# sgcl::net::grpc::metadata

```cpp
#include <sgcl/net/grpc/metadata.h>   // or <sgcl/net/grpc.h>

namespace sgcl::net::grpc {
    class metadata
    : public net::mixin::field_map<metadata> {
    public:
        using families = sgcl::families<net::family::field_map>;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::grpc::metadata` is the metadata of a gRPC call, Go's `metadata.MD`: the fields of the request's head
([call_options](../call_options.md), a channel's [options](../channel-options.md)), of the response's head and of its
trailer ([context::set_header](../context/set_header.md), [set_trailer](../context/set_trailer.md),
[client_call::header](../client_call/header.md), [trailer](../client_call/trailer.md)). A key is lower case, of 0-9
a-z `_` `-` `.`; a value of a key that ends in `-bin` is bytes, base64 on the wire, any other printable ASCII. A key
may have several values, kept in their order.

## Rules

- A value of the library: a copy is a copy, as [http::headers](../../http/headers/README.md), which it is made of.
- The keys the protocol keeps for itself — `grpc-*`, `content-type`, `te`, `user-agent`'s place, the pseudo-fields
  — are not sent from a program's metadata, and those that came are not given to it: the status, the timeout and the
  codings are the library's to write and read.
- A key written with capitals is taken lower; one outside the alphabet, or a value outside printable ASCII, is
  `invalid_argument`, before anything is sent.

## How it works

A key is kept: it is checked and its capitals found in one pass over its bytes, a table of the bytes' classes and no
branch per byte. A key already in lower case is the caller's string itself, which the metadata keeps, no copy (a
literal or a `std::string` becomes one string at the call); a key with capitals is lowered into a new string, made
once. A value is checked in one pass the same way and kept as the caller's string, not copied.
[add_binary](add_binary.md) and [set_binary](set_binary.md) write the bytes' base64, without padding, into one new
string. The lookups, [get](get.md), [get_all](get_all.md), [binary](binary.md), [contains](contains.md) and
[erase](erase.md), read the key where it lies, a [string_view](../../../core/aliases.md), and make no string of it.
The metadata a call receives copies each name once out of the received header block, where HTTP/2 keeps the names as
pieces of one string; a name already in lower case, as HTTP/2 sends names (RFC 9113 §8.2.1), gets no second copy, and
only a name with capitals is lowered into a new string. The names are not shared with the block, which would keep the
whole header block alive as long as the metadata.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](metadata.md) | metadata with no field; a copy |

#### Lookup

| Function | Description |
|---|---|
| [get](get.md) | the first value of a key |
| [get_all](get_all.md) | every value of a key |
| [binary](binary.md) | the bytes of a `-bin` key |
| [contains](contains.md) | checks whether a key has a value |

#### Capacity

| Function | Description |
|---|---|
| [size](size.md) | the number of fields |

#### Modifiers

| Function | Description |
|---|---|
| [add](add.md) | appends a value |
| [set](set.md) | sets a key's value, the others of the key gone |
| [add_binary](add_binary.md) | appends bytes under a `-bin` key |
| [set_binary](set_binary.md) | sets the bytes of a `-bin` key |
| [erase](erase.md) | drops every field of a key |

#### Iterators

| Function | Description |
|---|---|
| [begin](begin.md) | an iterator to the first field |
| [end](end.md) | the iterator past the last field |

#### From net::mixin::field_map

[mixin::field_map](../../mixin/field_map/README.md), over [size](size.md).

| Function | Description |
|---|---|
| [empty](../../mixin/field_map/empty.md) | checks whether there is no field |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net.h>

using namespace sgcl;

struct hello {
    string name;

    void describe(field_list& f) {
        f.add("name", name).number(1);
    }
};

int main() {
    net::grpc::server srv;
    srv.unary<hello, hello>("/demo.Greeter/Hello", [](net::grpc::context ctx, hello h) {
        net::grpc::metadata back;
        back.add("request-id", ctx.metadata().get("request-id").value_or("?"));
        ctx.set_trailer(back);
        return hello{"hello, " + h.name};
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());

    net::grpc::call_options o;
    o.metadata.add("request-id", "r-17");
    // a unary method through server_stream: the same exchange, with its metadata
    auto call = ch.server_stream<hello, hello>("/demo.Greeter/Hello", {"Ann"}, o);
    println("{}", call.responses().receive().wait()->name);
    call.finish();
    println("{}", *call.trailer().get("request-id"));
    srv.close();
}
```

Output:

```text
hello, Ann
r-17
```

## See also

- [family::field_map](../../family/field_map.md): the family it declares
- [call_options](../call_options.md): a call's metadata
- [context](../context/README.md): the metadata of a call on the server
- [sgcl::net::grpc](../README.md)
