[sgcl](../README.md) › [compress](README.md) › [zip](zip.md)

# sgcl::compress::zip::extract, async_extract

```cpp
#include <sgcl/compress/zip.h>   // or <sgcl/compress.h>

namespace sgcl::compress::zip {
    expected<void, error> extract(string_view archive_path, string_view directory,             // (1)
                                  const options& o = {});
    async::task<expected<void, error>> async_extract(string archive_path, string directory,    // (2)
                                                     options o = {}) noexcept;
}
```

Unpacks the archive under the directory, as `unzip` does: `zip::extract("site.zip", "site")`.

**Every name is checked before anything is written**: an entry, or a link's target, that would leave the directory
(the rule of [io::path::is_local](../io/path/README.md), [is_local](zip-entry/is_local.md)) is `errc::insecure_path`, and
nothing is written. Every link's target is read and checked in that first round too. So is a name or a link's
target that goes through a symbolic link of the same archive, in whatever order the archive lists them: the kernel
follows such a link where the text does not go (`a` → `.` and then `t` → `a/..` make `t` the directory's parent,
though each target alone stays inside). So is a total size past the options' `max_size` (`errc::too_large`), 1 GiB
unless set, as `decompress` has it, since an archive comes from outside, and more entries than the options'
`max_entries` (`errc::too_large`, a million unless set). An entry whose decoder would take more than the options'
`max_memory` (an LZMA dictionary, an xz or zstd window; 1 GiB unless set) is refused when it is read, before the
memory is taken.

Then the directory and what the archive holds: directories, files with their mode and time, and symbolic links, made
last, their targets kept inside. The mode is kept without setuid and setgid: the owner is not restored, the files
belong to the user who unpacks. Every entry is made under the directory with no link followed below it: a link there
already on an entry's way is `errc::insecure_path` (the entries before it are written), and so is a new symbolic link
whose target would leave the directory through a link there already. A symbolic link's target may not climb with `..`
out of a part that is not a directory there (missing, or a file): a link made there later would decide where it goes;
a link is never made over a directory there already (`errc::io`, the system's `EEXIST`); and a symbolic link there
already is never replaced by another one (`errc::insecure_path`: a link made before may go through it), while the
same link again is kept. A name longer than the system's `PATH_MAX` is the system's `ENAMETOOLONG` (`errc::io`) when
it is reached. A file there already is replaced (its name unlinked first, so that nothing is written through a link
that was there). An encrypted entry needs the options' `password` (`errc::password_required`, found
before anything is written); a wrong one is `errc::wrong_password`, and the files written before it stay.

1. Blocks the calling thread.
2. Returns a task that runs the work on the [blocking pool](../async/spawn_blocking.md).

- (1–2) The archive, once open, is closed before the call returns, or the task's work ends, on success and failure
  alike: its file is let go then, not at the collector's sweep. A failure of that close is not reported, the file
  having been only read. The keys an encrypted entry's reader derives are zeroed when its file is written, however
  that ends.

## Parameters

| Parameter | Description |
|---|---|
| `archive_path` | the archive |
| `directory` | where it is unpacked; made when it is not there |
| `o` | `max_size` and `max_entries`, the bounds on the files' bytes together and on the entries, `max_memory`, the bound on an entry's decoder, and `password` ([options](zip-options.md)) |

## Return value

Nothing, or the [error](error/README.md): a name or a link's target that would leave the directory or go through a
link (`errc::insecure_path`), the files past `max_size` or the entries past `max_entries` (`errc::too_large`), the archive's own errors as the [archive](zip-archive/README.md) gives them, a failure of
the file system (`errc::io`).

## Complexity

Linear in the size of the files.

## Exceptions

- (1) What the reads and writes of the files throw; their errors are returned.
- (2) None: the task carries what it throws.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    // an archive from outside, with a link that points out of the directory
    io::writer file = *io::create("upload.zip");
    compress::zip::writer w(file);
    w.add("readme.txt", string("hi\n").as_span());
    compress::zip::entry link;
    link.name = "etc";
    link.symlink = true;
    w.create(link)->write("../../etc");
    if (auto done = w.close(); !done) println("{}", done.error().message());
    if (auto done = file.close(); !done) println("{}", done.error().message());

    auto done = compress::zip::extract("upload.zip", "incoming");
    println("{}", done.error().message());
    println("{}", io::exists("incoming/readme.txt"));
    io::remove("upload.zip");
}
```

Output:

```text
zip: a link's target leaves the directory: etc
false
```

## See also

- [create](zip-create.md): the other way
- [archive](zip-archive/README.md): entries one by one
- `tests/compress/files.cpp`: tested both ways against Info-ZIP's `zip` and `unzip`
- [sgcl::compress::zip](zip.md)
