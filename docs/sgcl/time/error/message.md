[sgcl](../../README.md) › [time](../README.md) › [error](README.md)

# sgcl::time::error::message

```cpp
string message() const noexcept;
```

The sentence that says why the input is not what it should be: `"a month from 01 to 12 expected"`,
`"unknown time zone \"Europe/Warsw\""`. It is also what `what()` of a `bad_expected_access<time::error>` says, the
exception a constructor of a literal throws.

The sentence was escaped once, when the error was made ([error](error.md)), and is given back as it was stored: in
the text from outside it quotes (a zone's name, a piece of the input), valid UTF-8 is kept as it is, and what a
terminal or a log would act on — the C0 controls, DEL, the C1 controls, U+2028 and U+2029, the controls of
bidirectional text — and bytes that are not UTF-8 are written as `\xHH`, each byte in two upper-case hex digits.

## Parameters

None.

## Return value

The sentence, as a `string`.

## Complexity

Constant: a copy of the string's word.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    println("{}", time::zone::load("Europe/Warsw").error().message());
    try {
        time::date day("2026-02-30");
    } catch (const std::exception& e) {
        println("{}", e.what());
    }
}
```

Output:

```text
unknown time zone "Europe/Warsw"
a day that the month has expected
```

## See also

- [offset](offset.md): where the reading stopped
- [sgcl::time::error](README.md)
