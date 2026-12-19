[sgcl](../../README.md) › [io](../README.md)

# sgcl::io::fs

```cpp
#include <sgcl/io/virtual_fs.h>   // or <sgcl/io.h>

namespace sgcl::io {
    class fs {
    public:
        using families = sgcl::families<family::file_system>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::io::fs` is a file system as a value, Go's `io/fs.FS`: whatever declares
[family::file_system](../family/file_system.md) and meets its contract, held as an [io::reader](../reader/README.md)
holds a stream — three words, a `tracked_ptr` of what keeps it, a pointer to it, and a table of its type's methods
made once per type, nothing virtual. The library has six: a directory of
the disk confined to it ([dir_fs](../dir_fs.md)), a tree in memory ([memory_fs](../memory_fs.md)), the files compiled
into the program ([embedded_fs](../embedded_fs.md)), a part of another ([sub](sub.md)), one over another
([overlay](../overlay.md)) and another seen through a hook that maps and authorizes each name
([mapped_fs](../mapped_fs.md)). A type of the program's or of another module's is one by its line and its methods: a
class with `stat`, `read_dir` and `read_file` and the line `using families = sgcl::families<io::family::file_system>;`,
made with `make_tracked` and given as a `tracked_ptr`, is one, and what takes an `io::fs` — a file server, the
templates of a site, a test without a disk — takes it.

A name in a file system is Go's `fs.ValidPath`: elements separated by `/`, none of them empty, `.` or `..`, no `/` at
either end, `.` the root. A name that is none is [errc::invalid_path](../errc.md), checked by the handle once per call
before the file system sees it: a name taken from a request — the path of a URL, an entry of an archive — cannot leave
the tree, whatever the file system is. A valid name longer than the system's `PATH_MAX` allows (1023 bytes on macOS,
4095 on Linux) or with an element over 255 bytes is `ENAMETOOLONG`, refused there too, before any system call or
lookup: every tree takes the names the disk's would. One without a method of writing refuses the writes with `EROFS`.
A name a call only reads is a [string_view](../../core/aliases.md), which every text converts to: a string or a piece
of one, a `std::string`, a literal, a `char*` or a `const char*`, each up to its NUL. The three texts a tree may keep
as given — [sub](sub.md)'s directory, [symlink](symlink.md)'s target, [open_file](open_file.md)'s name — are a
`const string&`: a string given is kept as the same object, any other text but a view is made a string once at the
call, and a `string_view` comes as the copy the call spells, `string(view)`.

What a file server needs — SFTP's and WebDAV's ([net::sftp::serve](../../net/sftp/serve.md),
[net::webdav::server](../../net/webdav/server/README.md)) — is here too: a client's path [resolved](resolve.md) within
the tree as a chroot, links read and made, files opened by handle ([fs_file](../fs_file/README.md)) and their
attributes set, a rename that does not replace, the space of the file system. A file system without one of these
answers as it can: `stat` for `lstat` where it has no links, `EINVAL` for `read_link`, the bytes of `read_file` behind
a handle opened for reading, `EROFS` for a change, `ENOTSUP` for `space`.

## Rules

- A value of the file system's object: the copies are the same file system, the three words copied; a move is a
  copy. An empty value — default-constructed, or made of a null pointer or an empty `unique_ptr` — holds none
  (`!f`): only [operator bool](operator_bool.md) and [==](operator_cmp.md) may be called on it. Every other call
  throws `std::logic_error` at the call, before any name is looked at.
