[sgcl](../../README.md) › [io](../README.md) › [simulated_disk](README.md)

# sgcl::io::simulated_disk::import

```cpp
expected<void, error> import(string_view real_dir, string_view at);
```

Copies a real directory's tree into the disk at `at`: its directories, files and symlinks, durable at once,
read with the system's own calls (never io's, which may be routed to this disk). For the fixtures a program needs:
certificates, configuration, data.

## Parameters

| Parameter | Description |
|---|---|
| `real_dir` | a directory of the real file system |
| `at` | where on the disk |

## Return value

Nothing, or the error of the first file that cannot be read; [errc::invalid_path](../errc.md) for a `real_dir` with a
NUL byte inside, refused before any call of the system (which would read the directory cut at the NUL), nothing
imported.

## Complexity

Linear in the tree's entries and bytes.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    string real = *io::make_temp_dir();
    io::write_file(io::path::join(real, "cert.pem"), "-----BEGIN-----");
    io::simulated_disk disk;
    disk.import(real, "/certs");
    io::remove_all(real);
    disk.install();
    println("{}", *io::read_text("/certs/cert.pem"));
}
```

Output:

```text
-----BEGIN-----
```

## See also

- [sgcl::io::simulated_disk](README.md)
