[sgcl](../../README.md) › [time](../README.md) › [zone](README.md)

# sgcl::time::zone::available

```cpp
static vector<string> available() noexcept;
```

The names of the zones of the system's tz database, sorted: every file of the database that starts with `TZif`,
leaving out the copies of the whole database for other uses (`posix/`, `right/`), `posixrules` and `localtime` —
598 names on this machine. Each of them [loads](load.md), spelled as here: a name the database does not list as
it is written is no zone of the system's. Go cannot list the zones.

A zone that is a link to another file of the database, as the databases of Linux spell their aliases (`Poland` to
`Europe/Warsaw`), is listed under its own name, the link's, beside the zone it leads to.

## How it works

The names of the database are listed once for the process, by the first `available` or [load](load.md): the files
under the first of the database's directories there is, `posix/` and `right/` left out, read from the directories
themselves and sorted; on macOS, 604 files in 21 directories, about 0.7 ms on a lightly loaded machine and up to
about 1.7 ms under load, as measured. Every call then reads the first four
bytes of each listed file, on the thread that asks, to keep the TZif files.

## Parameters

None.

## Return value

The names, sorted. Where the system has no database (Windows), the names of the one built in when the program
includes [sgcl/time/tzdata.h](../tzdata.md), and none without it.

## Complexity

Linear in the number of files of the database: one read of the start of each.

## Exceptions

None.

## Notes

The listing of a link under its own name is tested on a tree of links made by the tests on macOS, whose database
has none; on the database of a Linux system it has not been run yet.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    vector<string> names = time::zone::available();
    size_t loaded = 0;
    for (const string& name : names) {
        if (time::zone::load(name)) {
            ++loaded;
        }
    }
    println("{} {}", names.size() > 400, loaded == names.size());
}
```

Output:

```text
true true
```

## See also

- [load](load.md): a zone by its name
- [sgcl::time::zone](README.md)
