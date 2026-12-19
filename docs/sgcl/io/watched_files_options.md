[sgcl](../README.md) › [io](README.md)

# sgcl::io::watched_files_options

```cpp
#include <sgcl/io/text_files.h>   // or <sgcl/io.h>

namespace sgcl::io {
    struct watched_files_options {
        text_files_options limits;
        duration coalesce = duration(std::chrono::milliseconds(100));
        function<void(const error&)> on_error;
    };
}
```

**Requires [box](../core/box/README.md) outside a stack or a managed object.**

How [watch_text_files](watch_text_files.md) keeps the files current: the limits of each reading, how long the changes
are gathered before the files are read again, and what is told of a reading that fails.

## Member objects

| Field | Description |
|---|---|
| `limits` | the most files and bytes of each reading ([text_files_options](text_files_options.md)) |
| `coalesce` | the changes within it read once (an editor's save is several); 100 ms by default |
| `on_error` | called with the error of a later reading that fails (the first one's is returned by [watch_text_files](watch_text_files.md)), by its reading task on a worker thread of the library's scheduler, until the work ends (the stop, the watch's close or its collection); kept by the watch, so a callback that holds what holds the watch is a cycle the collector takes; empty: the error written to stderr |

## Example

```cpp
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    io::watched_files_options o;
    o.coalesce = duration(std::chrono::milliseconds(20));
    o.on_error = [](const io::error& e) { println("not read: {}", e.message()); };
    println("{} files at most, {} ms", o.limits.max_files, o.coalesce.milliseconds());
    return 0;
}
```

Output:

```text
4096 files at most, 20 ms
```

## See also

- [watch_text_files](watch_text_files.md)
- [sgcl::io](README.md)
