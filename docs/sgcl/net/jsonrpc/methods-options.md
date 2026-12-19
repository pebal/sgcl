[sgcl](../../README.md) › [net](../README.md) › [jsonrpc](README.md) › [methods](methods/README.md) › options

# sgcl::net::jsonrpc::methods::options

```cpp
#include <sgcl/net/jsonrpc/methods.h>   // or <sgcl/net/jsonrpc.h>

namespace sgcl::net::jsonrpc {
    class methods {
    public:
        struct options {
            size_t max_batch = 1000;
            size_t batch_concurrency = 32;
        };
    };
}
```

`sgcl::net::jsonrpc::methods::options` is what a table of [methods](methods/README.md) is made with: the limits of a
batch (§6), how many requests one may hold and how many of its requests to methods that wait run at once. A plain
struct, its fields set by name, `net::jsonrpc::methods m({.max_batch = 100});`; the
[constructor](methods/methods.md) without it takes its defaults.

## Member objects

| Member | Description |
|---|---|
| `max_batch` | the elements one batch may hold; a larger batch is answered by one Invalid Request error object (-32600, its id null), none of its elements run; 1000 by default; zero: no limit |
| `batch_concurrency` | a batch's requests to methods added with [add_task](methods/add_task.md) that run at once, the next one started when the oldest of them finishes; the methods that answer at once run in turn; 32 by default; zero: one |

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/jsonrpc.h>

using namespace sgcl;

int main() {
    net::jsonrpc::methods m({.max_batch = 2});
    m.add("add", [](const encoding::json& p) -> expected<encoding::json, net::jsonrpc::error> {
        return encoding::json(p[0].as_int(0) + p[1].as_int(0));
    });
    println("{}", m.handle(R"([{"jsonrpc":"2.0","method":"add","params":[1,1],"id":1},)"
                           R"({"jsonrpc":"2.0","method":"add","params":[2,2],"id":2},)"
                           R"({"jsonrpc":"2.0","method":"add","params":[3,3],"id":3}])").value());
}
```

Output:

```text
{"jsonrpc":"2.0","id":null,"error":{"code":-32600,"message":"Invalid Request: a batch of more than 2 requests"}}
```

## See also

- [methods](methods/README.md): the table made with them
- [peer::options](peer-options.md): the requests a peer serves at once
- [sgcl::net::jsonrpc](README.md)
