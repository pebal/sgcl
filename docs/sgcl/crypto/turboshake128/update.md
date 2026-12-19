[sgcl](../../README.md) › [crypto](../README.md) › [turboshake128](README.md)

# sgcl::crypto::turboshake128::update

```cpp
void update(span<const byte> data);
```

Absorbs the bytes of `data`, after everything absorbed before: input fed in pieces of any length gives the output of
the whole. A text goes in through its `as_span()` (a `string`, a [secret_text](../secret_text/README.md)), a literal
through a `string` of it. The first [read](read.md) closes the input; an `update` after it is a broken contract.

## Parameters

| Parameter | Description |
|---|---|
| `data` | the bytes to absorb |

## Return value

None.

## Complexity

Linear in `data.size()`.

## Exceptions

`invalid_argument` after the first read.

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    crypto::turboshake128 x;
    x.update(string("The quick brown fox ").as_span());
    x.update(string("jumps over the lazy dog").as_span());
    println("{}",
            x.read(32) == crypto::turboshake128::of(
                              string("The quick brown fox jumps over the lazy dog").as_span(), 32));
}
```

Output:

```text
true
```

## See also

- [read](read.md): the output
- [of](of.md): the one-shot form
- [sgcl::crypto::turboshake128](README.md)
