[sgcl](../README.md) › [time](README.md)

# sgcl::time tzdata

```cpp
#include <sgcl/time/tzdata.h>   // not part of <sgcl/time.h>

namespace sgcl::time {
    inline constexpr const char* tzdata_version;   // "2026f"
}
```

The tz database built into the program, Go's `time/tzdata`: a program that includes this header, in any one of its
files, carries every zone of the database in itself, and [zone::load](zone/load.md) finds them where the system has
none of its own — on Windows, which keeps no database, and in a container built with no `/usr/share/zoneinfo`.
[zone::available](zone/available.md) then lists its names, and [zone::local](zone/local.md) on Windows names the
zone the system is set to by the database's name and loads it from here. The system's database comes first where it
has the name, as in Go, so a system brought up to date after the program was built still wins; this one answers
what it does not have. `tzdata_version` is the release built in.

The database is that of the machine the library's data was generated on, read from its TZif files by
`tools/tz_tables.py`: 598 names, every link the zone of its target under its own name. A zone is kept as tzcode's
zic writes it in its slim form, the transitions up to where the rule of its footer gives the rest, the times as
differences in digits of six bits: about 150 KB of source, against 408 KB of Go's zip. A program that does not
include the header has none of it, whether it links `sgcl` static or shared: the database and the functions that
read it are objects of the archive beside the library, `sgcl_tables`, taken only by a program one of whose files
includes the header ([Building and linking](../core/config.md#building-and-linking)). On Windows a shared library
still holds the database and registers it at its load.

## Rules

- Include the header in any translation unit: the database is then known to the whole program from `main` on. The
  header registers it in the initialization of a global of its own, and C++ does not order the initialization of
  globals of different files: a zone asked during static initialization, by a global's initializer in another file,
  may come before it. [zone::load](zone/load.md) then fails for a name only this database has, and
  [zone::local](zone/local.md) is settled without it for the whole program: UTC when `TZ` names a zone only this
  database has, on every system; with `TZ` unset, on Windows the zone of the system's rule for the year, named by
  its POSIX TZ string. Zones are asked for from `main` on.
- A zone loaded from here is the same zone as the system's file of the same release: the same transitions, the
  same rule, the same abbreviations; its [name](zone/name.md) is the name loaded.
- A name is found here only as this database spells it, as in the system's: a case variant is an unknown zone, its
  message `unknown time zone "…"` with the name's control characters written as `\xHH`.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/time.h>
#include <sgcl/time/tzdata.h>

using namespace sgcl;

int main() {
    time::zone tokyo("Asia/Tokyo");
    time::datetime t = time::date(2026, 7, 1).at(12, 0, tokyo);
    println("{} {} {}", time::tzdata_version, t, tokyo.abbreviation_at(t));
}
```

Output:

```text
2026f 2026-07-01T12:00:00+09:00 JST
```

## See also

- [zone::load](zone/load.md)
- [zone::available](zone/available.md)
- [zone::local](zone/local.md)
- [zone::from_tzif](zone/from_tzif.md): a database of one's own
- [sgcl::time](README.md)
