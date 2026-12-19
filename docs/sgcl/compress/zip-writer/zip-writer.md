[sgcl](../../README.md) › [compress](../README.md) › [zip](../zip.md) › [writer](README.md)

# sgcl::compress::zip::writer::writer

```cpp
writer() noexcept = default;                        // (1)
explicit writer(const io::writer& out);             // (2)
writer(const io::writer& out, const options& o);    // (3)
writer(const writer& other) noexcept;               // (4), implicitly declared
writer(writer&& other) noexcept;                    // (5), implicitly declared
```

Constructs a writer of an archive into `out`. Nothing is written yet: the first entry's local header goes with its
`create`.

1. A writer that holds none: `!w`. `operator bool` and `==` work on it, and every other operation throws
   `std::logic_error` at the call, an async form before its task is made; it is given a writer by an assignment.
2. Entries deflated at level 6 unless an [entry](../zip-entry/README.md) given to [create](create.md) says another
   method; nothing encrypted.
3. With the [options](../zip-options.md): the method of [create](create.md)`(name)`, [add](add.md) and
   [add_file](add_file.md), the level of every method, and a password, with which every entry but a directory is
   encrypted as `o.encryption` says (WinZip AES, AE-2: a random salt an entry, its key made by PBKDF2-HMAC-SHA1 of
   1000 iterations). The password is copied into plain memory of the writer's own, and [close](close.md) zeroes it
   once the central directory is written, or the first error the writer keeps does. An encryption the writer does not
   write (`zip_crypto`: `errc::unsupported`; `none`, `other` with a password: `errc::invalid_argument`) is the error
   of the first entry, kept.
4. A handle of the same writer as `other`: one archive, its current entry and one error, shared.
5. The same; `other` keeps holding it, a move of the word being a copy.

## Parameters

| Parameter | Description |
|---|---|
| `out` | the writer the archive goes to: a file, a buffer, a socket; it is never asked to seek |
| `o` | the method, the level, the password and the encryption ([options](../zip-options.md)) |
| `other` | the handle whose writer this one shares |

## Complexity

Constant: one managed state is made.

## Exceptions

- (2–3) `std::invalid_argument` when `out` is an empty writer (default-constructed, or made of an empty stream or a
  null pointer); nothing is made.
- (1, 4–5) None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer archive;
    compress::zip::writer w(archive);
    if (auto done = w.close(); !done) println("{}", done.error().message());
    println("{} bytes", archive.size());  // an empty archive: the end record alone
}
```

Output:

```text
22 bytes
```

## See also

- [create](create.md)
- [sgcl::compress::zip::writer](README.md)
