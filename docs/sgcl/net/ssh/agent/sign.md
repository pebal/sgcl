[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [agent](README.md)

# sgcl::net::ssh::agent::sign, async_sign

```cpp
expected<vector<byte>, io::error> sign(const public_key& key, span<const byte> data) const;    // (1)
async::task<expected<vector<byte>, io::error>> async_sign(const public_key& key,               // (2)
                                                          slice<const byte> data) const;
```

The signature blob of `data` by the agent's key `key` (SIGN_REQUEST): its algorithm's name and its bytes, as
[private_key::sign](../private_key/sign.md) gives them, an RSA key's by rsa-sha2-512. The key stays in the agent.

1. On a thread; `data`, any contiguous memory, is read where it lies during the call, which waits for the answer.
2. In a task; `data` is a slice with its owner (a slice, a `vector<byte>`), held by the task until it ends, with no
   copy of its own.

## How it works

`data` is read where it lies and copied only into the request, built in plain memory sized once and zeroed when it
is framed for the agent; the framed copy is zeroed once it is sent.

## Parameters

| Parameter | Description |
|---|---|
| `key` | one of the agent's keys |
| `data` | the data to sign: (1) read for the call, (2) held with its owner until the task ends |

## Return value

The signature blob. Or the [io::error](../../../io/error/README.md): `net::errc::ssh_request_refused` when the agent has no such key or refuses, the connection's.

## Complexity

A round trip and a signature.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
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
    net::ssh::private_key key = net::ssh::private_key::generate();
    a.add(key);
    string data = "to be signed";
    vector<byte> sig = a.sign(key.public_key(), data.as_span()).value();
    println("{}", key.public_key().verify(data.as_span(), sig));
    if (auto done = a.close(); !done) println("{}", done.error().message());
    agent.process.kill();
    agent.wait();
}
```

Output:

```text
true
```

## See also

- [public_key::verify](../public_key/verify.md)
- [sgcl::net::ssh::agent](README.md)
