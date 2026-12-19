[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [server_session](README.md)

# sgcl::net::ssh::server_session::exit_signal, async_exit_signal

```cpp
expected<void, io::error> exit_signal(string_view name, bool core_dumped = false,                       // (1)
                                      string_view message = {}) const;
async::task<expected<void, io::error>> async_exit_signal(string_view name, bool core_dumped = false,    // (2)
                                                         string_view message = {}) const;
```

The program's end by a signal (RFC 4254 §6.10) instead of a status: the signal's name without `SIG`, whether it dumped
core, a message for the user; once, as [exit](exit.md) is. The client's [wait](../session/wait.md) gives code -1 and
the signal.

1. On a thread (a handler returning `void`).
2. In a task; the name and the message are copied into the request at the call, before the task starts, so nothing
   of the caller's is read once the call returns.

The name and the message are read where they lie, each as a [string_view](../../../core/aliases.md), which every
text converts to.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the signal's name, `TERM`, `KILL`, `SEGV` … |
| `core_dumped` | whether the program dumped core |
| `message` | a text for the user |

## Return value

Nothing; or the connection's error.

## Complexity

Constant.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ssh::server srv;
    srv.host_keys = {net::ssh::private_key::generate()};
    srv.check_password = [](const string& user, string_view password) {
        return password == "secret";
    };
    srv.handle([](net::ssh::server_session s) {
        s.exit_signal("KILL", false, "killed by the handler");
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    async::go(srv.async_serve(l));

    net::ssh::client::options o;
    o.user = "ann";
    o.password = "secret";
    o.insecure_ignore_host_key = true;  // the server's key was made just now
    net::ssh::client c = net::ssh::client::connect(l.local_endpoint().to_string(), o);
    net::ssh::exit_status st = c.run("job")->status;
    println("{} {} {}", st.code, st.signal, st.message);
    srv.close();
}
```

Output:

```text
-1 KILL killed by the handler
```

## See also

- [exit](exit.md)
- [exit_status](../exit_status.md)
- [sgcl::net::ssh::server_session](README.md)
