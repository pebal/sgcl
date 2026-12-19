[sgcl](../../../README.md) › [io](../../README.md) › [mixin](../README.md)

# sgcl::io::mixin::file_status\<D\>

```cpp
#include <sgcl/io/mixin/file_status.h>   // or <sgcl/io.h>

namespace sgcl::io::mixin {
    template<class D>
    class file_status;
}
```

`sgcl::io::mixin::file_status<D>` is the provider of [family::file_status](../../family/file_status.md), the family
of the structs that hold what a stat says about a file — its name, size, type, mode, owner and times, as fields:
[io::file_info](../../file_info/README.md), of the disk and of a file system, and
[net::sftp::file_info](../../../net/sftp/file_info/README.md), of an SFTP server. The struct declares the family in
its line, `using families = sgcl::families<io::family::file_status>;`, and [the family's
page](../../family/file_status.md) says how a function takes the local file's and the server's alike. What the mixin
carries is what the two write the same over their field `type`, an [io::file_type](../../file_type.md):
[is_regular](is_regular.md), [is_directory](is_directory.md) and [is_symlink](is_symlink.md); it declares nothing.

The fields stay the structs' own, as each fills them: the disk's has the count of links, the device and the inode,
the server's only what SFTP sends. A [directory_entry](../../directory_entry/README.md), an entry of a listing that
knows its type without a stat, is no member, nor are the [attributes](../../../net/sftp/attributes.md) a set_stat of
SFTP changes.

## Rules

- `D` names itself as the argument (`struct file_info : public mixin::file_status<file_info>`) and has the
  field `type`, of a type with the enumerators `regular`, `directory` and `symlink`, the family's contract; the
  line that declares the family is the struct's own.
- **Nothing protected.** The members are aggregates, built with braces by the program, which a protected
  constructor or destructor of a base would refuse. A member is built with designated initializers,
  `io::file_info{.name = ".", .type = io::file_type::directory}`, or with empty braces, as before; positional braces
  would name the base first.
- An empty base, with no state and nothing virtual: a member keeps its size and layout.
- **The families it looks at.** None: it calls the class's own members by name, whatever else the class declares.

## Template parameters

| Parameter | Description |
|---|---|
| `D` | The struct that carries the mixin and names itself as the argument. It has the field `type`. |

## Member functions

#### Observers

| Function | Description |
|---|---|
| [is_regular](is_regular.md) | checks whether the file is a regular file |
| [is_directory](is_directory.md) | checks whether the file is a directory |
| [is_symlink](is_symlink.md) | checks whether the file is a symbolic link |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

// An entry of the program's own listing: the field type, and the questions of
// a stat's type from the provider over it
struct entry : io::mixin::file_status<entry> {
    using families = sgcl::families<io::family::file_status>;

    string name;
    io::file_type type = io::file_type::regular;
};

int main() {
    entry photos;
    photos.name = "photos";
    photos.type = io::file_type::directory;
    entry notes;
    notes.name = "notes.txt";
    println("{} {} {}", photos.is_directory(), notes.is_regular(), notes.is_symlink());
}
```

Output:

```text
true true false
```

## See also

- [family::file_status](../../family/file_status.md): the family, what a function asks for to take either
- [io::file_info](../../file_info/README.md), [net::sftp::file_info](../../../net/sftp/file_info/README.md): the
  members
- [stat](../../stat.md), [lstat](../../lstat.md), [net::sftp::client::stat](../../../net/sftp/client/stat.md): what
  makes one
- [the mixins of io](../README.md)
