[sgcl](../../../README.md) › [net](../../README.md) › [mixin](../README.md)

# sgcl::net::mixin::jsonrpc_caller\<D\>

```cpp
#include <sgcl/net/mixin/jsonrpc_caller.h>   // or <sgcl/net/jsonrpc.h>

namespace sgcl::net::mixin {
    template<class D>
    class jsonrpc_caller;
}
```

`sgcl::net::mixin::jsonrpc_caller<D>` is the provider of the sides that call the methods of a JSON-RPC 2.0 service:
[jsonrpc::client](../../jsonrpc/client/README.md), over HTTP, and [jsonrpc::peer](../../jsonrpc/peer/README.md),
over a stream or a WebSocket. Each has `call(method, params)`, a call and its result, `notify(method, params)`, a
notification, and `batch(entries)`, the outcomes of a batch, each with its `async_` form for a task, every failure
an `io::error`. The class declares [family::jsonrpc_caller](../../family/jsonrpc_caller.md) in its own `families`
line; the provider declares nothing. [The family's page](../../family/jsonrpc_caller.md) says how a function takes
the two alike.

What the provider carries is the form of [notify](notify.md) for a thread, the same in both: the member's own
`async_notify` waited for. The rest stays with the classes, since it is not the same in both: the async forms, and
the forms for a thread of [call](../../jsonrpc/peer/call.md) and [batch](../../jsonrpc/peer/batch.md), which take
`call_options` in a peer and not in a client.

## Rules

- `D` names itself as the argument (`class client : public mixin::jsonrpc_caller<client>`), declares
  [family::jsonrpc_caller](../../family/jsonrpc_caller.md) in its own line and has `async_notify(method, params)`
  giving a task of `expected<void, io::error>`.
- `notify` is a member template over `D`, its result `async_notify`'s computed at the call: a call is written as any
  other.
- The form for a thread runs the work on the scheduler and waits for it: it is for a thread of the program's,
  never for a worker, which would wait for itself.
- The provider has no state and nothing virtual; its default constructor is public, its copy constructor and
  assignment protected, so that nothing takes it by value.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The caller that derives the provider and names itself as the argument. It declares [family::jsonrpc_caller](../../family/jsonrpc_caller.md) in its own line and has `async_notify`. |

## Member functions

| Function | Description |
|---|---|
| `(constructor)` | public and default; the copy constructor and the assignment protected |
| [notify, async_notify](notify.md) | a notification: `notify` the provider's, waiting for the member's own `async_notify` |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>
#include <sgcl/net/jsonrpc.h>
#include <sgcl/net.h>

using namespace sgcl;

// A caller of the program: a test double that answers every call with its method's name and writes
// every notification to the output. It declares the family and gives its three members; the provider
// gives notify, the form of async_notify for a thread.
class fake_caller
    : public net::mixin::jsonrpc_caller<fake_caller> {
public:
    using families = sgcl::families<net::family::jsonrpc_caller>;

    async::task<expected<encoding::json, io::error>> async_call(string method,
                                                                encoding::json params = {}) const {
        co_return encoding::json(method);
    }

    async::task<expected<void, io::error>> async_notify(string method, encoding::json params = {}) const {
        println("notified: {} {}", method, params.as_string());
        co_return expected<void, io::error>();
    }

    async::task<expected<vector<expected<encoding::json, io::error>>, io::error>>
    async_batch(vector<net::jsonrpc::batch_entry> entries) const {
        co_return vector<expected<encoding::json, io::error>>(entries.size(), encoding::json("batch"));
    }
};

int main() {
    fake_caller rpc;
    println("{}", rpc.async_call("add", encoding::json::array({2, 3})).wait().value().as_string());
    println("{}", bool(rpc.notify("ping", encoding::json::array({1}))));
}
```

Output:

```text
add
notified: ping [1]
true
```

## See also

- [family::jsonrpc_caller](../../family/jsonrpc_caller.md): what `D` declares and has, and what a function over any member takes
- [req::declares](../../../core/req/declares.md): how a function takes a member and a test checks one
- [jsonrpc::client](../../jsonrpc/client/README.md), [jsonrpc::peer](../../jsonrpc/peer/README.md): the members
- [jsonrpc::methods](../../jsonrpc/methods/README.md): the service's side
- [the mixins of net](../README.md)
