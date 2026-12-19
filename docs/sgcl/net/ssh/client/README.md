[sgcl](../../../README.md) › [net](../../README.md) › [ssh](../README.md)

# sgcl::net::ssh::client

```cpp
#include <sgcl/net/ssh/client.h>   // or <sgcl/net/ssh.h>

namespace sgcl::net::ssh {
    class client {
    public:
        struct options;   // the user, the keys, the password, the host key's check, the algorithms, the limits
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`net::ssh::client` is a connection to an SSH server, Go's `ssh.Client`: [connect](connect.md) dials the server (or
takes a connection the program made), runs the key exchange, checks the server's host key and authenticates the user,
and returns the client only then. Over it, [run](run.md) runs a command in one line and gives its output and how it
ended; [open_session](open_session.md) opens a [session](../session/README.md) for a command, a shell or a subsystem
with a terminal and the three standard streams; [dial](dial.md) opens a connection through the server
(`ssh -L`'s way), a [net::connection](../../connection/README.md) as any other, and [listen](listen.md) a listener on
the server's side (`ssh -R`'s way) whose connections come here.

A client is a handle of one word: a copy is the same connection, shared by every session, forwarded connection and
request made over it, from any number of tasks and threads at once. Against Go, the host key is checked against the
user's known_hosts unless the program says otherwise (Go asks for a callback and has no default), the user's key
files and agent are used when no key is given (as `ssh` does), and a command's exit code other than 0 is a value of
[run_result](../run_result.md), not an error.

## Rules

- A client made by the default constructor holds none (`!c`), nor does a copy of one: `operator bool` works on it, and
  every other operation throws `std::logic_error` at the call, an async form before its task is made. So does
  [sftp::client::connect](../../sftp/client/connect.md) over it.
- [close](close.md) ends the connection at once: every session, forwarded connection and listener over it ends with
  `io::errc::closed`, as does every call after it; the server's disconnect or a failure end them the same way, with
  their error, which [wait](wait.md) gives.
- The connection's channels share it: a channel's data goes in packets of at most 32 KB within the window the peer
  gives, so a slow reader of one channel does not hold the others up.
- A key exchange starts again after `options::rekey_bytes` either way (1 GB) or `rekey_interval` (an hour), or when
  the server asks; the calls in progress wait for its end.
- The blocking forms run the work on the scheduler and wait for it, so they are for a thread, as
  [task::wait](../../../async/task/wait.md) is; a task awaits the `async_` forms. A blocking write to a channel is
  done on the calling thread when nothing stands before it (below).

## How it works

Every operation reaches the connection through the handle's one word, and its test for an empty handle is one
comparison of that word with null, on the word the call loads anyway. The throw is a call out of line, which an
operation on a handle that holds one never makes.

One task reads the connection and hands each packet on: a channel's data is copied into that channel's buffer, an
answer to the call that waits for it. The packets are opened and sealed in place, so the connection's buffers hold
each in the clear for a moment: a packet read is zeroed there once it is handled (handed to its channel or call, or
dropped), with its payload decompressed, and a compressed payload once it is sealed; the write buffer holds only
ciphertext. A block a buffer lets go is zeroed first, and the states of the `zlib@openssh.com` compressors are zeroed
before a key exchange's NEWKEYS replaces them and when the connection ends. A key exchange's own secrets (its
ephemeral private key and the shared secret K) are zeroed as soon as its keys are derived, or when the exchange is
broken off by a failure or the connection's end, never kept until the next exchange. The cost is one zeroing pass over
each packet's bytes after its use, besides its reading and opening.

What this does not cover is a channel's buffer: the data the program reads from a session's streams or a forwarded
connection stays in the buffer until later data overwrites it, a block the buffer lets go as it grows or empties is
not zeroed, and what is left is zeroed when the collector frees the channel. A stream read out once nothing more
comes for it (its end, the channel's close, the connection's end) is the exception: its block is zeroed and given
back by the read that empties it, or by the end itself when the stream was read out before it. The buffers are
unmanaged memory that the collector counts ([collector::statistics](../../../core/collector-statistics.md)'
`plain_bytes`): what a channel nobody reads holds until the sweep frees it, up to the window of 2 MiB a stream,
starts the collector's cycles as managed memory would, the count costing a few instructions a block the buffer takes
or gives back. Zeroing each piece as the program reads
it cost a download of 64 MiB twice its time when done under the channel's lock, for which the connection's reading
task then waits, and 10 to 20 % when the block read out was zeroed outside it; a session's data is the program's, as
a socket's bytes are. Nor are the compressors' windows zeroed while the connection lives: up to 64 KiB of the
payloads read and 96 KiB of those written since the last NEWKEYS, compression starting after the authentication. The
choice rests on that cost: zeroing the channel's buffer as it is read, which lifting it takes, becomes the rule once
it measures within the noise of the read, for instance with blocks that only the reader touches once read.

A blocking write to a channel (a session's [input](../session/input.md), a server session's
[output](../server_session/output.md) and [error_output](../server_session/error_output.md), the `write` of a
connection from [dial](dial.md) or [listen](listen.md)) is done on the calling thread when nothing stands before it:
no other write of the channel or of the connection in progress, no key exchange running, and the peer's window and
largest packet holding all the data. The packet is sealed and written there, what the socket does not take at once
waited for there, the connection's writes held meanwhile; any other write runs as a task on the scheduler and the
caller waits for it. A write of 64 bytes takes about 5.9 µs so, where the scheduler's way there and back took about
18 µs, within 4 % of Go's in the same run; uploads of 64 MiB in writes of 32 KB went from 1215 to 1802 MB/s under
aes128-gcm and from 716 to 1000 MB/s under chacha20-poly1305.

## Member types

| Type | Definition |
|---|---|
| [options](../client-options.md) | how a client connects and authenticates |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](client.md) | no connection |
| [connect, async_connect](connect.md) | a connection to a server, authenticated (static) |
| [run, async_run](run.md) | a command run, its output and how it ended |
| [open_session, async_open_session](open_session.md) | a new session |
| [dial, async_dial](dial.md) | a connection made by the server (direct-tcpip) |
| [listen, async_listen](listen.md) | a listener on the server's side (tcpip-forward) |
| [serve_socks5, async_serve_socks5](serve_socks5.md) | a SOCKS5 proxy whose connections the server makes: `ssh -D` |
| [keepalive, async_keepalive](keepalive.md) | whether the server still answers |
| [wait, async_wait](wait.md) | until the connection ends |
| [close](close.md) | ends the connection |

#### Observers

| Function | Description |
|---|---|
| [is_closed](is_closed.md) | whether the connection ended |
| [host_key](host_key.md) | the server's host key |
| [server_version](server_version.md) | the server's version line |
| [user](user.md) | the user authenticated |
| [operator bool](operator_bool.md) | whether there is a connection |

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
    srv.handle([](net::ssh::server_session s) { s.output().write("hello, " + s.user()); });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    async::go(srv.async_serve(l));

    net::ssh::client::options o;
    o.user = "ann";
    o.password = "secret";
    o.insecure_ignore_host_key = true;  // the server's key was made just now
    net::ssh::client c = net::ssh::client::connect(l.local_endpoint().to_string(), o);
    net::ssh::run_result r = c.run("whoami");
    println("{} ({})", r.out, r.status.code);
    if (auto done = c.close(); !done) println("{}", done.error().message());
    srv.close();
}
```

Output:

```text
hello, ann (0)
```

## See also

- [session](../session/README.md): a command, a shell or a subsystem with its streams
- [server](../server/README.md): the other side
- [known_hosts](../known_hosts/README.md), [private_key](../private_key/README.md), [agent](../agent/README.md)
- [net::ssh](../README.md)
