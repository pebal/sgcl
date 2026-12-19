[sgcl](../../README.md) › [time](../README.md) › [zone](README.md)

# sgcl::time::zone::local

```cpp
static zone local() noexcept;
```

The zone of this computer:

- the `TZ` variable of the environment, if it is set: a name of the database (`":Europe/Warsaw"`,
  `"Europe/Warsaw"`), a path to a TZif file (named for its place in the database when it lies in one, `"Local"`
  otherwise), or a POSIX TZ string; empty means UTC, and so does one that names nothing;
- else the zone `/etc/localtime` is, named for the file of the database it links to, or `"Local"` when it is not
  a link into the database;
- on Windows, the zone the system is set to: its id (`"Central European Standard Time"`) is mapped to the
  database's name by CLDR's windowsZones (`"Europe/Warsaw"`) and [loaded](load.md), which finds it when the
  program includes [sgcl/time/tzdata.h](../tzdata.md); without that, the zone of the rule the system has for
  this year, as a POSIX TZ string (`<+01>-1<+02>-2,M3.5.0/2:00,M10.5.0/3:00`) and named by it;
- else UTC.

It is settled once, the first time it is asked for, as Go settles `time.Local`, and kept for the rest of the
program: a later change of `TZ` changes nothing. Its [name](name.md) is the database's, `"Europe/Warsaw"`, where
Go's `time.Local` is named `"Local"`. Asked first during static initialization, by a global's initializer in a file
of the program, it may be settled before [sgcl/time/tzdata.h](../tzdata.md) has registered its database, and is
then settled without it for the whole program: ask for it from `main` on.

## Parameters

None.

## Return value

The local zone.

## Complexity

Constant after the first call; the first reads the environment and a file.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/time.h>

using namespace sgcl;

int main() {
    time::zone here = time::zone::local();
    auto t = time::date(2026, 7, 1).at(12, 0, here);
    println("{} {} {}", here.name(), here.abbreviation_at(t), here.offset_at(t));
}
```

## See also

- [load](load.md): a zone by its name
- [tzdata.h](../tzdata.md): the database built in
- [sgcl::time::zone](README.md)
