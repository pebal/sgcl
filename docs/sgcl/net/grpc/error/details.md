[sgcl](../../../README.md) › [net](../../README.md) › [grpc](../README.md) › [error](README.md)

# sgcl::net::grpc::error::details

```cpp
vector<byte> details() const noexcept;
```

Returns the bytes of the error's details, as they went in `grpc-status-details-bin`: by convention a
`google.rpc.Status` in the wire format (a code, a message and details as `Any`, Google's error model), which the
program decodes with [encoding::protobuf](../../../encoding/protobuf/README.md) when it knows it. The library does
not read them.

## Parameters

None.

## Return value

The bytes; empty when there are none.

## Complexity

Linear in the bytes.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/grpc.h>
#include <sgcl/net.h>

using namespace sgcl;

struct rpc_status {
    int32_t code = 0;
    string message;

    void describe(field_list& f) {
        f.add("code", code).number(1);
        f.add("message", message).number(2);
    }
};

int main() {
    net::grpc::server srv;
    srv.unary<rpc_status, rpc_status>("/demo.Svc/Check", [](net::grpc::context, rpc_status) {
        vector<byte> details = encoding::protobuf::encode(rpc_status{3, "field 'age' < 0"});
        net::grpc::error e(net::grpc::code::invalid_argument, "bad request", details);
        return expected<rpc_status, net::grpc::error>(unexpected(e));
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto serving = async::spawn(srv.async_serve(l));
    net::grpc::channel ch("http://" + l.local_endpoint().to_string());
    auto r = ch.call<rpc_status, rpc_status>("/demo.Svc/Check", {});
    auto d = encoding::protobuf::decode<rpc_status>(r.error().details());
    println("{} {}", d->code, d->message);
    srv.close();
}
```

Output:

```text
3 field 'age' < 0
```

## See also

- [error](error.md): an error made with details
- [sgcl::net::grpc::error](README.md)
