[sgcl](../../README.md) › [compress](../README.md) › [sevenzip](../sevenzip.md) › [archive](README.md)

# sgcl::compress::sevenzip::archive::close

```cpp
expected<void, error> close() noexcept;
```

Closes the file the archive opened itself from a path ([open](open.md) of a path); a source given to `open` (a file,
an SFTP file, the program's) is the caller's to close, and an archive in memory has nothing to close. Whatever the
archive was made from, `close` also zeroes its copy of the options' [password](../sevenzip-options.md) and every key
it keeps, which the archive's copies share: an encrypted entry read after it fails with `errc::io` and
`io::errc::closed`, as a read of a closed file does. `close` also lets go at once of the decoder of every reader of
an encrypted folder still alive, an entry's [reader](reader.md) or a [walk](walk.md), the folder's key with it, a
reader or walk left in the middle of its entry included; each answers `io::errc::closed` at its next read, and a
walk's later entries of encrypted folders do too. A read that runs on another thread while `close` runs ends with
its data or with `io::errc::closed`, and lets the decoder go when it ends: `close` never waits for a read. A walk's
step after the close makes no use of the keys made before it. So no read begun after `close` decrypts; a read under
way when `close` runs decrypts to its end and lets the decoder go there, when it ends.

## How it works

The archive keeps a registry of weak pointers to its readers and walks, one entry for each that made a decoder of
an encrypted folder, pruned of those gone when its vector is full. An entry expires only when the collector frees its
reader or walk, so the registry holds every one made since the last collection, alive or dropped: at most about
twice those made and not yet collected at one time, linear in the readers made between collections, and it keeps
none of them alive. `close` goes through it and tries each one's hold: a reader not reading lets
its decoder go there, and one in the middle of a read or a step lets it go itself when that ends, seeing the close.
A read takes and gives back that hold, one atomic operation each way.

## Parameters

None.

## Return value

Nothing, or the [error](../error/README.md) of the file's close (`errc::io`).

## Complexity

Linear in the registry: the readers and walks of encrypted folders made since the last collection, alive or
dropped.

## Exceptions

None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    {
        compress::sevenzip::writer w("docs.7z");
        w.add("a.txt", string("a").as_span());
        if (auto done = w.close(); !done) println("{}", done.error().message());
    }
    auto a = compress::sevenzip::archive::open("docs.7z");
    println("{}", a->entries()[0].name);
    println("{}", a->close().has_value());
    io::remove("docs.7z");
}
```

Output:

```text
a.txt
true
```

## See also

- [open](open.md)
- [sgcl::compress::sevenzip::archive](README.md)
