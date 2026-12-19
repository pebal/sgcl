[sgcl](../../README.md) › [io](../README.md) › [line_editor](README.md)

# sgcl::io::line_editor::read_line, async_read_line

```cpp
expected<optional<string>, error> read_line(string_view prompt = {});                                  // (1)
async::task<expected<optional<string>, error>> async_read_line(const string& prompt = {}) noexcept;    // (2)
```

Reads a line, edited: the prompt drawn (its own colours not counted), the keys taken until Enter, the line returned
without its end. A line that is not empty and is not the history's last goes into the history. `^D` on an empty line, or
the end of the input, is the end: an empty `optional`, as a [buffered_reader](../buffered_reader/read_line.md)'s
`read_line` gives it. `^C` gives up the line with `std::errc::interrupted` (`is_interrupted()`), the next read starting
afresh.

1. Waits on the calling thread.
2. The same in a task: over streams on the streams' own async forms; on the program's terminal on the
   [blocking pool](../../async/spawn_blocking.md), whose thread sets the terminal's modes.

## Parameters

| Parameter | Description |
|---|---|
| `prompt` | what stands before the line |

## Return value

The line, an empty `optional` at the end, or the [error](../error/README.md): `std::errc::interrupted` for `^C`, the
error of a stream's read or write.

## Complexity

Linear in the keys: a key that edits the line costs at most its length and the text the key brings (a paste, a yank, a completion), and a key's drawing measures and draws at
most four characters a column of the room (the terminal's columns less the prompt's and one for the cursor), whatever
the line's length.

## Exceptions

- (1) What a stream of the program's throws.
- (2) None.

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::buffer keys("count\x03" "sum 1 2\r");
    io::buffer screen;
    io::line_editor ed(keys, screen);
    auto first = ed.read_line("calc> ");
    println("{}", first.error().is_interrupted());
    println("{}", *ed.read_line("calc> ").value());
    println("{}", ed.read_line("calc> ").value().has_value());
}
```

Output:

```text
true
sum 1 2
false
```

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>

using namespace sgcl;

async::task<> repl(io::reader keys, io::writer screen) {
    io::line_editor ed(keys, screen);
    while (auto line = (co_await ed.async_read_line("> ")).value()) {
        println("ran {}", *line);
    }
}

int main() {
    io::buffer keys("one\rtwo\r");
    io::buffer screen;
    async::spawn(repl(keys, screen)).wait();
}
```

Output:

```text
ran one
ran two
```

## See also

- [history](history.md)
- [sgcl::io::line_editor](README.md)
