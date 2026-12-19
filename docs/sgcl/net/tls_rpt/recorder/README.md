[sgcl](../../../README.md) › [net](../../README.md) › [tls_rpt](../README.md)

# sgcl::net::tls_rpt::recorder

```cpp
#include <sgcl/net/tls_rpt.h>   // or <sgcl/net/smtp.h>

namespace sgcl::net::tls_rpt {
    class recorder {
    public:
        struct options;
    };
}
```

**Requires [box](../../../core/box/README.md) outside a stack or a managed object.**

`sgcl::net::tls_rpt::recorder` counts a sender's TLS [sessions](../session/README.md) between two reports: by policy,
the successes and the failures, the failures grouped by what failed where. [take](take.md) gives a
[report](../report/README.md) per policy domain and starts a new period; a program takes them once a day (RFC 8460
§4.1: a report covers a day, UTC) and [sends](../send.md) them. [smtp::deliver](../../smtp/deliver.md) records every
session with an exchanger into the recorder of its [options](../../smtp/options.md). What it keeps is bounded by
its [options](../recorder-options.md): past `max_entries` policies and failures, or past `max_bytes` of what they
hold, a new one is dropped and counted.

## Rules

- A handle of one word whose state is made by the constructor: a copy is the same recorder, and
  [operator==](operator_cmp.md) compares that identity. It is safe from many threads.
- Sessions group by policy: its type, lines and patterns, and its domain compared without case and without its
  trailing dots, so `Example.COM`, `example.com` and `example.com.` are one policy, reported as `example.com`.
- What is counted lives in memory until it is taken: the policies and the groups of failures of the period, each an
  entry, at most `max_entries` of them together (32768 by default) and at most `max_bytes` of what they hold (16 MiB
  by default). The keys come from the mail sent — the recipients' domains, their policies, the exchangers' names and
  addresses — so a sender that writes to many domains fills it. A session of a policy not kept yet whose entry would
  pass either bound is dropped, and so are the details of a failure not kept yet; each is counted by the one
  [dropped](dropped.md), and the sessions of the entries kept go on being counted. A report [taken](take.md) from a
  period with drops lacks the dropped sessions' policies, or their failures' details (a dropped failure's session
  still counts in its policy's `failed`); [size](size.md) counts every session, the dropped ones too. `take` and
  [clear](clear.md) set both counts back to 0. Zero in either field is no bound of its kind.
- A byte of `max_bytes` is what an entry makes the recorder hold, in the blocks the managed heap gives, summed once
  when the entry is kept: each string the block of its size class (an MTA-STS policy's lines, its patterns, the
  domain, a failure's names and texts), each list of strings the block of its buffer, each entry its record and its
  slot in the index. An entry of a domain alone counts 160 bytes, so for short names the default `max_entries`
  (about 5 MB counted) binds first; an entry of a 64 KB policy counts 164 616 bytes (1000 lines of 60-byte
  exchangers) to 417 224 bytes (6500 short lines), so `max_bytes` keeps about 100 to 40 of those. The managed memory
  the kept entries hold is 1.00 to 1.15 times the count (the buffers of the records and of the index grow by
  doubling, which the count leaves out); the process's resident memory, filled to the bound, grew by 1.9 to 2.5
  times it, as the heap keeps the pages the sessions passed through until it gives them back.
- What neither bound catches: no share per source. One remote party — a recipient domain whose policies are large,
  or change from one delivery to the next, a receiving exchanger that names itself differently in each failed
  session — can take the whole budget and leave every other domain's report for the period without its entries,
  until `take` or `clear`. Lifting that takes a share of the two bounds per policy domain and per exchanger.

## How it works

The policies and the groups of failures are found through a keyed index: a hash of a session's policy (its domain in
lower case without its trailing dots, its type, its lines and patterns) and one of its failure's details, keyed per
process so that the mail a sender is asked to send cannot choose the collisions, each leading to the chain of the
entries with that hash. An [add](add.md) hashes the policy before it takes the recorder's lock and a failure's details
under it, and costs a lookup and the compares of one chain in each index, whatever the number of entries; a new entry
is counted against the bounds, its bytes summed from the lengths of its strings, and appended. [take](take.md) and [clear](clear.md) let go of
the index with the entries.

## Member types

| Type | Definition |
|---|---|
| [options](../recorder-options.md) | the bound of what a period keeps |

## Member functions

| Function | Description |
|---|---|
| [(constructor)](recorder.md) | an empty recorder whose period starts now, with its options, or a copy that shares one |
| `(destructor)` | drops the handle |
| `operator=` | the handle of another recorder |
| [add](add.md) | a session counted |
| [take](take.md) | the reports of the period, the counts emptied |
| [size](size.md) | the sessions counted in this period |
| [dropped](dropped.md) | the sessions of this period dropped past `max_entries` or `max_bytes` |
| [clear](clear.md) | the counts dropped |

## Non-member functions

| Function | Description |
|---|---|
| [operator==](operator_cmp.md) | whether two handles are the same recorder |

## Example

```cpp
#include <sgcl/core.h>
#include <sgcl/io.h>
#include <sgcl/net/smtp.h>

using namespace sgcl;

int main() {
    net::tls_rpt::recorder rec;
    net::tls_rpt::session s;
    s.domain = "example.com";
    rec.add(s);
    rec.add(s);
    s.failure = net::tls_rpt::result_type::certificate_not_trusted;
    rec.add(s);
    for (auto& r : rec.take("Example Sender", "tlsrpt@sender.example")) {
        println("{} {} {}", r.domain(), r.policies[0].successful, r.policies[0].failed);
    }
}
```

Output:

```text
example.com 2 1
```

## See also

- [session](../session/README.md), [report](../report/README.md), [send](../send.md)
- [smtp::options](../../smtp/options.md)
- [tls_rpt](../README.md)
