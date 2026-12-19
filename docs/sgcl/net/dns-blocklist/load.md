[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › [blocklist](README.md)

# sgcl::net::dns::blocklist::load, async_load

```cpp
static expected<blocklist, io::error> load(string_view path, const options& o = {});                    // (1)
static expected<blocklist, io::error> load(const vector<string>& paths, const options& o = {});         // (2)
static async::task<expected<blocklist, io::error>> async_load(string path, options o = {}) noexcept;    // (3)
static async::task<expected<blocklist, io::error>> async_load(vector<string> paths,                     // (4)
                                                              options o = {}) noexcept;
```

A list of files read as [parse](parse.md) reads a text: (1, 3) one; (2, 4) several made into one list. (1–2) read on
the calling thread; (3–4) on the blocking pool, for a task.

## Parameters

| Parameter | Description |
|---|---|
| `path` | a file |
| `paths` | the files |
| `o` | the action and the TTL |

## Return value

The list, or the first file's error.

## Complexity

Linear in the files' text.

## Exceptions

None.

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    io::write_file("hosts.txt", "0.0.0.0 ads.example.com\n");
    io::write_file("adguard.txt", "||tracker.example.net^\n");
    vector<string> files = {"hosts.txt", "adguard.txt"};
    auto b = net::dns::blocklist::load(files, {.blocked = net::dns::blocklist::action::nxdomain});
    println("{}", b->size());
    println("{}", net::dns::blocklist::load("missing.txt").error().is_not_found());
}
```

Output:

```text
2
true
```

## See also

- [parse](parse.md)
- [sgcl::net::dns::blocklist](README.md)
