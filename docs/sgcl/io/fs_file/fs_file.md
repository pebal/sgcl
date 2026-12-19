[sgcl](../../README.md) › [io](../README.md) › [fs_file](README.md)

# sgcl::io::fs_file::fs_file

```cpp
fs_file() noexcept;
```

Makes a handle that holds no file: `!f`. [operator bool](operator_bool.md) and `==` work on it, and every other
operation throws `std::logic_error` at the call, an async form before its task is made; it is given a file by an
assignment. An open file is made by [fs::open_file](../fs/open_file.md); the copies of a handle are the same open file.

## Parameters

None.

## Complexity

Constant.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <stdexcept>

using namespace sgcl;

int main() {
    io::fs_file none;
    println("{}", bool(none));
    try {
        none.stat();
    } catch (const std::logic_error& e) {
        println("{}", e.what());
    }

    io::fs tree = io::memory_fs();
    none = tree.open_file("notes.txt", {.write = true, .create = true}).value();
    println("{} {}", bool(none), none.stat().value().size);
}
```

Output:

```text
false
sgcl::io::fs_file: an operation on an empty handle (default-constructed)
true 0
```

## See also

- [fs::open_file](../fs/open_file.md)
- [sgcl::io::fs_file](README.md)