- What is held ([the constructor](fs.md)): a file system given by `tracked_ptr` or `root_ptr` is held by it (a
  `tracked_ptr<const T>` too: every call of the value is const, as the contract's methods are); a
  `unique_ptr` from `make_tracked` given as a temporary is taken over; a temporary is copied into a managed object
  of its own. An lvalue of a plain object does not bind, a compile error: a file system of the program's is made
  with `make_tracked` and passed as a `tracked_ptr`. The library's six come as values already.
- The value's destructor zeroes the pointer to the object with a volatile store, so that a dead slot keeps nothing
  alive; the value is not trivially destructible. It may be a field, a capture or a task's parameter, since its
  owner holds the object; a cycle through it is collected. [==](operator_cmp.md) compares the file systems' objects.
  It is not a handle, so no `atomic<io::fs>` exists: a value shared atomically is held in a managed object behind
  `atomic<tracked_ptr<…>>`.
- What a tree holds of the system (a [dir_fs](../dir_fs.md)'s directory descriptor) is let go of at once by
  [close](close.md), for every copy of the value; without it, when the collector frees the tree. A closed dir_fs
  answers every later call `EBADF`; the value stays as it was.
- The methods of the library's file systems may be called from any thread; one of the program's is called as the
  program wrote it, through a `const` object.

## How it works

A value is three words: a `tracked_ptr` of what keeps the file system, a pointer to it and the table of its type's
methods, a constant made once per type. A call reaches the file system's own methods through the table, after its
names are checked: one indirect call, about 2 ns, noise beside the work of the call itself (an open, a stat, a
directory read). The test for an empty
value is one comparison of the table's address at the entry of each method; the throw is a call out of line, which
a value that holds a file system never makes.

A name is read where it lies, through the check and the table into the tree, and made a string only where a tree
needs one. A [dir_fs](../dir_fs.md) gives the system call a copy with the NUL it needs, on the stack up to 255 bytes,
past them in a plain string of the call; an [embedded_fs](../embedded_fs.md) searches its index by the view; a
[memory_fs](../memory_fs.md) looks each component up in place and, once the tree has a link, resolves the name into
one string of the call; a [sub](sub.md) joins it under its directory into one string of the call, which the base
reads. What keeps the name copies it: a dir_fs's [open](open.md), whose reader keeps one copy for its errors; a
[file_info](../file_info/README.md), whose name is a copy of the last element; a [mapped_fs](../mapped_fs.md), which
makes the string its hook takes once for each name; an error, made on the failure path.

## Member functions

| Function | Description |
|---|---|
| [(constructor)](fs.md) | no file system, or any that declares family::file_system |
| `(destructor)` | zeroes the pointer to the object |
| `operator=` | copies or moves the three words of another value |

#### Operations

The contract's ([family::file_system](../family/file_system.md)), each the tree's own.

| Function | Description |
|---|---|
| [stat](stat.md) | what the tree says of a name |
| [read_dir](read_dir.md) | the entries of a directory, sorted |
| [read_file](read_file.md) | a whole file as bytes |

#### Derived operations

The tree's own where it has them, answered by the value where it has not.

| Function | Description |
|---|---|
| [exists](exists.md) | checks whether something is at a name |
| [read_text](read_text.md) | a whole file as a string |
| [open](open.md) | a file as a reader |
| [write_file](write_file.md) | a whole file written, made or replaced |
| [mkdir](mkdir.md) | a directory made, with its permissions |
| [mkdir_all](mkdir_all.md) | a directory and its missing parents made |
| [remove](remove.md) | a file or an empty directory removed |
| [rename](rename.md) | a name moved, replacing or not what is at the new one |
| [resolve](resolve.md) | the name a client's path reaches, links followed within the tree |
| [lstat](lstat.md) | what the tree says of the name itself, a link's own |
| [read_link](read_link.md) | a link's target as stored |
| [symlink](symlink.md) | a symbolic link made |
| [link](link.md) | a second name of a file made |
| [open_file](open_file.md) | a file opened by handle, read and written at positions |
| [set_info](set_info.md) | the size, mode, owner or times of a name changed |
| [space](space.md) | the space of the file system |
| [sub](sub.md) | the tree under a directory as a file system of its own |
| [close](close.md) | what the tree holds of the system let go of at once |

#### Observers

| Function | Description |
|---|---|
| [operator bool](operator_bool.md) | checks whether the value holds a file system |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | checks whether two values hold the same file system |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

// Serves a page of whatever file system it is given
string page(const io::fs& site, string_view name) {
    auto text = site.read_text(name);
    return text ? *text : string("404 ") + text.error().message();
}

int main() {
    io::fs files = io::memory_fs();
    files.mkdir("docs").value();
    files.write_file("docs/index.html", "<h1>Hello</h1>").value();
    println("{}", page(files, "docs/index.html"));
    println("{}", page(files, "../etc/passwd"));
    println("{}", page(files.sub("docs"), "index.html"));
}
```

Output:

```text
<h1>Hello</h1>
404 read_file ../etc/passwd: invalid path
<h1>Hello</h1>
```

## See also

- [dir_fs](../dir_fs.md), [memory_fs](../memory_fs.md), [embedded_fs](../embedded_fs.md), [overlay](../overlay.md),
  [mapped_fs](../mapped_fs.md): the library's
- [fs_file](../fs_file/README.md): a file opened by handle
- [family::file_system](../family/file_system.md): what a file system of the program's declares and has
- [path::under](../path/under.md): a name joined to a directory of the disk, checked
