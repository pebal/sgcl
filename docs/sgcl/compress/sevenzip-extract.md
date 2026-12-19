[sgcl](../README.md) › [compress](README.md) › [sevenzip](sevenzip.md)

# sgcl::compress::sevenzip::extract, async_extract

```cpp
#include <sgcl/compress/sevenzip.h>   // or <sgcl/compress.h>

namespace sgcl::compress::sevenzip {
    expected<void, error> extract(string_view archive_path, string_view directory,             // (1)
                                  const options& o = {});
    async::task<expected<void, error>> async_extract(string archive_path, string directory,    // (2)
                                                     options o = {}) noexcept;
}
```

Unpacks the archive under the directory, as `7zz x` does, in the archive's order with one decoder a folder. Of the
options it reads the password and the limits; the rest is the writer's.

It writes every entry under the directory, which it makes when it is not there: directories, files with their mode
(the archive's POSIX permission bits, 0644 when it has none; never setuid or setgid, since the owner is not restored)
and modification time, and symbolic links, made last, so that no file is written through a link the archive made.
Every entry is made under the directory with no link followed below it. Anti-items are passed over, and a file
already there is replaced (its name unlinked first, so that nothing is written through a link that was there).

- **What it refuses.** Every name is checked before anything is written: an absolute one, one with a `..` that
  climbs out, one with a `\`, or one that goes through a symbolic link of the same archive is
  `errc::insecure_path` (Go's `ErrInsecurePath`), and nothing is written. A link whose target leaves the directory
  (absolute, or climbing out from the link's own directory) is `errc::insecure_path` when it is reached. A link
  whose target goes through another symbolic link of the archive is `errc::insecure_path` once the files are
  written, and no link is made: the kernel follows such a link where the text does not go (`a` → `.` and then
  `t` → `a/..` make `t` the directory's parent, though each target alone stays inside). A link there already on an
  entry's way, or one a new link's target would leave the directory through, is `errc::insecure_path` too, and so
  is a target that climbs with `..` out of a part that is not a directory there (missing, or a file: a link made
  there later would decide where it goes). A link is never made over a directory there already (`errc::io`),
  and a symbolic link there already is never replaced by another one (`errc::insecure_path`); the same link again
  is kept. A name longer than the system's `PATH_MAX` is the system's `ENAMETOOLONG` (`errc::io`) when it is
  reached.
- **Too large.** Past `limit.max_size` of the files together (1 GiB by default: an archive comes from outside; 0:
  none) it is `errc::too_large`, and nothing is written. `limit.max_memory` (1 GiB by default) bounds each folder's
  decoders, the sum its coders take (an LZMA or LZMA2 dictionary, a PPMd model, BCJ2's buffers): every folder is
  held against it before anything is written, `errc::too_large` ("7z: a folder's decoders need more memory than the
  limit allows") and nothing written past it. The entries are then read with these limits, `max_size` bounding an
  entry's end in its folder (0: no bound there, the files' total holding it). `limit.max_entries` bounds the header
  as [open](sevenzip-archive/open.md) holds it.
- **Errors of the data** are those of reading: `errc::password_required`, `errc::wrong_password`, `errc::checksum`
  and the others.

1. Blocks the calling thread.
2. Returns a task that opens the archive as `async_open` does and writes the files on the
   [blocking pool](../async/spawn_blocking.md); the password's keys are made at the call, so the task holds no copy
   of the password.

- (1–2) The archive, once open, is closed before the call returns, or the task's work ends, on success and failure
  alike: its file and the keys made from the password are let go then, not at the collector's sweep. A failure of
  that close is not reported, the file having been only read.

## Parameters

| Parameter | Description |
|---|---|
| `archive_path` | the archive |
| `directory` | where it is unpacked; made when it is not there |
| `o` | the password and the limits ([options](sevenzip-options.md)) |

## Return value

Nothing, or the [error](error/README.md): a name or a link's target that would leave the directory or go through a
link (`errc::insecure_path`), the files past `max_size` or a folder's decoders past `max_memory`
(`errc::too_large`), the archive's own errors as
[open](sevenzip-archive/open.md) and the reads give them, a failure of the file system (`errc::io`).

## Complexity

Linear in the size of the archive's data.

## Exceptions

- (1) What the writes of the files throw; their errors are returned.
- (2) None: the task carries what it throws.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    {
        // an archive from outside: a link out of the directory, then a file
        compress::sevenzip::writer w("upload.7z");
        w.add("etc", string("../../etc").as_span(), {.symlink = true});
        w.add("readme.txt", string("hi\n").as_span());
        if (auto done = w.close(); !done) println("{}", done.error().message());
    }
    auto done = compress::sevenzip::extract("upload.7z", "incoming");
    println("{}", done.error().message());
    println("{}", io::exists("incoming/readme.txt"));
    io::remove_all("incoming");
    io::remove("upload.7z");
}
```

Output:

```text
7z: a link's target leaves the directory: etc
false
```

## See also

- [create](sevenzip-create.md): the other way
- [archive](sevenzip-archive/README.md): entries one by one
- [sgcl::compress::sevenzip](sevenzip.md)
