[sgcl](../README.md) › [io](README.md)

# sgcl::io::dir_fs

```cpp
#include <sgcl/io/virtual_fs.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<fs, error> dir_fs(string_view root) noexcept;
}
```

Returns the disk under a directory as a [file system](fs/README.md), confined to it, Go's `os.DirFS` with `os.Root`'s
confinement: a name never leaves the root, by its text (the handle refuses `..` and the rest) or by a symbolic link
(each call resolves what of its path exists and refuses with [errc::insecure_path](errc.md) a path that ends outside the
root's own resolved path). A link inside the root is followed. `write_file` opens the last element of its name
without following it, and follows a link there only to a file that exists under the root: a dangling link is
`insecure_path`, since the file it would make is not there to be resolved, and `open` would make it wherever the link
points. The root is resolved now: a link to a directory is that directory. A link made between the check and the call
by another process is the race of every shared disk; a server of untrusted names over a tree others write keeps the
tree its own. The file servers ([net::sftp::serve](../net/sftp/serve.md), [net::webdav::server](../net/webdav/server/README.md))
see the tree stricter still: their calls follow no link at all, on a name's way or at its end
([errc::insecure_path](errc.md)), and a link is followed only by the walk of a client's path ([fs::resolve](fs/resolve.md)),
within the tree.

## How it works

The root's directory is opened when the file system is made, and its descriptor is held until [fs::close](fs/close.md),
or, without it, until the collector frees the tree after the last copy of the value goes: every name is opened relative
to it, with no walk of the root's own path a call. Each call counts itself on the root for its whole length, one atomic
increment and one decrement shared by the threads that use the tree, so that a close meanwhile leaves the descriptor to
the end of the calls in progress; after the close every call answers `EBADF`. A call opens its name with no link
followed anywhere on its way — on macOS one call with `O_NOFOLLOW_ANY` or `AT_SYMLINK_NOFOLLOW_ANY` (`stat`, `lstat`,
`open_file` one system call), elsewhere an `openat` walk with `O_NOFOLLOW`, an `openat` a level — and the call itself
(`fstatat`, `unlinkat`, `renameat`, …) on the last element's directory. A name that meets a link is then resolved
(`realpath`), checked to stay under the root and opened again; a link met that second time was made meanwhile, and
refused.

Costs: a call on a name without links is one to a few system calls, whatever its depth on macOS, one a level
elsewhere; a name with a link on its way adds a `realpath`. The name is read where it lies and copied for the system
calls, with the NUL they need, on the stack up to 255 bytes, past them in a plain string of the call; a name with a
link on its way is also joined under the root into a string of the call, for its `realpath`. Beyond these, a string
of it is made only where it is kept: by [open](fs/open.md)'s reader, whose errors name the file, as a `file_info`'s
name (its last element) and in an error. A name longer than a name may be (`PATH_MAX`, `NAME_MAX`) is refused before
any system call.

## Parameters

| Parameter | Description |
|---|---|
| `root` | the directory |

## Return value

The file system, or the [error](error/README.md), its operation `dir_fs`: `ENOENT`, `ENOTDIR`, `EACCES`; `ENOTSUP`
while a [simulated disk](simulated_disk/README.md) is in use, whose tree a dir_fs does not reach.

## Complexity

Constant: the root resolved, checked and opened. Each call of the file system is linear in its name's elements at
most.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::mkdir_all("public/css");
    io::write_file("public/index.html", "<h1>Home</h1>");
    io::write_file("secret.txt", "no");
    io::symlink("../secret.txt", "public/leak");
    io::fs site = io::dir_fs("public").value();
    println("{}", site.read_text("index.html").value());
    println("{}", site.read_text("leak").error().message());
    println("{}", site.read_text("../secret.txt").error().message());
    if (auto done = site.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
<h1>Home</h1>
read_file leak: insecure path
read_file ../secret.txt: invalid path
```

## See also

- [fs](fs/README.md): the file system as a value
- [fs::close](fs/close.md): the root's descriptor let go of at once
- [dir_fs](dir_fs.md), [memory_fs](memory_fs.md), [embedded_fs](embedded_fs.md), [overlay](overlay.md),
  [mapped_fs](mapped_fs.md)
- [path::under](path/under.md)
