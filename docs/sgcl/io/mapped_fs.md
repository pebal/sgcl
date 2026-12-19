[sgcl](../README.md) › [io](README.md)

# sgcl::io::mapped_fs

```cpp
#include <sgcl/io/virtual_fs.h>   // or <sgcl/io.h>

namespace sgcl::io {
    fs mapped_fs(const fs& base, function<decision<string>(fs_op op, const string& name)> hook);
}
```

Returns the file system `base` seen through a hook of the program: every name a call takes goes to the hook first,
with the [operation](fs_op.md) it is taken for, and the hook's [decision](../core/decision/README.md) says what
happens. `allow()` passes the name as it is; `deny(reason)` refuses the call with `EACCES`, the reason in the error's
path; `replace(name)` gives the base another name, which is checked as a valid name again (an invalid one is
[errc::invalid_path](errc.md), never used). It is the per-user mapping of a file server — each user's names under
`home/<user>`, a shared area read but not written — and the authorization of each operation, in one function: the
mapping first, then whether the operation is allowed on what it maps to. The library never maps a name by itself: a
hook that allows everything is the base as it is.

The hook runs once for each name of a call (both names of a rename, `rename_from` and `rename_to`; both of a link),
never on its own result; [close](fs/close.md) takes no name and closes the base without the hook. A hook that throws
refuses the call (`EACCES`, the exception's text in the error's path). A [read_dir](fs/read_dir.md) lists the
directory the hook gave, its entries named as the caller asked. Called from whatever thread calls the file system: a
server's session thread for each request, so it returns quickly and never blocks.

## How it works

The base is called with no link followed on the way of a name or at its end — a link there is
[errc::insecure_path](errc.md) — so that a link cannot carry a call past the mapping into what the hook would not have
given. Links are followed only by [fs::resolve](fs/resolve.md): the path is cleaned as text (a `..` takes the element
before it, link or not), mapped once (`fs_op::stat`), then walked in the base below the root the hook mapped it under —
the base's root for `allow`, for `replace` the replacement with the name taken off its end — with every link followed
there and never out of it: an absolute target from that root, a `..` stopping at it. Its result is the caller's name,
which each later call maps again with its own operation, so a link that leads into a denied area makes that call
denied. A replacement that does not end with the name (a rename to another place) is resolved as the cleaned name, no
link followed.

Costs: one hook call a name, given the name as a string made of it once for the hook ([open_file](fs/open_file.md)'s
the string it was given), and the base's own call; [resolve](fs/resolve.md) one hook call and one walk of the base,
linear in the path's length. The handle holds the base and the hook in one managed object.

A tree per user that needs no rule is a [dir_fs](dir_fs.md) of the user's directory, or [fs::sub](fs/sub.md) of a
shared tree: no hook to call.

## Parameters

| Parameter | Description |
|---|---|
| `base` | the file system seen through the hook |
| `hook` | called with the operation and the caller's name; gives `allow()`, `deny(reason)` or `replace(name)` |

## Return value

The file system.

## Complexity

Constant.

## Exceptions

- `std::invalid_argument` when `base` is an empty fs (default-constructed); nothing is made.
- What the copy of `hook` throws.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

io::fs home_of(const io::fs& base, const string& user) {
    return io::mapped_fs(base, [user](io::fs_op op, const string& name) {
        if (name == "shared" || name.starts_with("shared/")) {
            return op == io::fs_op::write ? decision<string>::deny("read-only area")
                                          : decision<string>::allow();
        }
        return decision<string>::replace(io::path::join({"home", user, name}));
    });
}

int main() {
    io::fs base = io::memory_fs();
    base.mkdir_all("home/ann").value();
    base.mkdir_all("shared").value();
    base.write_file("shared/rules.txt", "be kind").value();

    io::fs ann = home_of(base, "ann");
    ann.write_file("notes.txt", "mine").value();
    println("{}", base.read_text("home/ann/notes.txt").value());
    println("{}", ann.read_text("shared/rules.txt").value());
    println("{}", ann.write_file("shared/rules.txt", "x").error().message());
}
```

Output:

```text
mine
be kind
write_file read-only area: Permission denied
```

## See also

- [fs_op](fs_op.md): the operations the hook is asked for
- [net::sftp::server_options](../net/sftp/server_options.md)`::authorize`: the same mapping inside an SFTP server
- [fs::sub](fs/sub.md), [overlay](overlay.md): the other views of a tree
- [decision](../core/decision/README.md)
