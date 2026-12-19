[sgcl](../../README.md) › [compress](../README.md) › [error](README.md)

# sgcl::compress::error::message

```cpp
string message() const noexcept;
```

Returns the error as a sentence: `offset N: `, then the detail the format gave or the code's own words
(`"checksum mismatch"`), then, when a stream failed, `: ` and the stream's message —
`"offset 20: gzip: CRC-32 mismatch"`, `"offset 0: zip: entry a/b.txt: CRC-32 mismatch"`,
`"offset 512: input/output error: read: ..."`. An error that did not come from the data — a file that does not
open, cannot be made, written or closed, a failure of what a writer writes into, a mistake of the calls to a
writer, a name the archive does not hold, a limit the caller set on what is extracted — has no place: its message
is the words alone, `"zip: no entry none.txt"`, `"input/output error: open missing.zip: No such file or
directory"`.

The detail carries text from outside — an entry's name from the archive, a name the caller asked for — beside the
format's words, and goes into the sentence escaped: valid UTF-8 is kept as it is, so a name in any script stays
readable, and what a terminal or a log would act on — the C0 controls (an ESC, a CR, a LF), DEL, the C1 controls,
U+2028 and U+2029, the controls of bidirectional text — and bytes that are not UTF-8 are written as `\xHH`, each byte
in two upper-case hex digits: `"offset 61: zip: entry evil\x1B[2J\x0AFAKE: CRC-32 mismatch"`. A name cannot move the
cursor, clear a screen or forge a line of a log that prints the message. The stream's message after it is
[io::error](../../io/error/message.md)'s own, which escapes its path too.

## Parameters

None.

## Return value

The sentence, a new string.

## Complexity

Linear in the length of the sentence.

## Exceptions

None.

## Example

```cpp
#include <sgcl/compress.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto back = compress::zlib::decompress(compress::flate::compress("not zlib"));
    println("{}", back.error().message());

    io::buffer archive;
    compress::zip::writer w(archive);
    w.add("café.txt", string("x").as_span());
    if (auto done = w.close(); !done) println("{}", done.error().message());
    auto a = compress::zip::archive::from(archive.data());
    println("{}", a->read("café\x1b[2J.txt").error().message());  // a name with an ESC in it
}
```

Output:

```text
offset 0: zlib: not a deflate stream with a window of 32 KB or less
zip: no entry café\x1B[2J.txt
```

## See also

- [code](code.md), [offset](offset.md), [io_error](io_error.md): the parts of it
- [sgcl::compress::error](README.md)
