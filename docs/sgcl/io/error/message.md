[sgcl](../../README.md) › [io](../README.md) › [error](README.md)

# sgcl::io::error::message

```cpp
string message() const noexcept;
```

Returns the error as a text for a person, as Go's `*PathError` prints: the operation, a space and the path when
there is one, `: `, and what the code says, `open log.txt: No such file or directory`. The text of a code of the
system is the platform's (`strerror`); the text of an [errc](../errc.md) is the module's. Without an operation the
text begins with the path, `notes.txt: invalid path`; without both, it is what the code says alone.

The operation and the path go in escaped: valid UTF-8 is kept as it is, so a name in any script stays readable
(`open naïve.txt: No such file or directory`), and what a terminal or a log would act on — the C0 controls (a CR, a
LF, an ESC), DEL, the C1 controls, U+2028 and U+2029, the controls of bidirectional text — and bytes that are not
UTF-8 are written as `\xHH`, each byte in two upper-case hex digits, so that a path a peer chose cannot put a line
end or a terminal's escape into a log. The message is one line. [path](path.md) gives the path's bytes as they were
given.

## Parameters

None.

## Return value

The text, made at the call.

## Complexity

Linear in the length of the text: one pass over the operation and the path, the text made once at its size.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    println("{}", io::open("config.toml").error().message());
    println("{}", io::error(io::errc::closed, "read").message());
    println("{}", io::error(io::errc::invalid_path, "", "notes.txt").message());
    println("{}", io::error(io::errc::line_too_long, "").message());
    println("{}", io::error(io::errc::invalid_path, "open", "a\nb\x1b").message());
}
```

Output:

```text
open config.toml: No such file or directory
read: stream closed
notes.txt: invalid path
line too long
open a\x0Ab\x1B: invalid path
```

## See also

- [code](code.md), [op](op.md), [path](path.md): the parts of the text
- [sgcl::io::error](README.md)
