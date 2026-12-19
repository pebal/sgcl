[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [agent](README.md)

# sgcl::net::ssh::agent::add, async_add

```cpp
expected<void, io::error> add(const private_key& key, duration lifetime = duration::zero()) const;                       // (1)
async::task<expected<void, io::error>> async_add(const private_key& key, duration lifetime = duration::zero()) const;    // (2)
```

The key given to the agent with its comment (ADD_IDENTITY), as `ssh-add` gives it: held until removed or the agent
ends, or for `lifetime` (ADD_ID_CONSTRAINED, `ssh-add -t`), whole seconds.

1. On a thread.
2. In a task.

## How it works

The request, which carries the private key, is built at the call, before the task starts, in plain memory reserved
once from the key's size, so that it is written without a growth (a growth would zero the block it leaves). The task
holds it until it is framed for the agent under the agent connection's lock, then zeroes it, and zeroes the framed
copy once it is sent; a task that fails, or is dropped before it runs, zeroes what it holds when it goes. The key is
never in managed memory.

## Parameters

| Parameter | Description |
|---|---|
| `key` | the key |
| `lifetime` | how long the agent holds it; zero: until removed |

## Return value

Nothing. Or the [io::error](../../../io/error/README.md): `net::errc::ssh_request_refused` when the agent refuses it;
`io::errc::closed` (operation `"ssh agent add"`) for a key closed by [private_key::close](../private_key/close.md),
nothing sent; the connection's.

## Complexity

A round trip.

## Exceptions

- (1–2) `std::logic_error` when the handle or `key` is empty (default-constructed), nothing sent; (2) throws it at the
  call, before a task is made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>

using namespace sgcl;
using namespace std::chrono_literals;

int main() {
    io::command agent("/usr/bin/ssh-agent", "-D", "-a", "agent.sock");
    agent.start();
    while (!io::stat("agent.sock")) {
        async::sleep(10ms).wait();  // until the agent listens
    }
    net::ssh::agent a = net::ssh::agent::connect("agent.sock");
    a.add(net::ssh::private_key::generate().with_comment("for a minute"), 60 * second);
    println("{}", a.list()->front().comment());
    if (auto done = a.close(); !done) println("{}", done.error().message());
    agent.process.kill();
    agent.wait();
}
```

Output:

```text
for a minute
```

## See also

- [remove](remove.md)
- [sgcl::net::ssh::agent](README.md)
