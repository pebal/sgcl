[sgcl](../../../README.md) › [net](../../README.md) › [http](../README.md) › [request](README.md)

# sgcl::net::http::request::accepts

```cpp
string accepts(std::initializer_list<string> offered) const;    // (1)
string accepts(const vector<string>& offered) const;            // (2)
```

Returns the best of the media types a handler can answer with for the request's `Accept` field, by RFC 9110 §12.5.1's
proactive negotiation: each offer is weighed by the most specific range of the field that matches it — the type and
subtype with the range's parameters, then without them, then `type/*`, then `*/*` — and the offer of the greatest
weight above `q=0` is chosen, the first offered among offers of equal weight. Go's standard library has no such
function.

- (1–2) `""` when the field takes none of the offers: the handler answers 406 Not Acceptable, or its default. A request
  without an `Accept` field takes the first offer.

## How it works

The fields named `Accept` are read in place as one list, at most 8 KiB of them and 64 ranges; a request whose fields
are longer is negotiated as one without the field. An element whose `q` is not a qvalue is dropped; `q` is the weight
wherever it stands among the parameters. Each range is split once, then each offer is matched against the ranges:
O(the field's bytes + ranges x offers), nothing allocated but the string returned (about 340 ns for a browser's field
and two offers).

## Parameters

| Parameter | Description |
|---|---|
| `offered` | the media types the handler can answer with, its preferred first; a type may carry parameters (`text/html;level=1`) |

## Return value

The chosen offer, as given; `""` when none is acceptable.

## Complexity

Linear in the field's bytes plus the ranges times the offers.

## Exceptions

None.

## Example

```cpp
#include <sgcl/io.h>
#include <sgcl/net/http.h>

using namespace sgcl;

int main() {
    for (const char* accept :
         {"text/html,application/xhtml+xml,*/*;q=0.8", "application/json", "image/png", ""}) {
        auto req = net::http::test_request("GET", "/report");
        if (*accept) {
            req.set_header("Accept", accept);
        }
        string type = req.accepts({"application/json", "text/html"});
        println("{:<45} -> {}", *accept ? accept : "(no field)",
                type.empty() ? string("406") : type);
    }
}
```

Output:

```text
text/html,application/xhtml+xml,*/*;q=0.8     -> text/html
application/json                              -> application/json
image/png                                     -> 406
(no field)                                    -> application/json
```

## See also

- [accepts_language](accepts_language.md): the language of the answer
- [response_writer::problem](../response_writer/problem.md): the XML or JSON form of a problem, chosen the same way
- [sgcl::net::http::request](README.md)
