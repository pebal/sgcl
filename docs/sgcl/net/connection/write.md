[sgcl](../../README.md) › [net](../README.md) › [connection](README.md)

# sgcl::net::connection::write, async_write

```cpp
expected<size_t, io::error> write(span<const byte> data) const;                               // (1)
expected<size_t, io::error> write(string_view text) const;                                    // (2)
async::task<expected<size_t, io::error>> async_write(const slice<const byte>& data) const;    // (3)
async::task<expected<size_t, io::error>> async_write(const string& text) const;               // (4)
template<class T>
async::task<expected<size_t, io::error>> async_write(const T& text) const;                    // (5)
```

Writes all of the data to the connection, or fails: Go's `Conn.Write`. Two writes at once are taken one after the
other, so that a message written from each of two tasks lands whole; a write and a read run at once.

- (1, 3) The bytes of `data`; (1) writes them from the caller's memory, where they lie, with no copy, and keeps
  nothing of it once it returns.
- (2, 4) The bytes of `text`. (2) takes it as a [string_view](../../core/aliases.md), so every text whose view
  converts writes its bytes from where they lie, with no copy: a string or a piece of one, a `std::string`, a
  `std::string_view`, a literal, a `char*` or a character array read to its NUL, as std reads one into a view. A type
  with only an `as_string()`, which has no view, writes `c.write(x.as_string())`. (4) holds the string for as long
  as it runs.
- (5) A literal, a character array, a `std::string_view`, a text slice or a `std::string` given to the task form, its
  bytes as (4) writes them: it takes part only for those, where the conversions to a `string` and to bytes would tie.
  It holds a text slice as it is, with no copy (a piece of a string keeps the string alive in the task), and copies
  any other text once into a buffer the task holds: a `string`, or a managed buffer of bytes for a text longer than a
  `string` holds (4 GiB), so a text of any length is written.
- (1–2) On the calling thread, which waits on the [reactor](../../async/readable.md) while the socket is full. Not for
  a task on a worker, which awaits (3–5): where the call waits for the socket, a build with assertions says so
  ([The rules of net](../README.md#the-rules), 2); a call that finds the socket ready waits for nothing and is not
  asserted.
- (3–5) The same for a task, which holds no worker while it waits. (3) writes `data` from where it lies, with no
  copy: the slice holds its owner, which keeps the bytes alive in the task.

A write that starts after the write deadline, or would wait past it, fails ([set_write_deadline](set_write_deadline.md)).
A write to a pair in memory waits for the reads of the other end that take it: nothing is buffered.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes to write: (1) any contiguous bytes (an array on the stack, a `vector<byte>`, a `std::vector`, a slice); (3) a slice — a `vector<byte>` converts to it |
| `text` | the text to write |

## Return value

The number of bytes written, all of them; (1) answers 0 for an empty `data`, with nothing sent. Or the
[io::error](../../io/error/README.md), its operation `write` and its path the connection:

- `io::errc::closed` when the connection was closed before the call, or while it waited ([close](close.md)), or its
  writing half ended ([close_write](close_write.md)) on a pair in memory;
- `ETIMEDOUT` when the write deadline passed (`is_timeout()`);
- `EPIPE` when the peer closed, never a `SIGPIPE`;
- the `errno` of the socket otherwise (`ECONNRESET`).

A write that fails part way reports the error alone: how many bytes went out before it is lost, as in io, and the
connection is then of no use but to close. So does a write to a pair in memory that the other end read in part
before its deadline passed or the other end closed: the bytes it took stay taken, and the count is not returned,
where Go's `net.Pipe` returns it with the error.

## Complexity

Linear in the bytes written: one system call for each `INT_MAX` bytes (0x7ffff000 on Linux), the most one call is
given, when the socket takes them at once, and one more per wait for room.

## Exceptions

- (1–5) `std::logic_error` when the handle is empty (default-constructed); (3–5) throw it at the call, before a task
  is made.
- (1–2) `std::system_error` when the write has to wait and the thread of the reactor, or of the timers, which its
  first use starts, cannot be made.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net.h>

using namespace sgcl;

async::task<> show(net::listener l) {
    net::connection c = co_await l.async_accept();
    println("{}", (co_await c.async_read_all_text()).value());
    if (auto done = c.close(); !done) println("{}", done.error().message());
}

int main() {
    net::listener l = net::tcp::listen("127.0.0.1:0");
    auto server = async::spawn(show(l));
    net::connection c = net::tcp::connect(l.local_endpoint());

    vector<byte> bytes = {byte('a'), byte('b'), byte(' ')};
    println("{}", c.write(bytes).value());
    println("{}", c.write(string("string ")).value());
    println("{}", c.write("literal").value());
    c.close_write();
    server.wait();
    if (auto done = c.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
3
7
7
ab string literal
```

## See also

- [read, async_read](read.md): the other direction
- [read_from](read_from.md): a file written to the connection
- [close_write](close_write.md): the end of what this side writes
- [sgcl::net::connection](README.md)
