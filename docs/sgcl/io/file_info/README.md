[sgcl](../../README.md) › [io](../README.md)

# sgcl::io::file_info

```cpp
#include <sgcl/io/fs.h>   // or <sgcl/io.h>

namespace sgcl::io {
    using file_time = std::chrono::time_point<std::chrono::system_clock, std::chrono::nanoseconds>;

    struct file_info : public mixin::file_status<file_info> {
        using families = sgcl::families<family::file_status>;
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`io::file_info` is what [stat](../stat.md) says about a path, Go's `fs.FileInfo` as a plain struct: the name, the size,
the type, the permissions, the times of the last modification and of the last access, and what Go keeps in `Sys()`:
the count of its names, its owner and its group, and the file's identity, its device and inode. [lstat](../lstat.md),
[file::stat](../file/stat.md) and [directory_entry::info](../directory_entry/info.md) return one too. `file_time`, the type
of `modified`, is the time of the system clock in nanoseconds, the resolution the file systems keep.

## Rules

- It is a value read once: a later change of the file is not seen in it.
- An aggregate with the base [mixin::file_status](../mixin/file_status/README.md): built with designated initializers,
  `io::file_info{.name = ".", .type = io::file_type::directory}`, or with empty braces, not positionally.

## Member objects

| Member | Description |
|---|---|
| `string name` | the last element of the path, as [path::base](../path/base.md) gives it |
| `uint64_t size` | the size in bytes; for a directory or a link, what the system reports; 0 by default |
| `file_type type` | the [file_type](../file_type.md); `file_type::unknown` by default |
| `permissions mode` | the [permissions](../permissions.md), the set-id and sticky bits included; `permissions::none` by default |
| `file_time modified` | the time of the last modification |
| `uint64_t links` | the hard links to the file, its names ([link](../link.md)); 0 by default |
| `uint32_t uid` | the owner ([chown](../chown.md)); 0 by default |
| `uint32_t gid` | the group; 0 by default |
| `file_time accessed` | the time of the last access (`st_atime`); as the file system keeps it (a volume mounted `noatime` keeps none new) |
| `uint64_t device` | the file system the file is on (`st_dev`); 0 by default and where the file system has none |
| `uint64_t inode` | the file's number on it (`st_ino`): with `device`, the file's identity — another file at the same path has another, as [follow](../follow.md) tells a rotation by; 0 by default |

## Member functions

#### From io::mixin::file_status

[mixin::file_status](../mixin/file_status/README.md): the questions of the file's type, over the field `type`; the
struct declares the family of the structs of a stat ([family::file_status](../family/file_status.md)) itself.

| Function | Description |
|---|---|
| [is_regular](../mixin/file_status/is_regular.md) | checks whether the file is a regular file |
| [is_directory](../mixin/file_status/is_directory.md) | checks whether the file is a directory |
| [is_symlink](../mixin/file_status/is_symlink.md) | checks whether the file is a symbolic link |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::write_file("photo.jpg", "not really a photo");
    io::chmod("photo.jpg", io::permissions(0640));
    if (auto info = io::stat("photo.jpg")) {
        println("{}: {} bytes, mode {:o}", info->name, info->size, unsigned(info->mode));
        auto age = std::chrono::system_clock::now() - info->modified;
        println("{}", age < std::chrono::minutes(1));
        io::rename("photo.jpg", "old.jpg");
        io::write_file("photo.jpg", "another");
        println("{}", io::stat("photo.jpg")->inode != info->inode);  // another file at the path
    }
}
```

Output:

```text
photo.jpg: 18 bytes, mode 640
true
true
```

## See also

- [stat](../stat.md), [lstat](../lstat.md): what makes one
- [set_modified](../set_modified.md): sets `modified`
- [directory_entry](../directory_entry/README.md): an entry of a listing
- [family::file_status](../family/file_status.md): the family, taken by `const req::declares<io::family::file_status> auto&`
