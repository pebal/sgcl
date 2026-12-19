[sgcl](../../README.md) › [compress](../README.md) › [zip](../zip.md) › [archive](README.md)

# sgcl::compress::zip::archive::close

```cpp
expected<void, error> close() noexcept;
```

Closes the file the archive opened itself from a path ([open](open.md) of a path); a source given to `open` (a file,
an SFTP file, the program's) is the caller's to close, and an archive in memory has nothing to close. Whatever the
archive was made from, `close` also zeroes its copy of the options' [password](../zip-options.md), which the archive's
copies share: an encrypted entry read after it fails with `errc::io` and `io::errc::closed`, as a read of a closed
file does. `close` also lets go at once of the keys of every [reader](reader.md) of an encrypted entry still alive
(WinZip AES and ZipCrypto), a reader left in the middle of its entry included, and each such reader answers
`io::errc::closed` at its next read. A reader whose read runs on another thread while `close` runs ends that read with
its data or with `io::errc::closed`, and lets its keys go when the read ends: `close` never waits for a read. So no
read begun after `close` decrypts; a read under way when `close` runs (an `async_read` across its waits for the
source too) decrypts to its end and lets the keys go there, when it ends.

## How it works

The archive keeps a registry of weak pointers to its readers, one entry for each reader that made keys (none for an
entry that is not encrypted), pruned of the readers gone when its vector is full. An entry expires only when the
collector frees its reader, so the registry holds every reader made since the last collection, alive or dropped: at
most about twice the readers made and not yet collected at one time, linear in the readers made between
collections, and it keeps none of them alive. `close` goes through it and tries each reader's hold: a
reader not reading lets its keys go there, and one in the middle of a read lets them go itself when the read ends,
seeing the close. A read takes and gives back that hold, one atomic operation each way: a read of a 64 MiB WinZip
AES entry went from 1773 to 1736 MB/s with it.

## Parameters

None.

## Return value

Nothing, or the [error](../error/README.md) of the file's close (`errc::io`).

## Complexity

Linear in the registry: the readers of encrypted entries made since the last collection, alive or dropped.

## Exceptions

None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::mkdir_all("docs");
    io::write_file("docs/a.txt", "a");
    compress::zip::create("docs", "docs.zip");

    auto a = compress::zip::archive::open("docs.zip");
    println("{}", a->entries()[0].name);
    println("{}", a->close().has_value());
    io::remove_all("docs");
    io::remove("docs.zip");
}
```

Output:

```text
a.txt
true
```

## See also

- [open](open.md)
- [sgcl::compress::zip::archive](README.md)
