[sgcl](../../README.md) › [crypto](../README.md) › [age](../age.md) › [identity](README.md)

# sgcl::crypto::age::identity::to_secret_text

```cpp
secret_text to_secret_text() const;
```

The identity's text, `AGE-SECRET-KEY-1…` in upper-case Bech32, the line of a key file. It is a secret that is text,
so it comes as a [secret_text](../secret_text/README.md), written straight into storage of its exact size and never
into managed memory: the program reads it where it uses it, `as_string_view()` where text is read, `as_span()` where
bytes are ([parse](parse.md), a file's write). An SSH identity has no age text: its key file is OpenSSH's.

This call is the one way to the text, and its name says what comes back. The identity has no text form of its own,
the method through which `{}` prints a value and a log writes it, so it is neither printed nor logged as a value by
mistake: `println("{}", id)` and a log attribute of it do not compile.

## Parameters

None.

## Return value

The text, 74 bytes, in a `secret_text`.

## Complexity

Constant.

## Exceptions

`logic_error` for an SSH identity.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto id = crypto::age::identity::generate();
    auto text = id.to_secret_text();
    println("{} {}", text.size(), text.as_string_view().substr(0, 15));
}
```

Output:

```text
74 AGE-SECRET-KEY-
```

## See also

- [parse](parse.md): the other way
- [sgcl::crypto::age::identity](README.md)
