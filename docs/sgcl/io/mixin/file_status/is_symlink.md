[sgcl](../../../README.md) › [io](../../README.md) › [mixin](../README.md) › [file_status](README.md)

# sgcl::io::mixin::file_status\<D\>::is_symlink

```cpp
bool is_symlink() const noexcept;
```

Checks whether the file is a symbolic link: whether the field `type` is `file_type::symlink`, of an
[io::file_info](../../file_info/README.md) of the disk or of a file system and of a
[net::sftp::file_info](../../../net/sftp/file_info/README.md) of a server alike.

Only a stat that does not follow the link reports one: [io::lstat](../../lstat.md) and
[net::sftp::client::lstat](../../../net/sftp/client/lstat.md); [io::stat](../../stat.md) and
[net::sftp::client::stat](../../../net/sftp/client/stat.md) follow it.

## Parameters

None.

## Return value

`true` when `type` is `file_type::symlink`.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::mkdir("dir");
    io::write_file("file", "x");
    io::symlink("file", "link");
    for (const char* p : {"dir", "file", "link"}) {
        if (auto info = io::lstat(p)) {
            println("{}: {}", p, info->is_symlink());
        }
    }
}
```

Output:

```text
dir: false
file: false
link: true
```

The same question of a file on an SFTP server:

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
    fs.write_file("/a.txt", "x");
    fs.symlink("a.txt", "/l");
    println("{} {}", fs.lstat("/l")->is_symlink(), fs.stat("/l")->is_symlink());
    srv.close();
}
```

Output:

```text
true false
```

## See also

- [is_regular](is_regular.md), [is_directory](is_directory.md): the other two types asked for
- [file_type](../../file_type.md): every type
- [sgcl::io::mixin::file_status\<D\>](README.md)
