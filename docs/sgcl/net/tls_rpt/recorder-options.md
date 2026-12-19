[sgcl](../../README.md) › [net](../README.md) › [tls_rpt](README.md) › [recorder](recorder/README.md)

# sgcl::net::tls_rpt::recorder::options

```cpp
#include <sgcl/net/tls_rpt.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::tls_rpt {
    class recorder {
    public:
        struct options {
            size_t max_entries = 32768;
            size_t max_bytes = size_t(16) << 20;
        };
    };
}
```

`sgcl::net::tls_rpt::recorder::options` are the bounds of what a [recorder](recorder/README.md) keeps of a period,
given to its [constructor](recorder/recorder.md). A plain struct, its fields set by name.

The policies and the groups of failures of a period are the recorder's entries, and their keys come from the mail
sent: the recipients' domains, their policies, the exchangers' names and addresses. A session of a policy not kept yet
whose entry would pass either bound is dropped, and so are the details of a failure not kept yet, each counted by the
one [dropped](recorder/dropped.md); the sessions of the entries kept go on being counted. Zero in either field is no
bound of its kind.

`max_entries` counts the entries; its default, 32768, is the power of two under a budget of 16 MiB at about 370 bytes
an entry of short names. `max_bytes` counts what the entries make the recorder hold, in the blocks the managed heap
gives, summed once when an entry is kept: each string the block of its size class (an MTA-STS policy's lines, its
patterns, the domain, a failure's names and texts), each list of strings the block of its buffer, each entry its record
and its slot in the index. An entry of a domain alone counts 160 bytes, so for short names `max_entries` binds first
(about 5 MB counted at 32768); an entry of a 64 KB policy counts 164 616 to 417 224 bytes, as its lines are long or
short, so 16 MiB keeps about 100 to 40 of them. The managed memory the kept entries hold is 1.00 to 1.15 times the
count; the process's resident memory, filled to the bound, grew by 1.9 to 2.5 times it, the heap keeping the pages
the sessions passed through until it gives them back.

Neither bound is shared out by source: one remote party — a recipient domain with large policies, a receiving
exchanger that names itself differently in each failed session — can take the whole budget and leave every other
domain's report for the period without its entries. Lifting that takes a share of the bounds per policy domain and per
exchanger.

## Member objects

| Member | Description |
|---|---|
| `max_entries` | the policies and the failures a period keeps together; 32768 by default; `0` no bound of entries |
| `max_bytes` | the bytes the kept entries make the recorder hold, counted as above; 16 MiB by default; `0` no bound of bytes |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::tls_rpt::recorder rec({.max_bytes = 2048});
    net::tls_rpt::session small;
    small.domain = "a.example";
    rec.add(small);
    net::tls_rpt::session large;
    large.domain = "b.example";
    large.type = net::tls_rpt::policy_type::sts;
    for (int i : range(100)) {
        large.policy_strings.push_back(string::concat("mx: mx", to_string(i), ".b.example"));
    }
    rec.add(large);
    println("{} {}", rec.size(), rec.dropped());

    net::tls_rpt::recorder unbounded({.max_entries = 0, .max_bytes = 0});
    unbounded.add(small);
    unbounded.add(large);
    net::tls_rpt::recorder::options defaults;
    println("{} {} {}", unbounded.dropped(), defaults.max_entries, defaults.max_bytes);
}
```

Output:

```text
2 1
0 32768 16777216
```

## See also

- [recorder](recorder/README.md), [dropped](recorder/dropped.md)
- [tls_rpt](README.md)
