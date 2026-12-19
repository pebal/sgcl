[sgcl](../../README.md) › [net](../README.md) › [dns](../dns/README.md) › record

# sgcl::net::dns::record

```cpp
#include <sgcl/net/dns.h>   // or <sgcl/net.h>

namespace sgcl::net {
    struct dns {
        struct record {
            string name;
            dns::type type = dns::type::a;
            uint32_t ttl = 3600;
            string data;

            static expected<record, io::error> parse(string_view line);
            string to_string() const;

            friend bool operator==(const record&, const record&) noexcept = default;
        };
    };
}
```

**Requires [box](../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::dns::record` is a resource record in the words of a master file: its owner's name, its
[type](../dns-type.md), its TTL in seconds and its data in the presentation form of the type's RFC — `"192.0.2.1"`,
`"10 mx1.example.com."`, `"\"v=spf1 -all\""`, `"0 issue \"letsencrypt.org\""`. It is what a
[zone](../dns-zone/README.md) is made of and gives back, and what a [name_server](../dns-name_server/README.md)'s hooks
read and answer with. A plain value of fields, written with their names, `{.name = "www", .type = dns::type::a, .ttl
= 60, .data = "192.0.2.1"}`, or read from a line with [parse](parse.md). Class IN, the only class a zone holds. Go's
standard library has no type of the kind; miekg/dns has one per record type, the master file's text here is one for
all.

## Rules

- A name ending in a dot is absolute; one without is relative to the zone's origin where a zone takes the record,
  and to the root elsewhere (in a hook's answer, in [parse](parse.md)); `"@"` is the origin.
- The data is checked where the record is used — a zone's constructor, its [parse](../dns-zone/parse.md) and
  [apply](../dns-zone/apply.md), a hook's answer — never when the struct is made; a zone refuses a bad one with the
  record and the reason. The types with a presentation form of their own are listed on
  [dns::type](../dns-type.md); every type takes RFC 3597's generic form, `\# 4 c0000201`.
- A record a zone gives back has its name absolute and its data in canonical presentation (one space between
  fields, base64 and hex in one piece, names as the zone holds them).

## Member objects

| Member | Description |
|---|---|
| `name` | the owner's name; empty by default |
| `type` | the type; `a` by default |
| `ttl` | the time to live, seconds; 3600 by default |
| `data` | the data in the type's presentation form; empty by default |

## Member functions

| Function | Description |
|---|---|
| [parse](parse.md) | a record of a master-file line (static) |
| [to_string](to_string.md) | the record's line |

## Non-member functions

| Function | Description |
|---|---|
| [operator==, operator!=](operator_cmp.md) | whether two records have the same fields |

## Example

```cpp
#include <sgcl/async.h>
#include <sgcl/io.h>
#include <sgcl/net/dns_server.h>
#include <sgcl/net.h>

using namespace sgcl;

int main() {
    net::dns::record r{.name = "mail.example.com.", .type = net::dns::type::mx, .ttl = 600, .data = "10 mx1"};
    println("{}", r.to_string());
    auto line = net::dns::record::parse("www.example.com. 300 IN AAAA 2001:DB8:0:0:0:0:0:1");
    println("{} {} {}", line->name, to_string(line->type), line->data);
}
```

Output:

```text
mail.example.com.	600	IN	MX	10 mx1.
www.example.com. AAAA 2001:db8::1
```

## See also

- [zone](../dns-zone/README.md): records under one origin
- [type](../dns-type.md): the types
- [answer](../dns-answer.md): records a hook answers with
