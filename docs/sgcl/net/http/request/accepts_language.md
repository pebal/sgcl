[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [request](README.md)

# sgcl::net::http::request::accepts_language

```cpp
string accepts_language(const vector<string>& offered) const;
```

Returns the one language tag of the offers that the request's `Accept-Language` field chooses by RFC 4647 §3.4's
lookup: the field's ranges are taken by weight, the heaviest first (a range of `q=0` never), and each is matched
exactly with a tag of the offers, then shortened by its last subtag and matched again, until one matches or nothing is
left; a single-letter subtag goes with the one after it. `*` is skipped. A range never widens: `en` does not take
`en-GB` (that is [accepts_languages](accepts_languages.md)'s filtering). Tags are compared without regard to case.

`""` when no range matches: the caller's default, as §3.4.1 has it. A request without the field takes the first offer.

## How it works

The fields named `Accept-Language` are read in place as one list, at most 8 KiB and 64 ranges (longer: as no field);
the ranges are ordered by weight with equal ones in their order, and each is shortened in place. O(the field's bytes +
ranges x subtags x offers); nothing allocated but the string returned.

## Parameters

| Parameter | Description |
|---|---|
| `offered` | the language tags the program has, its preferred first |

## Return value

The chosen offer, as given; `""` when no range matches.

## Complexity

Linear in the field's bytes plus the ranges times their subtags times the offers.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    vector<string> offered = {"en", "fr-FR", "zh-Hant"};
    for (const char* field :
         {"fr-CH, fr;q=0.9, en;q=0.8", "zh-Hant-CN-x-private1", "de, *;q=0.5", "fr"}) {
        auto req = net::http::test_request("GET", "/");
        req.set_header("Accept-Language", field);
        string tag = req.accepts_language(offered);
        println("{:<26} -> {}", field, tag.empty() ? string("(the default)") : tag);
    }
}
```

Output:

```text
fr-CH, fr;q=0.9, en;q=0.8  -> en
zh-Hant-CN-x-private1      -> zh-Hant
de, *;q=0.5                -> (the default)
fr                         -> (the default)
```

## See also

- [accepts_languages](accepts_languages.md): every acceptable tag, by filtering
- [accepts](accepts.md): the media type
- [sgcl::net::http::request](README.md)
