[sgcl](../README.md) › [slog](README.md)

# Benchmarks: slog

The setup, the machine and how the timers are read are described with
[the benchmarks of the engine](../../garbage_collector/benchmarks.md). The module's cases are in
`benchmarks/slog/slog.cpp` (built as `bench_slog`), Go's in `benchmarks/go/slog` (`log/slog`), under the same names:
one case a process, `bench_slog <case>`, records logged for about two seconds after a quarter of a second thrown
away, the nanoseconds per record printed; the peak resident size read by `/usr/bin/time -l`. `benchmarks/compare.sh`
runs the cases of text lines side by side (`CASES=slog`).

## A handler of the program

Five attributes a record (`method`, `status`, `took`, `user`, `path`), given to a [handler](handler/README.md) of the
program that does nothing with them; Go's side is a `slog.Handler` that does to a new `slog.Record` what the logger
here does — the same redaction, the same `ReplaceAttr` — before one that does nothing with it.

| Case | What is measured |
|---|---|
| `handler_info5_redact` | the default redaction, which finds nothing: the record given as it is |
| `handler_info5_hook` | a `replace_attr` hook that allows every attribute: the record given as it is |
| `handler_info5_redact_token` | `path` replaced by a `token`, redacted: the record copied on the call's frame |
| `handler_info5_replace` | a hook that replaces `status` by an attribute of its own: the copy, and the hook's attribute |
| `handler_context` | three attributes in a task with two of [with_context](with_context.md); Go's handler reads them from the record's `context.Context` |
| `handler_clone5` | a handler that keeps a [clone](record/clone.md) of each record until the next, the redaction off; Go's keeps `Record.Clone` |

Two processes a side, the sides alternated (Apple silicon, 19 October 2026, static Release binaries, a load of 15 to
17 from other builds); nanoseconds per record and the peak in MB, each process's figure:

| Case | SGCL ns | Go ns | SGCL peak | Go peak |
|---|---|---|---|---|
| `handler_info5_redact` | 56.2, 56.4 | 439.5, 395.5 | 8.3, 8.3 | 11.9, 12.7 |
| `handler_info5_hook` | 97.8, 96.9 | 422.2, 419.1 | 8.3, 8.3 | 12.2, 12.4 |
| `handler_info5_redact_token` | 171.1, 180.4 | 467.4, 470.6 | 8.3, 8.3 | 12.4, 12.1 |
| `handler_info5_replace` | 276.7, 269.4 | 495.6, 501.9 | 11.2, 11.2 | 11.7, 11.6 |
| `handler_context` | 63.6, 63.3 | 391.6, 389.0 | 11.1, 11.1 | 5.6, 5.3 |
| `handler_clone5` | 112.2, 112.9 | 222.1, 224.0 | 53.5, 11.8 | 5.3, 5.4 |

A process of SGCL starts at about 8.2 MB and one of Go at about 5.4; one that runs a task, at about 11 MB
(`context_text`, text lines in the same task, measures the same 11 MB). A record given as it is, a copied one and one
in a task take no memory that stays: their peaks are those starting points. The copy is on the call's frame, and
only a value past what the frame holds takes managed blocks. Until 19 October 2026 the copy held a block of 4 KB of
plain memory a record, and a run of `handler_info5_redact_token` held 0.5 to 13 GB at its peak.

`handler_clone5` keeps what it must make: a clone owns a deep copy, since the texts of a record are views of the
caller's stack, while Go's `Record.Clone` shares Go's strings and keeps five attributes in the record, with nothing to
allocate. The clones are garbage once the next one replaces them, and how many are waiting for the collector at the
peak follows how far it lags behind under the load: 11.7 and 11.8 MB in a run at a load of 3 to 5.

## A logger per request

`with_request`: `log.with("request_id", ++id).info("request", "status", 200)` to `io::discard`, a logger made for
every record, as a server makes one per request; Go's `logger.With(...).Info(...)`. The same run as above:

| Case | SGCL ns | Go ns | SGCL peak | Go peak |
|---|---|---|---|---|
| `with_request` | 281.9, 284.6 | 645.8, 654.3 | 13.5, 47.4 | 12.6, 13.3 |

A [with](logger/with.md) makes two managed objects, the logger's state and its context; Go's makes seven
allocations. Both are garbage once the record is written, and the peak follows the collector's lag as
`handler_clone5`'s does: 13.4 and 20.3 MB in the run at a load of 3 to 5, where Go's was 13.0 and 13.1.
