[sgcl](../../README.md) › [io](../README.md) › [fs_file](README.md)

# sgcl::io::fs_file::sync

```cpp
expected<void, error> sync() const;
```

Puts what was written to the file on the medium (`fsync`), SFTP's `fsync@openssh.com`: a file of the disk survives a
crash of the machine after it. A file in memory has no medium: nothing to do.

## Parameters

None.

## Return value

Nothing, or the [error](../error/README.md): `EBADF` for a closed handle, the system's error of `fsync`.

## Complexity

One `fsync`, as long as the device takes; constant in memory.

## Exceptions

`std::logic_error` when the handle is empty (default-constructed).

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::fs dir = io::dir_fs(".").value();
    io::fs_file f = dir.open_file("journal.txt", {.write = true, .create = true}).value();
    f.write_at(string("entry\n").as_span(), 0).value();
    println("{}", bool(f.sync()));
    f.close().value();
    if (auto done = dir.close(); !done) println("{}", done.error().message());
}
```

Output:

```text
true
```

## See also

- [write_at, async_write_at](write_at.md), [close](close.md)
- [sgcl::io::fs_file](README.md)
