[sgcl](../../README.md) › [time](../README.md) › [zone](README.md)

# sgcl::time::zone::load

```cpp
static expected<zone, error> load(const string& name) noexcept;
```

A zone of the system's tz database by its name: `"Europe/Warsaw"`, `"America/New_York"`. It is read from the
system's database the first time: the first of `/usr/share/zoneinfo` (on macOS a link to `/var/db/timezone/zoneinfo`),
`/var/db/timezone/zoneinfo`, `/usr/share/lib/zoneinfo`, `/usr/lib/locale/TZ` and `/etc/zoneinfo` that exists is the
database, for loading and for [available](available.md) alike; the places after it are not read. It is read from
memory every time after: the zone is kept in the registry for the rest of the program, and the second `load` of a
name finds the first one's zone and reads nothing, from any thread. `"UTC"` is [utc](utc.md), read from nowhere.

A name is the database's own spelling, `"Europe/Warsaw"`: one the database does not list as it is written, a case
variant included, is an unknown zone on every file system, also on one that ignores case and would open Warsaw's
file for `"europe/warsaw"`. So the names that come from outside (a calendar's `TZID`, a setting) never make the
registry hold more zones than the database has names.

A name of the database is letters, digits, `/`, `_`, `-`, `+` and `.`, without `..`, without an empty part and
without a leading `/` or `.`: `load("../../etc/passwd")` is an error, not a read. The copy of the database under
`right/`, which counts leap seconds in its times, is not POSIX time, which a datetime is, and its names are
refused. A name the database does not list, or whose file is gone since the listing, is looked up in the database
built into the program when it includes
[sgcl/time/tzdata.h](../tzdata.md), by that database's own names, as Go's `time/tzdata` is after the system's: on
Windows, which has no such directory, the only one there is.

## How it works

The first `load` of a process (or the first [available](available.md)) lists the names of the system's database:
the files of the database, `posix/` and `right/` left out, sorted and kept for the process; on macOS, 604 names in
21 directories, that adds to the first load, once, about 0.7 ms on a lightly loaded machine and up to about 1.7 ms
under load, as measured. A name loaded
before is found in the registry and nothing is read. Any other name is looked up among the listed ones by a binary
search before a file is opened; only a name found there is read, its file checked whole and its zone kept.

## Parameters

| Parameter | Description |
|---|---|
| `name` | the name of the zone in the database, from a setting, the user, a file |

## Return value

The zone, or an [error](../error/README.md):

- `not a name of a time zone: "…"`: a name that is not one of the form above;
- `unknown time zone "…"`: a name the system's database does not list as it is written, nor the database built in;
- `time zone "…": ` and the system's message: a file that could not be read (a directory);
- `time zone "…": TZif: ` and why: a file that is not a TZif file, or not a whole one, with the byte of the file
  where the reading stopped ([from_tzif](from_tzif.md)).

The name in a message is the name given, its control characters, the controls of bidirectional text and the bytes
that are not UTF-8 written as `\xHH` (a newline `\x0A`), so a name from outside cannot break a log line or act
on a terminal.

## Complexity

The first load of a process: linear in the number of files of the database, for its listing. A name not loaded
before: logarithmic in the number of names, and linear in the size of the zone's file. A name loaded before: a
lookup of the name.

## Exceptions

None.

## Notes

A name the program itself writes is constructed, `time::zone warsaw("Europe/Warsaw")`
([constructor](zone.md)), and a wrong one throws; a name from outside is loaded, and its error is a value. A task
that loads a zone of the database for the first time blocks its worker for the read of a file of some kilobytes.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    for (const char* name : {"America/New_York", "Europe/Warsw", "europe/warsaw", "Europe/Warsaw\n",
                             "../../etc/passwd", "zone.tab"}) {
        auto z = time::zone::load(name);
        if (z) {
            println("{}", z->name());
        } else {
            println("{} (byte {})", z.error().message(), z.error().offset());
        }
    }
}
```

Output:

```text
America/New_York
unknown time zone "Europe/Warsw" (byte 0)
unknown time zone "europe/warsaw" (byte 0)
not a name of a time zone: "Europe/Warsaw\x0A" (byte 0)
not a name of a time zone: "../../etc/passwd" (byte 0)
time zone "zone.tab": TZif: not a TZif file (no "TZif" at the start) (byte 0)
```

## See also

- [(constructor)](zone.md): a name the program writes
- [available](available.md): the names there are
- [from_tzif](from_tzif.md): a zone from a database of one's own
- [tzdata.h](../tzdata.md): the database built in
- [sgcl::time::zone](README.md)
