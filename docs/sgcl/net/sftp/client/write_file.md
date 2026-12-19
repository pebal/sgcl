[sgcl](../../../README.md) › [net](../../README.md) › [sftp](../README.md) › [client](README.md)

# sgcl::net::sftp::client::write_file, async_write_file

```cpp
expected<void, io::error> write_file(const string& path, span<const byte> data,                              // (1)
                                     io::permissions p = io::permissions(0666)) const;
expected<void, io::error> write_file(const string& path,                                                     // (2)
                                     const req::declares<family::text> auto& text,
                                     io::permissions p = io::permissions(0666)) const;
template<class B, class E> requires req::declares<B, family::text>
expected<void, io::error> write_file(const string& path, const expected<B, E>& text,                         // (3)
                                     io::permissions p = io::permissions(0666)) const;
expected<void, io::error> write_file(const string& path, string_view text,                                   // (4)
                                     io::permissions p = io::permissions(0666)) const;
async::task<expected<void, io::error>> async_write_file(const string& path, slice<const byte> data,          // (5)
                                                        io::permissions p = io::permissions(0666)) const;
async::task<expected<void, io::error>> async_write_file(const string& path,                                  // (6)
                                                        const req::declares<family::text> auto& text,
                                                        io::permissions p = io::permissions(0666)) const;
template<class B, class E> requires req::declares<B, family::text>
async::task<expected<void, io::error>> async_write_file(const string& path,                                  // (7)
                                                        const expected<B, E>& text,
                                                        io::permissions p = io::permissions(0666)) const;
async::task<expected<void, io::error>> async_write_file(const string& path, string_view text,                // (8)
                                                        io::permissions p = io::permissions(0666)) const;
```

The remote file at `path` made, or emptied, with `data` or the bytes of `text`, as
[io::write_file](../../../io/write_file.md) writes a local one: opened, written in requests of the server's largest
write kept in flight together, closed.

- (1) `data` is any contiguous memory, a buffer on the stack, a `vector<byte>`, an `array<byte, N>`, a slice of
  bytes: read where it lies for the call, which waits for the writes, with no copy.
- (5) `data` is a slice with its owner, held by the task until it ends, with no copy: a member of
  [family::bytes](../../../core/family/bytes.md) whose `as_slice()` is its own converts to it as it is, a
  `vector<byte>`; a member without one (an `array<byte, N>`, an `inplace_vector<byte, N>`, a class with `as_span()`
  alone) is copied into a slice of its own by a construction spelled at the call, `slice<const byte>(a)`.
- (2, 6) Text kept as it is: a member of [family::text](../../../core/family/text.md), a
  [string](../../../core/string/README.md) or a slice of one with no copy, a text class of the program through a
  string it builds.
- (3, 7) An [expected](../../../core/expected/README.md) of such a text, passed whole
  (`fs.write_file(path, io::read_text(p))`), taken as its value: written as (2, 6) write it, with no `*` at the call;
  without a value, `bad_expected_access<E>` with the error's message, at the call, (7) before a task is made. An
  expected of a `std::string` goes to (4, 8), as its value does.
- (4, 8) Any other text, a literal, a `string_view` or a `std::string`, copied into a `string` at the call.
- (1–4) On a thread, as [task::wait](../../../async/task/wait.md) is.
- (5–8) In a task, which holds no worker while it waits.

## Parameters

| Parameter | Description |
|---|---|
| `path` | the file's path on the server |
| `data` | its new content: (1) read for the call, (5) held with its owner until the task ends |
| `text` | its new content as text, its bytes written: (2, 6) held with its owner until the call or the task ends, (3, 7) an expected of such a text, its value written as (2, 6) write it |
| `p` | the permissions of a file made |

## Return value

Nothing. Or the server's status as an [io::error](../../../io/error/README.md): `is_not_found()` for no such file, `is_permission()` for a refusal, `ENOTSUP` for an operation the server does not have, `net::errc::sftp_failure` for any other failure (the server's message after the path), `io::errc::closed` once the session ended; what was written before an error stays.

## Complexity

Linear in the size of `data` or `text`.

## Exceptions

- (1–8) `std::logic_error` when the handle is empty (default-constructed); (5–8) throw it at the call, before a task
  is made.
- (1–4) `std::system_error` when the wait starts the scheduler and a worker's thread cannot be started.
- (3, 7) `bad_expected_access<E>` with the error's message when `text` holds no value, at the call, (7) before a task
  is made.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/sftp.h>
#include <sgcl/net/ssh.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    io::mkdir_all("files");  // the directory the server serves
    net::ssh::server srv;
    srv.host_keys = {net::ssh::private_key::generate()};
    srv.check_password = [](const string& user, string_view password) {
        return password == "secret";
    };
    srv.handle([](net::ssh::server_session s) {
        if (s.subsystem() == "sftp") {
            net::sftp::serve(s, "files");
        }
    });
    net::listener l = net::tcp::listen("127.0.0.1:0");
    async::go(srv.async_serve(l));

    net::ssh::client::options o;
    o.user = "ann";
    o.password = "secret";
    o.insecure_ignore_host_key = true;  // the server's key was made just now
    net::sftp::client fs = net::sftp::client::connect(l.local_endpoint().to_string(), o);
    fs.write_file("/hello.txt", "Hello, SFTP");
    println("{}", fs.read_text("/hello.txt").value());
    srv.close();
}
```

Output:

```text
Hello, SFTP
```

## See also

- [read_file](read_file.md)
- [upload](upload.md)
- [create](create.md)
- [sgcl::net::sftp::client](README.md)
