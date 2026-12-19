[sgcl](../../README.md) › [encoding](../README.md) › [hex](../hex/README.md) › [dumper](README.md)

# sgcl::encoding::hex::dumper::dumper

```cpp
dumper() noexcept;                       // (1)
dumper(const dumper& other) noexcept;    // (2)
```

1. A dumper that holds no stream: `!d` is `true`; `operator bool` and `==` work on it, and every other operation
   throws `std::logic_error` at the call, an async form before its task is made. A dumper with a stream is made by
   [hex::dumper_to](../hex/dumper_to.md).
2. A handle of the stream `other` holds: the two are one dumper, and what one writes the other's `close()`
   ends.

## Parameters

| Parameter | Description |
|---|---|
| `other` | the dumper whose stream is shared |

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    encoding::hex::dumper none;
    println("{}", !none);

    io::buffer out;
    encoding::hex::dumper wire = encoding::hex::dumper_to(out);
    encoding::hex::dumper copy = wire;
    wire.write("h");
    copy.write("i");
    if (auto done = copy.close(); !done) println("{}", done.error().message());
    print(out.text());
    println("{}", wire.is_closed());
}
```

Output:

```text
true
00000000  68 69                                             |hi|
true
```

## See also

- [dumper_to](../hex/dumper_to.md): a dumper with a stream
- [operator==](operator_cmp.md): whether two handles share one stream
- [sgcl::encoding::hex::dumper](README.md)
