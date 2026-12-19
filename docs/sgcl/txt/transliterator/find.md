[sgcl](../../README.md) › [txt](../README.md) › [transliterator](README.md)

# sgcl::txt::transliterator::find

```cpp
static expected<transliterator, transform_error> find(const string& id);
```

A built-in transform by its ID: CLDR's (`Cyrillic-Latin`, `Latin-ASCII`, `Any-Accents`), also by its BCP 47 `-t-`
form (`und-Latn-t-und-cyrl`) and its scripts' codes (`Cyrl-Latn`); `Any-Latin`; the normalizations `NFD`, `NFC`,
`NFKD`, `NFKC`; `Lower`, `Upper`, `Title`, `Null`, `Remove` (a target alone stands for `Any-` and it). A compound is
IDs parted by `;`, each with a filter before it (`[:Greek:] Greek-Latin`) and its inverse after it in parentheses
(`NFD (NFC)`); a filter alone first is the whole compound's. Names are read without regard to case.

## How it works

A built-in transform's rules are compiled the first time any find reaches them and kept for the rest of the program
(behind a lock, a map of a few dozen); later finds of it share them. A compound is its steps' transforms in a list.

## Parameters

| Parameter | Description |
|---|---|
| `id` | the ID |

## Return value

The transform, or a [transform_error](../transform_error/README.md) whose offset is 0.

## Complexity

The first find of a built-in transform: linear in its rules (Han-Latin's are the longest, 165 KB); later finds:
constant a step.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/txt.h>

using namespace sgcl;

int main() {
    for (const char* id : {"cyrillic-latin", "und-Latn-t-und-cyrl", "[:Cyrillic:] Upper", "No-Such"}) {
        auto t = txt::transliterator::find(id);
        println("{}", t ? t->transform("Мир peace").value() : t.error().message());
    }
    return 0;
}
```

Output:

```text
Mir peace
Mir peace
МИР peace
no transform of the name No-Such
```

## See also

- [ids](ids.md), [from_rules](from_rules.md)
- [transliterator](README.md)
