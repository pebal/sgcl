[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [request](README.md)

# sgcl::net::http::request::accepts_languages

```cpp
vector<string> accepts_languages(const vector<string>& offered) const;
```

Returns the offered language tags the request's `Accept-Language` field takes, by RFC 4647 §3.3.1's basic filtering,
which is HTTP's matching (RFC 9110 §12.5.4): a range matches a tag it equals or begins up to a `-` (`en` takes `en-GB`),
and `*` matches any. Each tag is weighed by the `q` of the longest range that matches it; the acceptable ones (`q`
above 0) come heaviest first, equal ones in the offers' order. A request without the field takes every offer, in
their order. Where one language is wanted, [accepts_language](accepts_language.md)'s lookup chooses it.

## How it works

The fields are read in place as one list, at most 8 KiB and 64 ranges (longer: as no field), and at most the first 256
offers are weighed. O(the field's bytes + ranges x offers); one vector allocated for the result.

## Parameters

| Parameter | Description |
|---|---|
| `offered` | the language tags the program has; the first 256 are weighed |

## Return value

The acceptable tags as given, heaviest first; empty when none is acceptable.

## Complexity

Linear in the field's bytes plus the ranges times the offers.

## Exceptions

None.

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    auto req = net::http::test_request("GET", "/");
    req.set_header("Accept-Language", "en;q=0.8, de-AT, fr;q=0");
    for (const string& tag : req.accepts_languages({"fr-FR", "en-GB", "de-AT", "en-US", "de"})) {
        println("{}", tag);
    }
}
```

Output:

```text
de-AT
en-GB
en-US
```

## See also

- [accepts_language](accepts_language.md): one tag, by lookup
- [sgcl::net::http::request](README.md)
