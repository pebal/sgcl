[sgcl](../../README.md) › [office](../README.md) › [error](README.md)

# sgcl::office::error::message

```cpp
string message() const;
```

The whole error as one sentence: the [part](part.md), the [cell](cell.md), a colon and the words —
`"xl/worksheets/sheet2.xml B17: a shared string index past the table"`. An error with no words has its reason's
own (`"corrupt data"`, `"a limit of the reading passed"`), one with no place only the words.

The part, the cell and the words may carry text from the file — an entry's name, a sheet's, a cipher's identifier —
and go into the sentence escaped: valid UTF-8 is kept as it is, and what a terminal or a log would act on — the C0
controls, DEL, the C1 controls, U+2028 and U+2029, the controls of bidirectional text — and bytes that are not UTF-8
are written as `\xHH`, each byte in two upper-case hex digits. [part](part.md) and [cell](cell.md) give the text as
it was found.

## Parameters

None.

## Return value

The message.

## Complexity

Linear in the lengths of the part, the cell and the words.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/office.h>

using namespace sgcl;

int main() {
    using r = office::error::reason;
    println(office::error(r::corrupt, "content.xml", "", "").message());
    println(office::error(r::limit_exceeded, "", "", "").message());
    println(office::error(r::unsupported, "block 3", "", "the codec lz4 is not read").message());
    println(office::error(r::corrupt, "a\x1B[2Jb.xml", "", "").message());
}
```

Output:

```text
content.xml: corrupt data
a limit of the reading passed
block 3: the codec lz4 is not read
a\x1B[2Jb.xml: corrupt data
```

## See also

- [why](why.md)
- [sgcl::office::error](README.md)
