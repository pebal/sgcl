[sgcl](../README.md) › [compress](README.md) › [tar](tar.md)

# sgcl::compress::tar::extract, async_extract

```cpp
#include <sgcl/compress/tar.h>   // or <sgcl/compress.h>

namespace sgcl::compress::tar {
    expected<void, error> extract(string_view archive_path, string_view directory,             // (1)
                                  const options& o = {});
    async::task<expected<void, error>> async_extract(string archive_path, string directory,    // (2)
                                                     options o = {}) noexcept;
}
```

Unpacks the archive under the directory, as `tar -x` does: `tar::extract("site.tar.gz", "site")`. gzip, xz,
bzip2, zstd and lz4 around the archive are read by its first bytes, whatever its name, and to their end: the checksum
at the end of each format (gzip's and bzip2's CRC, xz's check, zstd's XXH64, lz4's XXH32) is what finds a byte changed
in a file's data, so a stream that fails it is an error even after the archive's last entry.

**Every name is checked before anything is written**: an entry, or a link's target, that would leave the directory
(the rule of [io::path::is_local](../io/path/README.md), [is_local](tar-entry/is_local.md)) is `errc::insecure_path`,
and nothing is written. So is a link's target that goes through a symbolic link of the same archive, in whatever
order the archive lists them: the kernel follows such a link where the text does not go (`a` → `.` and then `t` →
`a/..` make `t` the directory's parent, though each target alone stays inside); so is a hard link to a symbolic link,
and a name that goes through a symbolic link of the archive, listed before the name or after it. So is a total size
past the options' `max_size` (`errc::too_large`), 1 GiB unless set, as the module's [limits](limits.md) have it for
`decompress`: `tar -x` has no bound, this one has, since an archive comes from outside; more entries than the
options' `max_entries` (`errc::too_large`, a million unless set); and a symbolic link's target of more than 4096
bytes (`errc::too_large`), as zip's and 7z's. The archive file is opened once and read twice from that open file,
once for the checks and once for the data, and the second reading is checked again: a file changed between the two
readings writes nothing the checks would refuse.

Then the directory and what the archive holds: directories (made with at least `rwx` for the owner), files with their
mode and time, and symbolic and hard links, made last, so that no file is written through a link the archive made.
The mode is kept without setuid and setgid (a directory keeps its sticky bit): the owner is not restored, the files
belong to the user who unpacks, and a set-id file from outside would run as that user, root among them. Every entry
is made under the directory with no link followed below it: a link there already on an entry's way is
`errc::insecure_path` (the entries before it are written), and so is a new symbolic link whose target would leave the
directory through a link there already, a former extraction's among them. A symbolic link's target may not climb with
`..` out of a part that is not a directory there (missing, or a file): a link made there later would decide where it
goes; a link is never made over a directory there already (`errc::io`, the system's `EEXIST`); and a symbolic link
there already is never replaced by another one (`errc::insecure_path`: a link made before may go through it), while
the same link again is kept. A name longer than the system's `PATH_MAX` is the system's `ENAMETOOLONG` (`errc::io`)
when it is reached, as it was when the whole path was opened. A device or a fifo is left out, as Go's tools leave
them; a file there already is replaced (its name unlinked first, so that nothing is written through a hard or a
symbolic link that was there).

1. Blocks the calling thread.
2. Returns a task that runs the work on the [blocking pool](../async/spawn_blocking.md).

- (1–2) The archive, once open, is closed before the call returns, or the task's work ends, on success and failure
  alike: its file is let go then, not at the collector's sweep. A failure of that close is not reported, the file
  having been only read.

## Parameters

| Parameter | Description |
|---|---|
| `archive_path` | the archive: `.tar`, or with gzip, xz, bzip2, zstd or lz4 around it |
| `directory` | where it is unpacked; made when it is not there |
| `o` | `max_size` and `max_entries`, the bounds on the files' bytes together and on the entries ([options](tar-options.md)) |

## Return value

Nothing, or the [error](error/README.md): a name that would leave the directory or go through a link
(`errc::insecure_path`), the files past `max_size`, the entries past `max_entries` or a link's target past 4096 bytes
(`errc::too_large`), the archive's own errors as the [reader](tar-reader/README.md) gives them, a failure of the file
system (`errc::io`).

## Complexity

Linear in the size of the archive, read twice.

## Exceptions

- (1) What the reads and writes of the files throw; their errors are returned.
- (2) None: the task carries what it throws.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/core.h>
#include <sgcl/io.h>

#include <string>
#include <string_view>

using namespace sgcl;

// A ustar header as another tool may write it ('0' a file, '2' a symbolic link)
std::string header(const std::string& name, char type, const std::string& link, size_t size) {
    std::string h(512, '\0');
    auto octal = [&](size_t at, size_t digits, uint64_t v) {
        for (size_t i : range(digits)) {
            h[at + digits - 1 - i] = char('0' + (v >> (3 * i) & 7));
        }
    };
    h.replace(0, name.size(), name);
    octal(100, 7, 0644);
    octal(108, 7, 0);
    octal(116, 7, 0);
    octal(124, 11, size);
    octal(136, 11, 0);
    h[156] = type;
    h.replace(157, link.size(), link);
    h.replace(257, 8, std::string("ustar\0" "00", 8));
    h.replace(148, 8, 8, ' ');
    unsigned sum = 0;
    for (unsigned char c : h) {
        sum += c;
    }
    octal(148, 6, sum);
    h[154] = '\0';
    return h;
}

int main() {
    // an archive from outside: a -> ".", t -> "a/.." (on disk the directory's parent),
    // then t/evil.sh; tar::writer would not write t, nor a name through it
    std::string tar = header("readme.txt", '0', "", 3) + "hi\n" + std::string(509, '\0');
    tar += header("a", '2', ".", 0) + header("t", '2', "a/..", 0);
    tar += header("t/evil.sh", '0', "", 3) + "rm\n" + std::string(509, '\0');
    tar += std::string(1024, '\0');
    io::writer file = *io::create("upload.tar");
    file.write(std::string_view(tar));
    if (auto done = file.close(); !done) println("{}", done.error().message());

    auto done = compress::tar::extract("upload.tar", "incoming");
    println("{}", done.error().message());
    println("{} {}", io::exists("incoming/readme.txt"), io::exists("evil.sh"));
    io::remove("upload.tar");
}
```

Output:

```text
tar: an entry's name goes through a symbolic link of the archive: t/evil.sh
false false
```

## See also

- [create](tar-create.md): the other way
- [reader](tar-reader/README.md): an archive entry by entry
- `tests/compress/files.cpp`: tested both ways against bsdtar
- [sgcl::compress::tar](tar.md)
