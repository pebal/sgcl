[sgcl](../../README.md) › [net](../README.md) › [connection](README.md)

# sgcl::net::connection::send_descriptors, async_send_descriptors

```cpp
expected<size_t, io::error> send_descriptors(span<const byte> data, span<const int> fds) const;    // (1)
async::task<expected<size_t, io::error>> async_send_descriptors(const slice<const byte>& data,     // (2)
                                                                span<const int> fds) const;
```

Passes descriptors to the process at the other end of a unix-domain connection (`SCM_RIGHTS`): the bytes of `data`
with the descriptors `fds` — a file's ([io::file::fd](../../io/file/fd.md)), a socket's ([fd](fd.md)), a pipe's end —
which the receiver gets as descriptors of its own, the same open files, their positions shared; the sender's stay its
own. Go's `UnixConn.WriteMsgUnix` with `syscall.UnixRights`. A stream carries descriptors with bytes only, so `data`
is not empty; the descriptors go in the first message, and the rest of the bytes, if it took part of them, as a write
sends them. The connection's write is taken as a [write](write.md) takes it, its write deadline holds.

1. On the calling thread, which waits while the socket is full; the bytes and the descriptors are read where they lie,
   so any contiguous memory passes, a `std::array` or a buffer on the stack, with no copy. Not for a task on a worker,
   which awaits (2): where the call waits for the socket, a build with assertions says so
   ([The rules of net](../README.md#the-rules), 2); a call that finds the socket ready waits for nothing and is not
   asserted.
2. The same for a task, waiting on the [reactor](../../async/readable.md). The task holds `data`, a slice that keeps
   its owner, until it ends, and copies `fds` before it starts: the array they came from may go before the task runs.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes, not empty |
| `fds` | the descriptors, 1 to 253: an array, a `vector<int>`, a `std::array` |

## Return value

The bytes written, the size of `data`. Or the [error](../../io/error/README.md), its operation `send_descriptors`:
`EINVAL` for empty bytes, no descriptor or more than 253, `EBADF` for a descriptor that is not open,
`EOPNOTSUPP` for a TCP or TLS connection or one in memory, `io::errc::closed` for a closed one.

## Complexity

One `sendmsg`, linear in the bytes.

## Exceptions

- (1–2) `std::logic_error` when the handle is empty (default-constructed); (2) throws it at the call, before a task
  is made.
- (1) `std::system_error` when a blocking wait of the reactor has to make its thread and cannot.
- (2) The task's own exceptions are the task's.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::listener l = net::unix_domain::listen("pass.sock");
    net::connection a = net::unix_domain::connect("pass.sock");
    net::connection b = l.accept();
    io::write_file("shared.txt", "one open file, two processes");
    io::file f = io::open("shared.txt").value();
    int fds[] = {f.fd()};
    a.send_descriptors(string("here").as_span(), fds).value();
    vector<byte> buffer(16);
    net::connection::received got = b.receive_descriptors(buffer).value();
    println("{} bytes, {} file", got.size, got.files.size());
    println("{}", got.files[0].read_all_text().value());
    if (auto done = l.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
4 bytes, 1 file
one open file, two processes
```

## See also

- [receive_descriptors](receive_descriptors.md): the other side
- [fd](fd.md): a socket's descriptor
- [unix_domain](../unix_domain/README.md): the connections that carry descriptors
- [sgcl::net::connection](README.md)
