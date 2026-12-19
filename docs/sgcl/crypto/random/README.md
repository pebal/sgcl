[sgcl](../../README.md) › [crypto](../README.md)

# sgcl::crypto::random

```cpp
#include <sgcl/crypto/random.h>   // or <sgcl/crypto.h>

namespace sgcl::crypto::random {
    void fill(span<byte> out) noexcept;
    vector<byte> bytes(size_t n);
    secret_bytes secret(size_t n) noexcept;
}
```

`sgcl::crypto::random` is random bytes for keys, nonces, salts, session identifiers and tokens, Go's `crypto/rand`.
A generator in user space, one per thread, gives them, so a key, a nonce, an ML-KEM encapsulation or an ECDSA
signature does not pay a trip to the kernel for its bytes. It is seeded from the operating system's
generator: `getentropy()` on macOS and on Linux (glibc 2.25, musl 1.1.20; it reads `getrandom()`, which waits once
at boot until the kernel's pool is seeded and never after), and `BCryptGenRandom` on Windows.

A request of up to 1 KiB is served from a buffer of the thread's generator, which ChaCha20 refills; a larger one runs
under one-time keys of its own, on AES-256-CTR where the processor has AES instructions and on ChaCha20 where it has
not, at the speed of the cipher. [fill](fill.md) writes into any buffer, [bytes](bytes.md) returns a new
`vector<byte>` for what is not a secret, and [secret](secret.md) a [secret_bytes](../secret_bytes/README.md) for what
is. What a call costs is in [How it works](#how-it-works).

**The implementation has not been through an independent cryptographic audit.**

## Rules

- **Fast key erasure.** A refill runs ChaCha20 under the thread's key for 576 bytes. The first 32 become the next key
  at once, and the other 544 are given out, each byte zeroed in the buffer as it leaves. A state read later, from a
  core dump or from a thread's memory after an exploit, tells nothing of what was given before. A request over 1 KiB
  takes a one-time key from the buffer for each piece of it and gets the piece's bytes under that key directly, the
  key wiped after the piece ([How it works](#how-it-works)). What a call may leave on the thread's stack until the
  stack is overwritten, measured on arm64: a refill, the last round's words of some blocks, which give bytes already
  given out and 4 bytes of the next key, but no 16 bytes of the key it ran under or of the next one; a request over
  1 KiB on AES, none of its keys, round keys or output blocks; a request over 1 KiB on ChaCha20 (a processor without
  AES instructions, or a build with `SGCL_CRYPTO_PORTABLE`), its one-time key's two 16-byte halves, which give that
  request's bytes and no other.
- **Reseeded from the system** after 1 MiB given or 60 s since the last seed. A refill checks both; it comes when the
  buffer is empty, after 544 bytes taken by requests of 1 KiB or less or after 17 pieces of requests over 1 KiB, each
  of which takes 32 bytes of the buffer for its key. A request over 1 KiB also checks the bytes before each of its
  pieces takes its key (a piece is at most 64 KiB under AES, 256 GiB under ChaCha20). A reseed there drops what the
  buffer still holds and refills it under the reseeded key, which the piece's key comes from; a piece that takes the
  count past 1 MiB drops what the buffer still holds too, so the next byte comes after a reseed. A key comes whole
  from one buffer: when fewer than 32 bytes are left, they are dropped and the buffer is refilled first, with its
  checks. What is dropped is zeroed and never given. So one seed gives less than 1 MiB plus the larger of 544 bytes
  and one piece (at most 64 KiB under AES, 256 GiB under ChaCha20) with its 32-byte key. The check of the bytes is two
  comparisons a piece, and a reseed there costs one refill more, with no cost that measures. The time is checked at a
  refill only, so a thread that draws rarely reads the clock rarely: one that draws 2 KiB once a minute reseeds by
  time up to 17 requests (17 minutes) after the minute, and one that draws nothing does not reseed until it draws. The
  fresh bytes are mixed into the key, not put in its place, so that a weak system generator cannot spoil a state that
  is already good. The clock counts time asleep, so a machine woken after a minute reseeds at its next refill.
- **A forked child starts a stream of its own.** Its copy of the parent's state is thrown away and seeded afresh
  from the system before it gives a byte. A word naming the process the states belong to is checked on every call,
  and a `pthread_atfork` handler gives a child its own. On Linux that word lies in a page marked `MADV_WIPEONFORK`
  (Linux 4.14 and later), which the kernel gives every child zeroed: the child of a fork that runs no atfork
  handlers (a raw `clone`, `syscall(SYS_fork)`, a sandbox's launcher) seeds afresh at its first call too. On macOS,
  which has no such memory and whose `fork` runs the handlers, and on a Linux kernel older than 4.14, such a child
  is caught by the process id, checked at every refill and before every request over 1 KiB: until its first refill
  it may give, in requests of 1 KiB or less, up to 543 bytes its parent gives too.
- **A virtual machine cloned, or restored from a snapshot,** starts with the state the snapshot held, as in Go. A
  clone's streams part at their next reseed, not at once, when the system's generator gives each clone different bytes
  there: no byte of the snapshot's buffer is given after that reseed. It comes at the first refill, or the first piece
  of a request over 1 KiB, after 1 MiB given, or at the first refill after the 60 s. A program that makes long-lived
  keys right after a restore can wait for a fresh seed. There is no immediate guarantee.
- **The state lives in the thread's own storage**, never in managed memory. It holds the key, the buffer and a few
  counters, under 1 KiB, and is zeroed when the thread ends. A call after that, from the destructor of another
  `thread_local`, takes its bytes from the system directly.
- **There is no error to handle.** A system that cannot give random bytes cannot make a key safely, and a program
  that went on with zeros or with a weaker source would be worse off than one that stops. So a failure writes a line
  to stderr and calls `std::terminate`, as Go's `crypto/rand` has panicked since Go 1.24. On a working system it does
  not happen.
- **Not async-signal-safe**, as neither Go's nor OpenSSL's generator is. A signal handler that asks for random bytes
  while its thread is inside `fill` would take them from the same place.
- **For keys, not for simulations.** It is fast, but a simulation or a game wants a generator it can seed and replay,
  which [math::random](../../math/random/README.md) is.
- **Where the bytes go.** `fill` writes into any buffer (a stack array, a key's own storage, a slice of a vector)
  with no allocation. `bytes` returns a managed buffer: for what is not a secret (a salt, a nonce, a token that is
  public anyway). A key comes from `secret`: up to 64 bytes in the object itself, never in managed memory, zeroed
  when it goes.

## How it works

A request of 1 KiB or less is copied from the thread's buffer, each byte zeroed there as it leaves; when the buffer
is empty, ChaCha20 under the thread's key refills it, 576 bytes at a time (fast key erasure, above). A request over
1 KiB is written straight into the caller's buffer, with no allocation, in pieces, each under a one-time key of 32
bytes taken from the thread's buffer, the counter starting from 0 for each key; each piece's 32 bytes of key bring
the buffer's next refill closer, which comes after 17 pieces. The cipher of the pieces is chosen once a request:

- **AES-256-CTR on the processor's AES instructions**: `FEAT_AES` on arm64, which every Apple silicon Mac has, and
  AES-NI on x86-64. A piece is at most 64 KiB, the limit SP 800-90A sets for CTR_DRBG: 2^19 bits a request under one
  key. The key schedule is made for each piece and wiped after it, about 22 ns, 0.4 % of a 64 KiB piece. AES runs on
  those instructions at about 0.30 cycles a byte, against ChaCha20's 1.33 on NEON, so a request over 1 KiB costs
  about a fourth or a fifth of what it costs on ChaCha20. The instructions use no tables and the counter is public,
  so the path takes the same time whatever the key.
- **ChaCha20**, where the processor has no AES instructions or the library is built with `SGCL_CRYPTO_PORTABLE`: a
  piece is at most 256 GiB, where ChaCha20's 32-bit block counter would wrap.

So the generator runs two ciphers, both under keys used once and taken from the same buffer: on a processor with AES
instructions, outside a portable build, the bytes of a request over 1 KiB are AES-256-CTR's, every other byte
ChaCha20's.

A call into a buffer made once costs, on an Apple M2 Ultra under a load of 9 to 10: 32 bytes 19.7 ns, 1025 bytes
131 ns, 4096 bytes 375 ns, 64 KiB 5.4 µs, the last three on the AES instructions. [Benchmarks](../benchmarks.md#random)
holds the 32-byte request against OpenSSL's `RAND_bytes`; the rows of the larger requests come with the next run of its
tables.

## Member functions

| Function | Description |
|---|---|
| [fill](fill.md) | fills a buffer with random bytes |
| [bytes](bytes.md) | random bytes in a new `vector<byte>`, for what is not a secret |
| [secret](secret.md) | random bytes in a `secret_bytes`, for a key or a seed |

## Example

```cpp
#include <sgcl/crypto.h>
#include <sgcl/encoding.h>
#include <sgcl/io.h>

using namespace sgcl;

int main() {
    auto token = crypto::random::bytes(16);  // public: sent to the client
    println("{}", encoding::hex::encode(token));

    crypto::secret_bytes key = crypto::random::secret(32);  // never printed
    crypto::chacha20_poly1305 aead(key);
    auto nonce = crypto::random::bytes(12);
    println("{}", aead.seal(nonce, token).size());
}
```

Sample output:

```text
d56221d29cbe6b849a50338f3dc400e7
32
```

## See also

- [secret_bytes](../secret_bytes/README.md): the form of a random key
- [secure_zero](../secure_zero.md): zeros over the program's own buffer of a key
- [hkdf](../hkdf/README.md), [pbkdf2](../pbkdf2/README.md): take a random salt
- [math::random](../../math/random/README.md): a generator to seed and replay
