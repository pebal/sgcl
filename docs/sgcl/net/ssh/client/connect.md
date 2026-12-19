[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md) › [client](README.md)

# sgcl::net::ssh::client::connect, async_connect

```cpp
static expected<client, io::error> connect(const string& address);                                 // (1)
static expected<client, io::error> connect(const string& address, const options& o);               // (2)
static expected<client, io::error> connect(const net::connection& transport, const options& o);    // (3)
static expected<client, io::error> connect(const string& host, const ssh::config& c,               // (4)
                                           const options& o = {});
static async::task<expected<client, io::error>> async_connect(string address) noexcept;            // (5)
static async::task<expected<client, io::error>> async_connect(string address, options o);          // (6)
static async::task<expected<client, io::error>> async_connect(net::connection transport,           // (7)
                                                              options o);
static async::task<expected<client, io::error>> async_connect(string host, ssh::config c,          // (8)
                                                              options o = {});
```

A connection to the server at `address`, `"host:port"`, or over `transport`, a connection the program made (through a
proxy, a test's pair in memory): the version lines exchanged, the key exchange run, the server's host key checked,
the user authenticated; the client is returned only then.

- (1, 5) The default [options](../client-options.md): the user `$USER`, the key files `~/.ssh/id_ed25519`, `id_ecdsa`
  and `id_rsa` that load without a passphrase, then the keys of the agent at `$SSH_AUTH_SOCK`; the host key checked
  against `~/.ssh/known_hosts`; 30 s for the whole of it.
- (2, 6) The options `o`: the user, the keys and certificates, the agent, a password, keyboard-interactive answers,
  the host key's check, the timeout and the stop, a dial function, jump hosts, the algorithms, compression, the
  rekeying limits, keepalive, the agent's forwarding. With `o.jump`, the hops are connected first, each through the
  one before it (direct-tcpip, as `ssh -J`), and the server through the last; each hop is authenticated with the
  keys, certificates and agent of `o` and the user its `user@` names (the password, keyboard-interactive's answers
  and the agent's forwarding go to the server alone), and the hops are closed with the client.
- (3, 7) Over `transport`, its remote endpoint the name known_hosts is asked about; the transport is closed when it
  fails.
- (4, 8) To `host` as the user's `ssh host` goes there: its settings resolved by the configuration `c`
  ([config::resolve](../config/resolve.md), `ssh -G`) — HostName and Port the address, User the user (the options'
  when set), IdentityFile the keys (the options' when given), ProxyJump the hops (each hop resolved by `c` too, the
  first one's own ProxyJump followed through `c` for 8 ProxyJumps past it, 9 hops in all, the last one's ProxyCommand
  honoured; a hop past them that names a further ProxyJump ends the attempt before anything is dialled, since it
  would be reached from this host instead of through its bastion), ProxyCommand a command whose standard input and output are
  the transport (the options' dial when set wins). `"user@host"` names the user. known_hosts is asked about the
  HostName and port. A ProxyCommand's `%h`, `%n` and `%r` put the host and the user into a shell's command line, so
  the names of `host` and of each of `o.jump` are held to OpenSSH 9.6's rules (CVE-2023-51385): no control
  character, no `-` in front, none of `` ` `` `' " ; & < > | ( ) { }`; a host no blank and none of `$ \ * ? ! # ~`
  either; a user no `\` at its end and no blank before a `-`. The configuration's own names are taken as written.
- (1–4) Run on the scheduler and wait for it: for a thread, as [task::wait](../../../async/task/wait.md) is; a task
  awaits (5–8).

The methods are tried in the order publickey (each certificate before the key it certifies, each key signed and sent
at once), keyboard-interactive (when the options have its callback), password (when they have one), each only when
the server's list names it. An RSA key signs by rsa-sha2-512, or rsa-sha2-256 when the server's `server-sig-algs`
names it alone (RFC 8332); a server that names neither is offered rsa-sha2-512.

## Parameters

| Parameter | Description |
|---|---|
| `address` | the server's `"host:port"`; also the name known_hosts and the host key callback are asked about |
| `host` | a host of the configuration, `"alias"` or `"user@alias"` |
| `c` | the configuration that resolves it ([config](../config/README.md)) |
| `transport` | a connection to the server the program made |
| `o` | how it connects and authenticates ([options](../client-options.md)) |

## Return value

The client, authenticated. Or the [io::error](../../../io/error/README.md):

- of the dial (`ECONNREFUSED`, `net::errc::host_not_found` …), or the dial function's, or of a hop's connection
  (each hop fails as the server does); `net::errc::invalid_address` for a hop that is not `[user@]host[:port]`, and
  (4, 8) for a host, a user or a hop with a character a shell reads; (4, 8) the
  [config::resolve](../config/resolve.md) error of the host or of a hop (`net::errc::invalid_ssh_config`: a host name or
  a user past 1025 bytes, a token expansion past its room; a ProxyJump chain past 9 hops, the message naming the hop
  and the chain's limit), and `net::errc::invalid_address` for an empty host name (an empty name, a `HostName ""`);
- `net::errc::ssh_handshake`: no SSH version line, a version other than 2.0, no algorithm in common (the message names
  the list), a host key whose signature does not verify, a strict key exchange broken;
- `net::errc::ssh_host_key_unknown`, `ssh_host_key_mismatch`, `ssh_host_key_revoked`, or the callback's error;
  without `o.known_hosts` and its callback, the error of the user's known_hosts that does not load
  ([known_hosts::load](../known_hosts/load.md): `net::errc::invalid_known_hosts` for a marked line that does not read),
  its message naming the file, the line and what to do;
- `net::errc::ssh_auth_failed`: no method succeeded (the message names those tried and those the server takes), or the
  server ended it after too many failures, or a key of the options (or of the key files) whose RSA signature did not
  verify with its public key, a fault in the computation: nothing is sent for it and no other key or method is
  tried, the message naming the key's algorithm and the fault;
- `net::errc::ssh_protocol` for a message that breaks the protocol, `net::errc::ssh_disconnected` for the server's
  disconnect (its reason in the message);
- `ETIMEDOUT` (`is_timeout()`) past `o.timeout`, `ECANCELED` for `o.stop`.

## Complexity

The dial, a round trip for the version lines, one for the key exchange (and its keys' derivation: ML-KEM, X25519 and a signature's check), two to four for the authentication.

## Exceptions

- (1–4) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (3), (7) `std::logic_error` when `transport` is empty (default-constructed); (7) throws it at the call, before a
  task is made.
- (2–4), (6–8) `std::logic_error` when `o.keys` holds an empty key (default-constructed); (6–8) throw it at the call,
  before a task is made (after an empty `transport`'s in (7)). An empty key that `o.jump_options` gives a hop is met
  by the task: its `std::logic_error` comes at the await.
- (5) None.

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
    srv.handle([](net::ssh::server_session s) { s.output().write("ran " + s.command()); });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    async::go(srv.async_serve(l));

    net::ssh::client::options o;
    o.user = "ann";
    o.password = "secret";
    o.insecure_ignore_host_key = true;  // the server's key was made just now
    net::ssh::client c = net::ssh::client::connect(l.local_endpoint().to_string(), o);
    println("{}", c.user());
    o.password = "wrong";
    auto refused = net::ssh::client::connect(l.local_endpoint().to_string(), o);
    println("{}", refused.error().code() == net::errc::ssh_auth_failed);
    o.password = "secret";
    o.insecure_ignore_host_key = false;
    o.known_hosts = net::ssh::known_hosts();  // knows no host
    auto unknown = net::ssh::client::connect(l.local_endpoint().to_string(), o);
    println("{}", unknown.error().code() == net::errc::ssh_host_key_unknown);
    srv.close();
}
```

Output:

```text
ann
true
true
```

Through a jump host: the bastion lets connections through (direct-tcpip), the server behind it is reached by them.
The password of `o` goes to the server alone; the bastion's own is given by `jump_options`.

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/ssh.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::ssh::server bastion;
    bastion.host_keys = {net::ssh::private_key::generate()};
    bastion.check_password = [](const string&, string_view password) {
        return password == "open sesame";
    };
    bastion.allow_direct_tcpip = [](const string&, const string&, uint16_t) { return true; };
    net::listener outside = net::tcp::listen("127.0.0.1:0");
    async::go(bastion.async_serve(outside));
    net::ssh::server inner;
    inner.host_keys = {net::ssh::private_key::generate()};
    inner.check_password = [](const string&, string_view password) { return password == "secret"; };
    inner.handle([](net::ssh::server_session s) { s.output().write("inside\n"); });
    net::listener behind = net::tcp::listen("127.0.0.1:0");
    async::go(inner.async_serve(behind));

    net::ssh::client::options o;
    o.user = "ann";
    o.password = "secret";
    o.insecure_ignore_host_key = true;  // the servers' keys were made just now
    o.jump = {"jumper@" + outside.local_endpoint().to_string()};
    o.jump_options = [](const string&, net::ssh::client::options& hop) {
        hop.password = "open sesame";
    };
    net::ssh::client c = net::ssh::client::connect(behind.local_endpoint().to_string(), o);
    print("{}", c.run("anything")->out);
    bastion.close();
    inner.close();
}
```

Output:

```text
inside
```

## See also

- [options](../client-options.md)
- [config](../config/README.md): ~/.ssh/config
- [known_hosts](../known_hosts/README.md): the host key's check
- [close](close.md)
- [sgcl::net::ssh::client](README.md)
