[sgcl](../../README.md) › [io](../README.md) › [writer](README.md)

# sgcl::io::writer::has_close

```cpp
bool has_close() const;
```

Checks whether the stream has a close of its own, `close` or `async_close` ([family::closer](../family/closer.md)):
whether [close](close.md) through the writer closes anything. The standard streams have none: `io::stdout` is
never closed by a writer.

## Parameters

None.

## Return value

`true` when the stream has `close` or `async_close`; `false` when it has neither.

## Complexity

Constant.

## Exceptions

`std::logic_error` when the writer is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

struct Sink {
    using families = sgcl::families<io::family::writer, io::family::closer>;

    expected<size_t, io::error> write(span<const byte> data) {
        return data.size();
    }

    expected<void, io::error> close() {
        return {};
    }
};

int main() {
    io::writer closable = make_tracked<Sink>();
    io::writer terminal = io::stdout;
    println("{} {}", closable.has_close(), terminal.has_close());
}
```

Output:

```text
true false
```

## See also

- [close, async_close](close.md)
- [sgcl::io::writer](README.md)
