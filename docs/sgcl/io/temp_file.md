[sgcl](../README.md) › [io](README.md)

# sgcl::io::temp_file, async_temp_file

```cpp
#include <sgcl/io/file.h>   // or <sgcl/io.h>

namespace sgcl::io {
    expected<file, error> temp_file(string_view dir = {}, string_view pattern = "*");    // (1)
    async::task<expected<file, error>> async_temp_file(const string& dir = {},           // (2)
                                                       const string& pattern = "*")
        noexcept;
}
```

A new file in `dir` with a name from `pattern`, its last `*` replaced by ten random characters (digits and lower-case
letters), or the ten appended when there is no `*`: `"upload-*.tmp"` gives `upload-k3x9q0d2ma.tmp`. The file is
created with `exclusive` ([open_flags](open_flags.md)), so it is new, the names tried again on a collision; it is
opened for reading and writing, with the permissions `0600` (before the umask). The caller removes it. Go's
`os.CreateTemp`.

The pattern is one name in `dir`: one holding a path separator (`/`, on Windows `\` too), which would take the file out
of `dir` (`"../x*"`), or a NUL, at which the system would end the name, is refused before any name is made, as Go
refuses a separator; nothing is made. `..`, `.` and an empty pattern stay names in `dir` (`..k3x9q0d2ma`).

1. On the calling thread.
2. The same for a task, on the [blocking pool](../async/spawn_blocking.md), as [create](create.md).

## Parameters

| Parameter | Description |
|---|---|
| `dir` | the directory of the file; the system's temporary directory when empty, `$TMPDIR`, else `/tmp` ([temp_dir](temp_dir.md)) |
| `pattern` | the name, its last `*` replaced by the random characters; no separator, no NUL |

## Return value

The file, its [path](file/path.md) `dir` joined with the name, or the [error](error/README.md):
[errc::invalid_path](errc.md) for a `pattern` holding a separator or a NUL, its operation `temp_file` and its path
`pattern`, nothing made; the error of [open](open.md) (`is_not_found()` for a `dir` that is not there,
`is_permission()`, `ENAMETOOLONG` for a name longer than the system takes, 255 bytes on APFS with the ten
characters); after 10000 names that all exist, an error with the code `std::errc::file_exists`, its operation
`temp_file` and its path `pattern`.

## Complexity

As [open](open.md), once for each name tried: one, and more only when a name drawn exists already.

## Exceptions

- (1) `std::system_error` when `std::random_device`, which seeds the names on the first call of a thread, cannot
  give the seed.
- (2) None: the task's own exceptions are the task's.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::file upload = io::temp_file(".", "upload-*.tmp").value();
    println("{}", upload.path());
    upload.write("received");
    upload.rewind();
    println("{}", *upload.read_all_text());
    if (auto done = upload.close(); !done) println("{}", done.error().message());
    io::remove(upload.path());
}
```

Sample output:

```text
upload-k3x9q0d2ma.tmp
received
```

## See also

- [make_temp_dir](make_temp_dir.md): a new directory the same way
- [temp_dir](temp_dir.md): the system's temporary directory
- [remove](remove.md): what the caller does after
- [sgcl::io::file](file/README.md)
