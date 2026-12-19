#!/usr/bin/env python3
#------------------------------------------------------------------------------
# SGCL: a C++20 application platform
# Copyright (c) 2022-2026 Sebastian Nibisz
# SPDX-License-Identifier: Apache-2.0
#------------------------------------------------------------------------------
"""The test of tools/lint_rules_grep.py (DESIGN 900).

A scratch tree of sgcl/, src/, tests/, benchmarks/ and docs/ whose files hold,
for each of the twenty-nine codes, the forms the tool must report and the forms
it must pass over; every line of a finding is marked at its end with
`// FINDING <code> ...` (a comment, which no code reads as code). Every C++
file gets the header block unless it is a fixture of I8, so the block's lines
come first and the marks are counted in the final text. Then:

  tree            the run over the whole scratch tree: status 1, exactly the marked (file, line, code)
  information     H2, P3, O1, G5, I11, W6, I12, I13, L2, I14 and Q1, information codes (DESIGN 1050, 1025, 1091, package 1149, DESIGN 1228, 1231, 1482, 1506, 1596): printed as info with status 0, counted apart on the
                  summary line, never written to the baseline; --no-info leaves its lines out
  marks           a mark with no reason and a mark with no finding: bad marks, status 1
  baseline        --update-baseline writes every finding; the next run is clean (status 0); lines inserted
                  above a frozen finding keep it frozen; a new finding fails alone; a fixed one is a note;
                  a note at the end of a row survives the next --update-baseline
  codes           --codes runs only those codes; an unknown code is status 2
  s6_causes       S6 names its cause apart: interface, near and far the Windows headers' macros, unix and linux
                  the macros a compiler predefines in a GNU dialect on Linux (DESIGN 1252), the latter in src/,
                  tests/ and benchmarks/ too
  partial         a run over one file of detail sees the exports of the other headers of sgcl/, in every
                  branch of an #if, and only theirs at a public namespace's scope (N2); a run over sgcl/ gives
                  the findings of sgcl/ the whole run gives; a run over one file of src/ or of sgcl/ reads the
                  other side's facts for the codes of two files (E13, R2); a run over a header of asm labels alone
                  reads the tests' facts (I12), and one over the test alone reports nothing
  s8_*            S8 over one file: a base, public or not, is no finding (s8_bases.h); the handle
                  protocol's FromWord constructor and _handle_word() are findings where public
                  (s8_protocol.h); a template's parameter list with its defaults is no finding
                  (s8_defaults.h); a function's parameter or result spelling detail:: is, in each form of a
                  function, an alias, an object, a field and a using-declaration are not (s8_functions.h);
                  so is one with a braced default argument (= {}, a lambda's body) and a compound
                  assignment operator (+= ... ^=) (s8_braces.h, round 3 of DESIGN 1043); a page's signature
                  block shows such a function, the two forms included (s8/README.md)
  marks_on_head   a mark above a class covers H2 and R2 over a template<...> line and a split head
  bad calls       --update-baseline with a path, a missing path, a tree without sgcl/, -j 0: status 2
  list            --list-codes prints the twenty-nine codes

  tests/tools/lint_rules_grep_test.py [--tool PATH] [--keep DIR]

The exit status is 0 when every case passes."""

import os
import re
import shutil
import subprocess
import sys
import tempfile

HERE = os.path.dirname(os.path.abspath(__file__))
TREE = os.path.dirname(os.path.dirname(HERE))

HEADER = """//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
"""

# path -> text; a C++ file gets HEADER in front unless it is in BARE
FILES = {
    # ---------------------------------------------------------------- S6
    "sgcl/net/s6.h": """#pragma once
#include "interface.h"   // FINDING I10
#include <net/if.h>   // FINDING I10
namespace sgcl::net {
    struct options {
        uint32_t interface = 0;   // FINDING S6
        int network_interface = 0;
        int nearest = 0, far_away = 0;
    };
    inline void near_by(int near) {}   // FINDING S6
    inline size_t span(size_t j, size_t k) {
        size_t far = j - k;   // FINDING S6
        return o.interface;   // FINDING S6
    }
    // the near and far ends of an interface: a comment
    inline constexpr const char* name = "interface near far";
    inline int interfaces();
}
""",
    "src/net/s6.cpp": """int interface = 0, near = 1, far = 2;   // src/ is not read by S6
""",
    # unix and linux: object-like macros a compiler predefines in a GNU dialect on Linux (DESIGN 1252)
    "sgcl/time/s6_gnu.h": """#pragma once
#if defined(__linux__) || defined(__unix__)
#define SGCL_TIME_POSIX_CLOCK 1
#endif
namespace sgcl::time {
    class instant {
    public:
        int64_t unix() const noexcept;   // FINDING S6
        int64_t unix_seconds() const noexcept;
        static instant from_unix(int64_t seconds);
        int64_t at() const { return d.unix(); }   // FINDING S6
    };
    void listen(string_view linux);   // FINDING S6
    namespace unix {   // FINDING S6
    }
    enum class system { linux, macos };   // FINDING S6
    // unix time on linux: a comment
    inline constexpr const char* name = "unix linux";
    inline bool on_linux() { return __linux__ + __unix__ + linux_like + is_unix; }
}
""",
    # the predefined two are read in src/, tests/ and benchmarks/ as well; interface, near and far stay in sgcl/
    "src/time/s6_gnu.cpp": """int64_t unix = 0;   // FINDING S6
struct Instant { int64_t unix_seconds = 0; int offset = 0; };
int64_t f(const Instant& t) { return t.unix_seconds + linux_offset; }
int64_t g(const Instant& t) { return t.unix; }   // FINDING S6
int interface = 0, near = 1, far = 2;
#ifdef __linux__
const char* where = "linux";
#endif
""",
    "tests/time/s6_gnu.cpp": """sgcl::time::datetime at(int64_t unix) {   // FINDING S6
    return sgcl::time::datetime::from_unix(unix, sgcl::time::zone::utc());   // FINDING S6
}
sgcl::time::datetime at_seconds(int64_t unix_seconds) { return sgcl::time::datetime::from_unix(unix_seconds, sgcl::time::zone::utc()); }
// on linux, unix time
bool on_linux = __linux__ == 1;
""",
    "benchmarks/s6_gnu.cpp": """enum class platform { linux, macos };   // FINDING S6
int interface_count = 0, near = 0;
""",
    # ---------------------------------------------------------------- S7
    "sgcl/core/s7.h": """#pragma once
namespace sgcl {
    template<class T> class slice;
    using string_slice = slice<const char>;
    using wide_slice = slice<const wchar_t>;
    string_slice trim(const string& text);
    slice<const char> head(const string& text);   // FINDING S7
    slice < const char > spaced();   // FINDING S7
    optional<slice<const char>> find(const string& text);   // FINDING S7
    // the piece of a slice<const char> a function returns   // FINDING S7
    const char* literal = "slice<const char> in a literal";   // FINDING S7
    template<class CharT> slice<const CharT> piece(const basic_string<CharT>& text);
    slice<char> writable();
    slice<const byte> bytes();
    slice<const char8_t> utf8();
    string_slice twice(string_slice a, string_slice b);
}
""",
    "src/core/s7.cpp": """sgcl::slice<const char> sgcl::head(const string& text) { return text.substr(0, 1); }   // FINDING S7
sgcl::string_slice sgcl::tail(const string& text) { return text.substr(1); }
""",
    "tests/core/s7.cpp": """static_assert(std::is_same_v<sgcl::string_slice, sgcl::slice<const char>>);   // FINDING S7
static_assert(!std::is_same_v<sgcl::slice<const wchar_t>, sgcl::slice<char>>);
""",
    "benchmarks/s7.cpp": """sgcl::slice<const char> kept;   // FINDING S7
""",
    "docs/sgcl/core/s7/README.md": """# sgcl::s7

A piece of text is a `string_slice`, never a `slice<const char>`.   // FINDING S7
A table cell: [slice\\<const char\\>](../slice/README.md)   // FINDING S7
Other types: `slice<const CharT>`, `slice<char>`, `slice<const byte>`.

```cpp
using string_slice = slice<const char>;
slice<const char> head(const string& text);                  // FINDING S7
string_slice tail(const string& text);
```
""",
    # ---------------------------------------------------------------- E6
    "sgcl/core/e6.h": """#pragma once
namespace sgcl {
    struct number {
        number(bool) = delete;   // FINDING E6
        number(const bool b) noexcept = delete;   // FINDING E6
        number& operator=(bool) = delete;   // FINDING E6
        template<std::same_as<bool> B>
        number(B) = delete;
        bool starts_with(int) const = delete;
        number(bool, int) = delete;
        // number(bool) = delete; in a comment
    };
}
""",
    "src/core/e6.cpp": """struct local { void set(bool on) = delete; };   // FINDING E6
""",
    "docs/sgcl/core/number/number.md": """# sgcl::number::number

```cpp
number(bool) = delete;                       // FINDING E6
template<std::same_as<bool> B> number(B) = delete;
```

The form `number(bool) = delete` is not the library's.

```text
number(bool) = delete;
virtual void run() = 0;   // lint-rules-grep: ok a mark shown on a page is no mark
```
""",
    # ---------------------------------------------------------------- E10
    "sgcl/core/e10.h": """#pragma once
namespace sgcl::detail {
    struct Base {
        virtual ~Base() = default;   // FINDING E10
        virtual void run() = 0;   // FINDING E10
        virtual void a(); virtual void b();   // FINDING E10
        virtual void marked();   // lint-rules-grep: ok the table of the job's two calls: a vtable does what a hand-made table would
        // lint-rules-grep: ok the reason on a comment line above
        // and a second comment line between
        virtual void above();
        int virtually = 0;
        const char* s = "virtual";
        // virtual in a comment
    };
}
""",
    "tests/core/e10.cpp": """struct Fake { virtual ~Fake(); };   // tests/ is not read by E10
""",
    # ---------------------------------------------------------------- E11
    "src/core/e11.cpp": """#include <typeinfo>
bool f(const std::type_info& t, const int& a, const int& b) {
    if (typeid(a) == typeid(b)) {   // FINDING E11
        return t != typeid(int);   // FINDING E11
    }
    if (typeid(g(h(1))) == t) {   // FINDING E11
        return true;
    }
    return sgcl::detail::same_type(typeid(a), t) || typeid(a).name()[0] == 'i';
}
""",
    # ---------------------------------------------------------------- E12
    "sgcl/crypto/e12.h": """#pragma once
namespace sgcl::inline v1::crypto {
    SGCL_API expected<int, error> verify(span<const byte> der) noexcept;   // FINDING E12
    [[nodiscard]] SGCL_API expected<int, error> verify(span<const byte> der, int o) noexcept;
    inline expected<int, error> verify_detached(const req::declares<sgcl::family::bytes> auto& der,   // FINDING E12
                                                 span<const byte> content) noexcept {
        return verify(der, 0);
    }
    template<class K>
    expected<int, error> open_with(const K& key);   // FINDING E12
    void open_log(int level);
    expected<int, error> verify(int) = delete;
    class sealer {
    public:
        SGCL_API expected<vector<byte>, error> open(span<const byte> sealed) const;   // FINDING E12
        [[nodiscard]] SGCL_API expected<vector<byte>, error> open_secret(span<const byte> sealed) const;
        SGCL_INLINE_HOT static expected<sealer, error> open_stream(int in) noexcept;   // FINDING E12
        SGCL_INLINE_HOT optional<int> release() noexcept { return nullopt; }   // FINDING E12
        void release_all() noexcept;
        int verified() const noexcept { return verify(span<const byte>()).value_or(0); }
        sealer() : _x(open_count()) {}
    protected:
        expected<int, error> verify_part() const;   // FINDING E12
    private:
        expected<int, error> verify_inner() const;
        int _x;
    };
    inline expected<int, error> sealer::verify_inner() const {
        return verify(span<const byte>());
    }
    struct opened { bool open = false; };
    int reopen(int);
    expected<int, error> unverified(int);
    friend_fn(verify(x));
}
namespace sgcl::inline v1::crypto::detail {
    expected<int, error> verify_raw(int);
}
""",
    "src/crypto/e12.cpp": """expected<int, error> verify(span<const byte> der) noexcept { return 1; }   // src/ is not read by E12
""",
    "tests/core/e11.cpp": """bool g() { return typeid(int) == typeid(long); }   // tests/ is not read by E11
""",
    # ---------------------------------------------------------------- P3
    "src/core/p3.cpp": """void f(const tracked_ptr<int>& p, tracked_ptr<Node> n, Slot* slot) {
    g(tracked_ptr<const void>(p));   // FINDING P3
    g(tracked_ptr<void>(n), 1);   // FINDING P3
    h(sgcl::tracked_ptr<const void>(std::move(n)));   // FINDING P3
    auto x = tracked_ptr< const void >( p );   // FINDING P3
    return cond ? tracked_ptr<void>(n) : tracked_ptr<void>();   // FINDING P3
    g(tracked_ptr<const void>());
    g(tracked_ptr<void>(nullptr));
    g(tracked_ptr<void>(this));
    g(tracked_ptr<void>(&member));
    ::new (slot) tracked_ptr<void>(p);
    new (static_cast<void*>(slot)) sgcl::tracked_ptr<const void>(n);
    using Make = tracked_ptr<void> (*)();
    tracked_ptr<const void> (*pointer_of)(const void*) = nullptr;
    g(other::tracked_ptr<void>(p));
    g(detail::tracked_ptr<void>(p));
    g(my_tracked_ptr<void>(p));
    g(tracked_ptr<int>(p));
    // tracked_ptr<const void>(p) in a comment
    const char* s = "tracked_ptr<void>(p)";
}
""",
    "sgcl/core/p3.h": """#pragma once
namespace sgcl::inline v1 {
    inline void keep(const tracked_ptr<int>& p) {
        hold(tracked_ptr<const void>(p),   // FINDING P3
             tracked_ptr<const void>(p));   // FINDING P3
        hold(tracked_ptr<const void>(p));   // lint-rules-grep: ok a fixture of the mark: a copy kept on purpose
    }
}
""",
    "tests/core/p3.cpp": """void t(const tracked_ptr<int>& p) { g(tracked_ptr<const void>(p)); }   // tests/ is not read by P3
""",
    # ---------------------------------------------------------------- O1
    "src/net/o1.cpp": """void f(Stream* st, const Config& cfg, int64_t now, time_point t, duration d) {
    st->read_by = now + cfg.read_timeout.nanoseconds();   // FINDING O1
    int64_t a = now_ns() + s->cache.nanoseconds();   // FINDING O1
    int64_t b = d.nanoseconds() + now;   // FINDING O1
    until += o.items[i].fail_timeout.nanoseconds();   // FINDING O1
    auto c = t + std::chrono::nanoseconds(d);   // FINDING O1
    auto e = clock_now() + get(cfg).wait.nanoseconds();   // FINDING O1
    int64_t g = net::detail::deadline_after(now, cfg.read_timeout);
    auto h = t + d;
    int64_t q = d.nanoseconds() / 4;
    int64_t k = 2 * d.nanoseconds();
    int64_t m = now - d.nanoseconds();
    bool late = now - last > d.nanoseconds();
    int64_t u = +d.nanoseconds();
    int64_t z = d.nanoseconds();
    // now + d.nanoseconds() in a comment
    const char* text = "now + d.nanoseconds()";
}
""",
    "sgcl/net/o1.h": """#pragma once
namespace sgcl::inline v1::net {
    inline int64_t by(int64_t now, duration d) { return now + d.nanoseconds(); }   // FINDING O1
    inline int64_t marked(int64_t now, duration d) { return now + d.nanoseconds(); }   // lint-rules-grep: ok a fixture of the mark: d is bounded by its caller
}
""",
    "src/net/detail/deadline.h": """#pragma once
inline int64_t deadline_after(int64_t now, duration d) { return now + d.nanoseconds(); }   // the helper's own file is not read by O1
""",
    "src/core/o1.cpp": """int64_t f(int64_t now, duration d) { return now + d.nanoseconds(); }   // outside net: not read by O1
""",
    "tests/net/o1.cpp": """int64_t f(int64_t now, duration d) { return now + d.nanoseconds(); }   // tests/ is not read by O1
""",
    # ---------------------------------------------------------------- G5 (package 1149)
    "sgcl/net/g5.h": """#pragma once
namespace sgcl::inline v1::net::g5 {
    struct server_options {
        size_t max_connections = 1000;   // FINDING G5
        size_t max_requests = 10;
    };
    struct braced_options {
        uint32_t max_connections{100};   // FINDING G5
        uint32_t max_connections_per_user = 10;
    };
    struct shared_options {
        size_t max_connections = 1000;
        size_t max_connections_per_address = 100;
    };
    struct late_share {
        size_t max_connections = 1000;
        struct nested {
            size_t max_connections = 5;   // FINDING G5
        };
        size_t max_connections_per_address = 100;
    };
    struct marked_options {
        size_t max_connections = 1000;   // lint-rules-grep: ok a fixture of the mark: one client per process by design
    };
    struct constant_options {   // fix round 1 (D6): a constant of the class, not a field
        static constexpr size_t max_connections = 4;
        static const size_t max_connections_too = 4;
        constexpr static int other = 1;
    };
    struct const_after {
        static size_t const max_connections = 4;
    };
    struct static_field_too {   // a static that is no constant stays read
        static size_t max_connections;   // FINDING G5
    };
    class server {
        size_t max_connections = 5;
    public:
        size_t connections() const;
        bool over(size_t max_connections) const;
    };
    inline size_t used(const server_options& o) { return o.max_connections; }
}
""",
    "sgcl/net/detail/g5.h": """#pragma once
namespace sgcl::inline v1::net::detail {
    struct Limits { size_t max_connections = 1; };   // under detail/: not read by G5
}
""",
    "src/net/g5.cpp": """struct Options { size_t max_connections = 1; };   // src/ is not read by G5
""",
    # ---------------------------------------------------------------- I11 (package 1149)
    "src/net/detail/i11.h": """#pragma once
namespace sgcl::inline v1::net::detail {
    struct Pool { int n = 0; };
    inline Pool& pool() noexcept {
        static Pool p;   // FINDING I11
        return p;
    }
    struct Hub {
        static Hub& instance() {
            static constinit thread_local int depth = 0;   // FINDING I11
            static Hub* h = new Hub();   // FINDING I11
            (void)depth;
            return *h;
        }
        static int counter;
    };
    template<class T>
    T& memo() {
        if (true) {
            static T value{};   // FINDING I11
            return value;
        }
    }
    inline int constants() {
        static constexpr int table[] = {1, 2, 3};
        static const int one = 1;
        constexpr static int two = 2;
        static_assert(sizeof(int) == 4);
        return table[0] + one + two + static_cast<int>(2.0);
    }
    inline int const_after_the_type() {   // fix round 1 (D6): `const` after the type is a constant too
        static int const j = 4;
        static std::size_t const k{5};
        static char const* const name = "x";
        return j + int(k) + name[0];
    }
    inline int const_in_an_argument() {
        static std::array<int const*, 2> slots{};   // FINDING I11
        static int* const* p = nullptr;   // FINDING I11
        return slots.size() + (p != nullptr);
    }
    SGCL_VISIBLE inline int& shared_word() noexcept {
        static int word = 0;   // the images share it by default visibility: not reported
        return word;
    }
    inline int& marked() noexcept {
        static int word = 0;   // lint-rules-grep: ok a fixture of the mark: per image by design
        return word;
    }
}
""",
    "src/net/i11.cpp": """static int& unit_static() { static int n = 0; return n; }   // a unit's function: one copy, not read by I11
""",
    "sgcl/core/i11.h": """#pragma once
namespace sgcl::inline v1 {
    template<class T>
    struct registry {
        static registry& pool() noexcept {
            static registry p;   // FINDING I11
            return p;
        }
    };
}
""",
    "tests/core/i11.h": """#pragma once
inline int& t() { static int n = 0; return n; }   // tests/ is not read by I11
""",
    # ---------------------------------------------------------------- W6 (package 1149)
    "src/async/w6.cpp": """void Lock::lock() noexcept {
    while (_word.exchange(true, std::memory_order_acquire)) {   // FINDING W6
        os::spin_pause();
    }
}
void Lock::lock_backoff() noexcept {
    Backoff<16> backoff;
    while (l.inbox_lock.exchange(1, std::memory_order_acquire)) {   // FINDING W6
        backoff();
    }
}
void Lock::lock_ttas() noexcept {
    do {   // FINDING W6
        while (busy.load(std::memory_order_relaxed)) {
            backoff();
        }
    } while (busy.exchange(true, std::memory_order_acquire));
}
void Lock::lock_cas() noexcept {
    uint32_t e = 0;
    while (!lock.compare_exchange_weak(e, 1, std::memory_order_acquire, std::memory_order_relaxed)) {   // FINDING W6
        e = 0;
        backoff();
    }
}
void Lock::lock_empty() noexcept {
    while (flag->exchange(Locked, std::memory_order_acquire) == Locked) {}   // FINDING W6
}
void Lock::lock_bare() noexcept {
    for (; word.exchange(true);) _mm_pause();   // FINDING W6
}
void Lock::after_block(bool ready) noexcept {
    if (ready) { go(); } while (word.exchange(true)) { os::spin_pause(); }   // FINDING W6
}
void Lock::retry(Node* node) noexcept {
    while (!_head.compare_exchange_weak(node->next, node, std::memory_order_release)) {   // a lock-free retry: no lock
        backoff();
    }
}
void Lock::bounded() noexcept {
    for (unsigned i = 0; i < 64 && word.exchange(true); ++i) {   // bounded
        os::spin_pause();
    }
}
void Lock::yields() noexcept {
    while (word.exchange(true)) {   // yields
        std::this_thread::yield();
    }
}
void Lock::parks() noexcept {
    while (word.exchange(1)) {   // parks
        os::spin_pause();
        sgcl::detail::parked([&] { word.wait(1); });
    }
}
void Lock::moves(T& slot, T v) noexcept {
    while (slot.exchange(v)) {   // not a constant: no lock
        os::spin_pause();
    }
}
void Lock::marked() noexcept {
    while (word.exchange(true)) {   // lint-rules-grep: ok a fixture of the mark: held for a few instructions by one thread
        os::spin_pause();
    }
}
""",
    "tests/async/w6.cpp": """void f() { while (w.exchange(true)) { os::spin_pause(); } }   // tests/ is not read by W6
""",
    # ---------------------------------------------------------------- B3
    "src/core/b3.cpp": """void f(char* d, const char* s, size_t n, T* p) {
    sgcl::detail::copy_bytes(d, s, 16);   // FINDING B3
    detail::fill_bytes(p, 0, sizeof(T));   // FINDING B3
    move_bytes(d, s, 4 * sizeof d);   // FINDING B3
    copy_bytes(d, s,   // FINDING B3
               sizeof(T) * 2);
    copy_bytes(d, s, n);
    copy_bytes(d, s, n * sizeof(T));
    copy_bytes(d, s, (n - 1) * 8);
    x.copy_bytes(d, s, 16);
    memcopy_bytes(d, s, 16);
    // copy_bytes(d, s, 16) in a comment
    copy_bytes(&v, data, sizeof(int));   // FINDING B3 a built-in type's width (DESIGN 1461)
    copy_bytes(d, s, sizeof(void*));   // FINDING B3
    copy_bytes(d, s, sizeof(std::size_t));   // FINDING B3
    detail::fill_bytes(p, 0, sizeof(const T));   // FINDING B3
    copy_bytes(d, s, sizeof(unsigned char) * 4);   // FINDING B3
    copy_bytes(d, s, sizeof(char));   // FINDING B3
    move_bytes(d, s, sizeof(size_t) + sizeof(int));   // FINDING B3
    copy_bytes(d, s, static_cast<size_t>(sizeof(int)));   // FINDING B3
    copy_bytes(d, s, size_t(16));   // FINDING B3
    copy_bytes(d, s, std::size_t{8});   // FINDING B3
    fill_bytes(d, 0, (size_t)8);   // FINDING B3
    copy_bytes(d, s, sizeof x);   // FINDING B3 sizeof without parentheses is no type and a name (fix round 1)
    detail::copy_bytes(out, in, sizeof out);   // FINDING B3
    copy_bytes(out[k], in, 8);   // FINDING B3 a subscript after one name is no array parameter
    fill_bytes(lit, p[head], 8);   // FINDING B3
    fill_bytes(lit, p[head], size);
    copy_bytes(p->buf, q, sizeof(uint32_t));   // FINDING B3 an -> is no bracket (fix round 1)
    copy_bytes(d, x->data(), 32);   // FINDING B3
    fill_bytes(this->_raw, 0, sizeof this->_raw);   // FINDING B3
    copy_bytes(a->b, c->d, e->n);
    copy_bytes(d, s, n >> 1);
    copy_bytes(d, s, f<g<int>>(n));
    copy_bytes(d, s, n * sizeof(int));
    copy_bytes(d, s, size_t(n));
    copy_bytes(d, s, static_cast<size_t>(n) * sizeof(int));
}
void copy_bytes(void* d, const void* s, size_t n) noexcept;
void move_bytes(void*, const void*, std::size_t) noexcept;
void fill_bytes(char* to, int value = 0, size_t n = sizeof(int)) noexcept;
void fill_bytes(char to[], int value, size_t n) noexcept;
void copy_bytes(unsigned char to[16], const char*, size_t n) noexcept;
template<class T> void copy_bytes(T* to, const T* from, const Count& n) noexcept;
SGCL_API void detail::copy_bytes(void* to, const void* from, int n) noexcept {}
namespace sgcl::detail {
    inline void copy_bytes(void* to, const void* from, size_t n) noexcept {
    }
    inline void fill_bytes(void* to, unsigned char value, size_t n) noexcept {
    }
    inline void move_bytes(void* to, const void* from, size_t n) noexcept {
    }
}
""",
    "sgcl/core/detail/bytes.h": """#pragma once
inline void copy_bytes_small(void* d, const void* s) { copy_bytes(d, s, 8); }   // bytes.h itself is not read by B3
""",
    # ---------------------------------------------------------------- I4
    "sgcl/core/i4.h": """#pragma once
namespace sgcl::detail {
    SGCL_NO_SANITIZE SGCL_INLINE_HOT void f() noexcept {}   // FINDING I4
    SGCL_NO_SANITIZE   // FINDING I4
    SGCL_ALWAYS_INLINE void g() noexcept;
    __attribute__((no_sanitize("address"), always_inline)) inline void h() {}   // FINDING I4
    SGCL_NO_SANITIZE void k() noexcept {}
    SGCL_INLINE_HOT void m() noexcept {}
}
""",
    # ---------------------------------------------------------------- I6
    "sgcl/core/i6.h": """#pragma once
namespace sgcl::inline v1::detail {
    inline int counter = 0;   // FINDING I6
    struct Holder {
        static inline int count = 0;   // FINDING I6
        static inline constexpr int Fixed = 1;
    };
    inline thread_local int per_thread;   // FINDING I6
    inline constinit int initialized = 1;   // FINDING I6
    template<class T> inline T value{};   // FINDING I6
    inline const char* text = "x";   // FINDING I6
    inline constexpr int Constant = 1;
    inline const int ConstValue = 2;
    inline const char* const ConstPointer = "x";
    inline void function() {}
    inline auto trailing() -> int;
    inline Registration registration{&table};
    inline int with_parameters(int a,
                               int b);
    inline void (*hook)(int) = nullptr;   // FINDING I6
    inline std::atomic<void (*)(int)> on_event{};   // FINDING I6
    inline std::function<void()> on_x;   // FINDING I6
    inline std::atomic<const int*> watched{};   // FINDING I6
    inline void (*const fixed_hook)(int) = &function;
    inline void (*make_hook())(int);
    inline const std::vector<int*> listed{};
}
""",
    "src/core/i6.cpp": """inline int not_read = 0;   // src/ is not read by I6
""",
    # ---------------------------------------------------------------- I7
    # a header of the tree is included by its path from the root in angle brackets (DESIGN 1024); a quoted name
    # resolves as the compiler resolves it, beside the including file first, then from the root
    "sgcl/io/i7.h": """#pragma once
#include "sgcl/core/i7_string.h"   // FINDING I7
#include "../core/i7_string.h"   // FINDING I7
#include "i7_file.h"   // FINDING I7
#  include   "i7_file.h"   // FINDING I7
#include <sgcl/core/i7_string.h>
#include <sgcl/io/i7_file.h>   // a trailing comment: "i7_file.h"
#include <../core/i7_string.h>   // FINDING I7
#include <./i7_file.h>   // FINDING I7
#include "../../src/io/i7_state.h"   // FINDING I7
#include <src/io/i7_state.h>   // FINDING I7
#include "third_party.h"   // FINDING I10: a quoted name no file of the tree has, found on the system path
#include <vector>
// #include "sgcl/core/i7_string.h"
/* #include "sgcl/core/i7_string.h" */
inline constexpr const char example[] = "#include \\"sgcl/core/i7_string.h\\"";
""",
    "sgcl/io/i7_file.h": """#pragma once
""",
    "sgcl/core/i7_string.h": """#pragma once
""",
    "src/io/i7_state.h": """#pragma once
#include <sgcl/io/i7_file.h>
""",
    "src/io/i7.cpp": """#include "sgcl/io/i7_file.h"   // FINDING I7
#include "i7_state.h"   // FINDING I7
#include <src/io/i7_state.h>
#include <sgcl/io/i7_file.h>
""",
    "tests/io/i7.cpp": """#include "../../sgcl/io/i7_file.h"   // FINDING I7
#include "tests/io/i7_helper.h"   // FINDING I7
#include "i7_helper.h"   // FINDING I7 (beside it and from the root: two files)
#include <tests/io/i7_helper.h>
#include "generated_embed.h"
#include SGCL_TEST_MODULE_HEADER
""",
    "tests/io/i7_helper.h": """#pragma once
""",
    "i7_helper.h": """#pragma once
""",
    "benchmarks/i7.cpp": """#include "sgcl/io/i7_file.h"   // FINDING I7
#include <sgcl/io/i7_file.h>
""",
    # a fixture tree of the rules lint is a tree of its own: what resolves inside it stays as written
    "tests/tools/rules_lint/fixtures/src/i7.cpp": """#include "../sgcl/fixture/i7.h"
#include "sgcl/core/i7_string.h"   // FINDING I7
#include <sgcl/core/i7_string.h>
""",
    "tests/tools/rules_lint/fixtures/sgcl/fixture/i7.h": """#pragma once
""",
    # ---------------------------------------------------------------- I8 (BARE files)
    "sgcl/i8_none.h": """#pragma once   // FINDING I8
int a;
""",
    "sgcl/i8_no_copyright.h": """// SGCL: a C++20 application platform   // FINDING I8
// SPDX-License-Identifier: Apache-2.0
#pragma once
""",
    "sgcl/i8_bom.h": chr(0xFEFF) + HEADER + "#pragma once\n",
    "sgcl/i8_foreign.h": """//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// A dictionary: data under its own license
// SPDX-License-Identifier: MIT
//------------------------------------------------------------------------------
#pragma once
""",
    "benchmarks/i8.cpp": """int main() { return 0; }   // FINDING I8
""",
    "tests/net/i8_late.h": """#pragma once   // FINDING I8

// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
""",
    "tests/net/go_oracle/main.go": """package main
""",
    # a fragment the library includes inside a definition: read for I8, and for I8 alone (DESIGN 1181)
    "src/crypto/detail/i8_table.inc": """{{0x01, 0x02}},   // FINDING I8
{{0x03, 0x04}},
""",
    "src/crypto/detail/i8_block.inc": HEADER + """// Generated by a tool: a table
struct V { virtual void f(); };
{{0x01, 0x02}},
""",
    # ---------------------------------------------------------------- I9
    "sgcl/core/i9.h": """#pragma once
namespace sgcl {
    struct A : B, C {};   // FINDING I9
    template<class T>
    class D   // FINDING I9
    : public mixin::text<D<T>>
    , public mixin::container_ops<D<T>, char> {
    };
    struct E : F<int, char> {};
    class G
    : public H
    , public I {
    };
    template<class T>
    class J
    : public mixin::container_ops<J<T>, T>
    , public mixin::text<J<T>> {
    };
    enum class K : int { a, b };
    struct L : M {};
    J(int a, int b) : x(a), y(b) {}
}
""",
    # ---------------------------------------------------------------- I10
    "sgcl/crypto/detail/i10.h": """#pragma once
#if defined(_WIN32)
#include <windows.h>   // FINDING I10
#include <bcrypt.h>   // FINDING I10
#endif
#include <CoreFoundation/CoreFoundation.h>   // FINDING I10
#include <termios.h>   // FINDING I10
#include <sys/socket.h>   // FINDING I14
#include <intrin.h>
""",
    "src/io/i10.cpp": """#include <windows.h>
#include <sys/ioctl.h>   // FINDING I10
pid_t start() {
    pid_t c = ::fork();   // FINDING I10
    pid_t v = vfork();   // FINDING I10
    int p = forkpty(nullptr, nullptr, nullptr, nullptr);
    return x.fork() + c + v + p->fork();
}
struct Job { int fork(); };
inline int Job::fork() { return 0; }
template<class T> int Box<T>::fork() { return 0; }
pid_t fork() noexcept;
""",
    "src/io/pty.cpp": """pid_t start_pty() { return ::fork(); }   // FINDING I10 (no file is exempt: the one exception is frozen or marked)
""",
    # ---------------------------------------------------------------- N2
    "sgcl/core/n2.h": """#pragma once
#define SGCL_GOOD 1
#define my_macro 1   // FINDING N2
#define SGCL_lower 1   // FINDING N2
namespace sgcl::inline v1::detail {
    struct lower_case {};   // FINDING N2
    using bad_alias = int;   // FINDING N2
    enum class wrong_enum : int { a };   // FINDING N2
    class snake_forward;   // FINDING N2
    struct GoodName {};
    using Good = int;
    using oid = asn1::oid;
    struct Sha2_128s {};
    template<> struct hash<GoodName> {};
    void some_function();
    struct Outer {
        struct inner {};
        int get_inside();
    };
    int get_detail();
}
namespace sgcl::inline v1 {
    struct widget {
        int get_value() const;   // FINDING N2
        auto get_return_object();
        int value() const { return get_value() + get_other(); }
    private:
        int get_hidden() const;
    };
    class closed {
        int get_private();
    public:
        static size_t get_count() noexcept;   // FINDING N2
    };
    expected<int, error> get_limit(int r) noexcept;   // FINDING N2
    int f(int x = get_default());
}
""",
    "src/core/n2.cpp": """namespace sgcl::detail {
    class snake_type {};   // FINDING N2
    int get_ok();
}
#define not_read_in_src 1
""",
    "sgcl/core/detail/md.h": """#pragma once
namespace sgcl::detail::md {
    template<class T> class extents {};
    template<class T> class layout_left {};
}
""",
    "sgcl/core/md.h": """#pragma once
#include <sgcl/core/detail/md.h>
namespace sgcl {
    using detail::md::extents;
#if defined(SGCL_STD_MDSPAN)
    using std::layout_left;
#else
    using detail::md::layout_left;
#endif
}
""",
    # the same name in another detail namespace is not exported by md.h
    "sgcl/core/detail/other.h": """#pragma once
namespace sgcl::detail::other {
    struct extents {};   // FINDING N2
}
""",
    # a using-declaration inside a detail namespace brings nothing into the public interface
    "sgcl/core/detail/lent.h": """#pragma once
namespace sgcl::inline v1::detail {
    template<class T>
    class scratch_vector {};   // FINDING N2
}
""",
    "sgcl/txt/detail/lent.h": """#pragma once
#include <sgcl/core/detail/lent.h>
namespace sgcl::inline v1::txt::detail {
    using sgcl::detail::scratch_vector;
}
""",
    # nor does one in src/, at namespace scope or in a function's body
    "sgcl/txt/detail/segment_tables.h": """#pragma once
namespace sgcl::inline v1::txt::detail {
    enum class gcb : unsigned char { other, cr };   // FINDING N2
}
""",
    "src/txt/segment.cpp": """namespace sgcl::txt {
    using detail::gcb;
    bool certain_break() {
        using detail::gcb;
        return true;
    }
}
""",
    # nor one in a function's body or a class of sgcl/
    "sgcl/core/use.h": """#pragma once
namespace sgcl::detail {
    struct fn_local {};   // FINDING N2
}
namespace sgcl {
    inline void use() {
        using detail::fn_local;
    }
    struct holder {
        using detail::fn_local;
    };
}
""",
    # ---------------------------------------------------------------- H2: the handle protocol's census
    "sgcl/core/h2.h": """#pragma once
namespace sgcl::inline v1 {
    namespace detail { struct WidgetState; struct HandleWord; struct FromWord; }
    class widget {   // FINDING H2
    public:
        widget() = default;
        bool ok() const noexcept;
    private:
        tracked_ptr<detail::WidgetState> _s;
    };
    class complete {
    public:
        complete() = default;
        explicit operator bool() const noexcept { return bool(_s); }
        friend bool operator==(const complete& a, const complete& b) noexcept { return a._s == b._s; }
    private:
        friend struct sgcl::detail::HandleWord;
        complete(detail::FromWord, const tracked_ptr<detail::WidgetState>& w) noexcept : _s(w) {}
        tracked_ptr<detail::WidgetState>& _handle_word() noexcept { return _s; }
        const tracked_ptr<detail::WidgetState>& _handle_word() const noexcept { return _s; }
        tracked_ptr<detail::WidgetState> _s;
    };
    class no_bool {   // FINDING H2
    public:
        no_bool() noexcept = default;
        auto operator<=>(const no_bool&) const noexcept = default;
    private:
        friend struct detail::HandleWord;
        no_bool(detail::FromWord, const tracked_ptr<detail::WidgetState>& w) noexcept : _s(w) {}
        tracked_ptr<detail::WidgetState>& _handle_word() noexcept { return _s; }
        const tracked_ptr<detail::WidgetState>& _handle_word() const noexcept { return _s; }
        tracked_ptr<detail::WidgetState> _s;
    };
    class made_state {
    public:
        SGCL_API made_state() noexcept;
    private:
        friend struct detail::HandleWord;
        made_state(detail::FromWord, const tracked_ptr<detail::WidgetState>& w) noexcept : _s(w) {}
        tracked_ptr<detail::WidgetState>& _handle_word() noexcept { return _s; }
        const tracked_ptr<detail::WidgetState>& _handle_word() const noexcept { return _s; }
        tracked_ptr<detail::WidgetState> _s;
    };
    bool operator==(const made_state& a, const made_state& b) noexcept;
    class only_const_word {   // FINDING H2
    public:
        only_const_word() = delete;
        friend bool operator==(const only_const_word&, const only_const_word&) noexcept = default;
    private:
        friend struct detail::HandleWord;
        only_const_word(detail::FromWord, const tracked_ptr<detail::WidgetState>& w) noexcept : _s(w) {}
        const tracked_ptr<detail::WidgetState>& _handle_word() const noexcept { return _s; }
        tracked_ptr<detail::WidgetState> _s;
    };
    class two_words {
        tracked_ptr<detail::WidgetState> _a;
        tracked_ptr<detail::WidgetState> _b;
    };
    struct options {
        string name;
        tracked_ptr<detail::WidgetState> keep;
    };
    // lint-rules-grep: ok a value: the word keeps a constant table alive, compared by content (the fixture's reason)
    class value_like {
        tracked_ptr<const detail::WidgetState> _table;
    };
    class codec::reader final   // FINDING H2
    : public mixin::reader<codec::reader> {
        tracked_ptr<detail::WidgetState> _s;
    };
    template<class T>
    class box_like {   // FINDING H2
        tracked_ptr<T> _p;
    };
    class with_defaults {   // FINDING H2
    public:
        static with_defaults make(const options& o = {}) noexcept;
        void set(const options& o = {}, int n = 0) noexcept;
    private:
        tracked_ptr<detail::WidgetState> _s;
    };
    class nested_state {   // FINDING H2
        struct State;
        tracked_ptr<State> _s;
    };
    class outer {
        class hidden {
            tracked_ptr<detail::WidgetState> _s;
        };
    public:
        struct shown {   // FINDING H2
            tracked_ptr<detail::WidgetState> _s;
        };
    };
    namespace detail {
        class Inner {
            tracked_ptr<WidgetState> _s;
        };
    }
}
""",
    # a mark above a class covers H2 and R2 when a template<...> line or a split head stands between it and the name
    "sgcl/core/h2_marks.h": """#pragma once
namespace sgcl::inline v1::p {
    // lint-rules-grep: ok a value: a word keeping a constant table alive
    template<class T>
    class value_like {
        tracked_ptr<const T> _table;
    };
    // lint-rules-grep: ok a value: a word keeping a constant table alive
    class SGCL_API
    split_head {
        tracked_ptr<const int> _table;
    };
    template<class T>
    // lint-rules-grep: ok a value: the mark on the head's own line
    class head_line_mark {
        tracked_ptr<const T> _table;
    };
    // a comment, no mark
    template<class T>
    class unmarked {   // FINDING H2
        tracked_ptr<const T> _table;
    };
}
""",
    "sgcl/core/detail/h2.h": """#pragma once
namespace sgcl::inline v1 {
    class under_detail_dir {   // FINDING S8
        tracked_ptr<int> _s;
    };
}
""",
    # ---------------------------------------------------------------- S8: detail names in the public interface
    # a base, public or not, is no finding: a public class may derive from a detail class (DESIGN 1049)
    "sgcl/core/s8_bases.h": """#pragma once
namespace sgcl::inline v1 {
    namespace detail { struct Base {}; struct B {}; }
    class a : detail::Base {};
    class b : public mixin::m<b>, private detail::B {};   // FINDING I9
    class c
    : protected detail::Base
    , public mixin::m<c> {};
    class d
    : private detail::B {};
    struct e : detail::Base {};
    class f
    : public mixin::m<f>
    , public detail::B {};
    template<class T>
    class g<T*> final
    : private detail::Base
    , public detail::B {};
}
""",
    # the handle protocol's members are private: a public one names detail as any other member does
    "sgcl/core/s8_protocol.h": """#pragma once
namespace sgcl::inline v1 {
    class handle {
    public:
        handle() noexcept = default;
        explicit operator bool() const noexcept;
        friend bool operator==(const handle&, const handle&) noexcept = default;
        handle(detail::FromWord, const tracked_ptr<detail::State>& w) noexcept;   // FINDING S8
        const tracked_ptr<detail::State>& _handle_word() const noexcept;   // FINDING S8
    private:
        friend struct detail::HandleWord;
        handle(detail::FromWord, int w) noexcept;
        tracked_ptr<detail::State>& _handle_word() noexcept;
        tracked_ptr<detail::State> _s;
    };
    struct open_handle {
        open_handle(detail::FromWord, int w) noexcept;   // FINDING S8
    };
}
""",
    # a template's parameter list with its default arguments is no finding: the parameters' public names are spelled
    # at the call
    "sgcl/core/s8_defaults.h": """#pragma once
namespace sgcl::inline v1 {
    template<class T, class A = detail::Alloc<T>> class s3 {};
    template<class F, typename P = detail::OnError>
    auto call(F f, P is_failure = {});
    template<class T, class U = int, int N = detail::count> class quiet {};
    template<class T> requires detail::Small<T> class constrained {};
    template<class T, class A = detail::Alloc<T>> class declared;
    template<detail::CompatibleRange<int> R> void append_range(R&& r);
    class outer {
    public:
        template<class K = detail::Key> void find(const K& k);
    private:
        template<class K = detail::Key> void lookup(const K& k);
    };
}
""",
    # a function's parameter or result spells detail::, in every form a function is declared; what names a detail type
    # by its public name, an object, a field and a using-declaration are no findings
    "sgcl/core/s8_functions.h": """#pragma once
namespace sgcl::inline v1 {
    namespace detail { struct Opts {}; struct Iter {}; template<int N> struct Fn {}; struct Base { int size() const; }; }
    using options = detail::Opts;
    options load(const options& o);
    inline detail::Opts make_options() { return {}; }   // FINDING S8
    inline constexpr detail::Fn<0> category_of{};
    class walker
    : public detail::Base {
    public:
        using detail::Base::size;
        using iterator = detail::Iter;
        iterator begin() const;
        explicit operator detail::Opts() const;   // FINDING S8
        bool operator==(const detail::Opts& o) const;   // FINDING S8
        options operator()(int x) const;
        auto next() const -> detail::Iter;   // FINDING S8
        walker(detail::Tag) = delete;   // FINDING S8
        static constexpr detail::Fn<1> is_upper{};
        detail::Opts field;
        void (*hook)(detail::Opts);
    };
}
""",
    "sgcl/core/s8_braces.h": """#pragma once
namespace sgcl::inline v1 {
    namespace detail { struct X {}; }
    struct opts { int a = 0; };
    void f(detail::X x = {});   // FINDING S8
    detail::X first(const opts& o = {});   // FINDING S8
    void second(detail::X x, const opts& o = {});   // FINDING S8
    void nested(const opts& o = {{1}}, detail::X x = detail::X{});   // FINDING S8
    inline void bodied(detail::X x = {}) {}   // FINDING S8
    void lambda(int (*f)(int) = [](int v) { return v; }, detail::X x = {});   // FINDING S8
    void public_only(const opts& o = {}, int n = detail::count({}));
    inline constexpr auto table = make({1, 2});
    class c {
    public:
        c& operator+=(const detail::X& x);   // FINDING S8
        c& operator=(const detail::X& x);   // FINDING S8
        void with_default(detail::X x = {});   // FINDING S8
        void fine(const opts& o = {});
    };
    struct w {
        w& operator-=(const detail::X& x);   // FINDING S8
        w& operator*=(const detail::X& x);   // FINDING S8
        w& operator/=(const detail::X& x);   // FINDING S8
        w& operator%=(const detail::X& x);   // FINDING S8
        w& operator&=(const detail::X& x);   // FINDING S8
        w& operator|=(const detail::X& x);   // FINDING S8
        w& operator^=(const detail::X& x);   // FINDING S8
        w& operator <<= (detail::X x);   // FINDING S8
        w& operator -= (int x);
    };
    namespace broken {
        void open_list( { }
        detail::X after_it();   // FINDING S8
    }
}
""",
    "sgcl/core/s8.h": """#pragma once
namespace sgcl::inline v1 {
    namespace detail { struct Opts {}; struct Iter {}; template<class T> concept Small = true; struct Tag {}; struct Base {}; }
    using options = detail::Opts;
    inline constexpr detail::Opts defaults{};
    class reader : public detail::Base {
    public:
        using families = detail::Families<reader>;
        using iterator = detail::Iter;
        detail::Iter begin() const;   // FINDING S8
        void set(const detail::Opts& o);   // FINDING S8
        void tagged(detail::Tag, int x);   // FINDING S8
        template<class T> requires detail::Small<T> && (sizeof(T) > 1) void put(T x);
        template<class T> void get(T x) const requires detail::Small<T>;
        void wait(detail::Small auto&& lock);
        reader(int x = detail::default_x()) noexcept(detail::nothrow<int>);
        reader(long x) : _o(detail::make()) {}
        explicit(detail::allocates<int>()) reader(short x);
        friend bool operator==(const reader&, const detail::Opts&);
        static_assert(detail::Small<int>);
        reader(detail::FromWord, const tracked_ptr<State>& w) noexcept;   // FINDING S8
    protected:
        detail::Iter shared() const;
    private:
        friend struct detail::HandleWord;
        detail::Opts _o;
        detail::Iter hidden() const;
    public:
        tracked_ptr<detail::Opts>& _handle_word() noexcept;   // FINDING S8
    };
    class codec::writer final
    : public detail::Base {
    };
    template<class T> concept small = detail::Small<T> && requires(T t) { { t.f() } -> detail::Small; } && detail::Small<T>;
    template<std::input_iterator It> flat(It, It) -> flat<detail::IterKey<It>>;
    secret_bytes detail::Access::bytes(const void* p) noexcept { return {}; }
    template<> struct detail::Spec<reader> {};
    namespace detail::more { struct X {}; }
    namespace detail { struct Alloc2 {}; }
    void fill(const string& s = detail::empty(), int n = detail::count);
    reader make_reader(const detail::Opts& o);   // FINDING S8
    auto make_iter() -> detail::Iter;   // FINDING S8
    using detail::md::extents;
}
namespace sgcl::detail {
    struct Ok { detail::Iter i; };
}
namespace std {
    template<> struct hash<sgcl::reader> { size_t operator()(const sgcl::detail::Opts&) const; };
}
""",
    "sgcl/core/detail/s8_types.h": """#pragma once
namespace sgcl::inline v1 {
    namespace detail { struct Fine {}; using FineAlias = int; }
    struct public_thing {   // FINDING S8
        int n;
    };
    enum class mode { a, b };   // FINDING S8
    using alias_here = int;   // FINDING S8
    class forward_only;
}
namespace std {
    template<> struct hash<sgcl::public_thing> {};
}
""",
    "docs/sgcl/core/s8/README.md": """# sgcl::s8

```cpp
#include <sgcl/core/s8.h>
template<detail::CompatibleRange<T> R>
void append_range(R&& r);
using iterator = detail::Iter;
detail::Iter begin() const;                                  // FINDING S8
void configure(detail::Opts o = {});                         // FINDING S8
options& operator+=(const detail::Opts& o);                  // FINDING S8
static constexpr detail::Fn<1> is_upper{};
```

Prose may name `detail::Opts` where it explains a limit.

```cpp
#include <sgcl/core/s8.h>
int main() { sgcl::detail::Opts o; }
```
""",
    "docs/tools/s8.md": """# a tool's page

```cpp
sgcl::detail::Opts a fixture's shape;
```
""",
    # ---------------------------------------------------------------- E13: an error's message() and its stored text
    "sgcl/demo/error.h": """#pragma once
namespace sgcl::inline v1::demo {
    class error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        string message() const noexcept;
    private:
        string _detail;
        string _path;
        size_t _offset;
    };
    class quiet_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        string message() const noexcept;
    private:
        string _detail;
    };
    class inline_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        string message() const noexcept {   // FINDING E13
            return _message;
        }
    private:
        string _message;
    };
    class escaped_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        string message() const noexcept {
            return string(sgcl::detail::escape_controls(_message.as_string_view()));
        }
    private:
        string _message;
    };
    class literal_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        string message() const noexcept {
            return string(_reason);
        }
    private:
        const char* _reason;
    };
    class sized_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        string message() const noexcept {
            std::string m;
            m.reserve(_detail.size() + 8);
            if (!_detail.empty()) {
                sgcl::detail::append_escaped_controls(m, std::string_view(_detail.data(), _detail.size()));
            }
            return string(m);
        }
    private:
        string _detail;
    };
    class marked_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        // lint-rules-grep: ok the text is escaped where it is stored (marked_error's constructor, escape_controls)
        string message() const noexcept {
            return _message;
        }
    private:
        string _message;
    };
    struct record {
        string message() const { return _text; }
        string _text;
    };
    // a container member walked by a range-for: its loop variable is read as the member is (DESIGN 1036)
    class walked_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        string message() const {
            std::string s;
            for (const auto& n : _names) {
                sgcl::detail::append_escaped_controls(s, n.as_string_view());
            }
            return string(s);
        }
    private:
        vector<string> _names;
    };
    class walked_raw_error {
    public:
        using families = sgcl::families<sgcl::family::error>;
        string message() const {   // FINDING E13
            std::string s;
            for (const auto& n : _names) {
                s += n.as_string_view();
            }
            return string(s);
        }
    private:
        vector<string> _names;
    };
}
""",
    "src/demo/error.cpp": """namespace sgcl::inline v1::demo {
    string error::message() const noexcept {   // FINDING E13
        std::string m = "offset " + std::to_string(_offset);
        if (!_path.empty()) {
            detail::append_escaped_controls(m, _path.as_string_view());
        }
        m.append(_detail.data(), _detail.size());
        return string(m);
    }

    string quiet_error::message() const noexcept {
        return string(detail::escape_controls(_detail.as_string_view()));
    }
}
""",
    # ---------------------------------------------------------------- R2: a handle's state releasing a resource
    "sgcl/demo/handles.h": """#pragma once
namespace sgcl::inline v1::demo {
    namespace detail { struct WatchState; struct TimerState; struct PlainState; struct QueueState; struct PointedState; struct BareState; }
    class watcher {   // FINDING H2 R2
        tracked_ptr<detail::WatchState> _s;
    };
    class closable {   // FINDING H2
    public:
        void close() const noexcept;
    private:
        tracked_ptr<detail::TimerState> _s;
    };
    class timer {   // FINDING H2 R2
        tracked_ptr<detail::TimerState> _s;
    };
    class nested {   // FINDING H2 R2
        struct State;
        tracked_ptr<State> _s;
    };
    class plain {   // FINDING H2
        tracked_ptr<detail::PlainState> _s;
    };
    // a member's close() is the member's own (a channel, a queue): no system resource (DESIGN 1036)
    class queued {   // FINDING H2
        tracked_ptr<detail::QueueState> _s;
    };
    class pointed {   // FINDING H2
        tracked_ptr<detail::PointedState> _s;
    };
    // the system's close called unqualified is one
    class bare_closer {   // FINDING H2 R2
        tracked_ptr<detail::BareState> _s;
    };
    // close() declared in slog's form (an export macro, const noexcept): the handle has its close()
    class socket_handle {   // FINDING H2
    public:
        SGCL_API void close() const noexcept;
    private:
        tracked_ptr<detail::BareState> _s;
    };
    // lint-rules-grep: ok a fixture's watcher whose descriptor the program closes (the reason of the fixture)
    class marked_watcher {
        tracked_ptr<detail::WatchState> _s;
    };
    // lint-rules-grep: ok a fixture's watcher template whose descriptor the program closes (the reason of the fixture)
    template<class T>
    class marked_template_watcher {
        tracked_ptr<detail::WatchState> _s;
    };
    // lint-rules-grep: ok a fixture's watcher whose head is split (the reason of the fixture)
    class SGCL_API
    marked_split_watcher final {
        tracked_ptr<detail::WatchState> _s;
    };
}
namespace sgcl::inline v1::other {
    namespace detail { struct WatchState; }
    class same_name {   // FINDING H2
        tracked_ptr<detail::WatchState> _s;
    };
}
""",
    "src/demo/handles.cpp": """namespace sgcl::inline v1::demo::detail {
    struct WatchState {
        int fd = -1;
        ~WatchState();
    };
    WatchState::~WatchState() {
        if (fd >= 0) {
            ::close(fd);
        }
    }
    struct TimerState {
        ~TimerState() {
            worker.request_stop();
        }
    };
    struct PlainState {
        ~PlainState() {
            std::free(p);
        }
    };
    struct QueueState {
        ~QueueState() {
            expiries.close();
        }
    };
    struct PointedState {
        ~PointedState() {
            events->close();
        }
    };
    struct BareState {
        ~BareState() {
            close(fd);
        }
    };
}
namespace sgcl::inline v1::demo {
    struct nested::State {
        ~State() {
            ::munmap(p, n);
        }
    };
}
""",
    # ---------------------------------------------------------------- I10 widened: a system header in a public header
    "sgcl/io/i10_public.h": """#pragma once
#include <unistd.h>   // FINDING I10
#include <sys/event.h>   // FINDING I10
#include <arm_neon.h>
#include <emmintrin.h>
#include <cstdint>
#include <sgcl/core/i7_string.h>
""",
    # ---------------------------------------------------------------- I14 (package 1506): a platform header in a
    # header of detail/ of sgcl/, in every branch of an #if; ISO C's, the compiler's and the forms I10 reports are
    # none; the row names the headers outside detail/ that reach it, through another detail header too; a quoted
    # name that resolves to no file of the tree is read as the angled one, by I14 in detail/ and I10 outside it
    "sgcl/demo/detail/i14.h": """#pragma once
#if defined(__linux__)
#include <sys/epoll.h>   // FINDING I14
#else
#include <sys/event.h>   // FINDING I14
#endif
#include <stdint.h>
#include <cxxabi.h>
#include <unwind.h>
#include <sanitizer/asan_interface.h>
#include <arm_neon.h>
#include <termios.h>   // FINDING I10
#include <cstdint>
#include <sgcl/demo/detail/i14_more.h>
#include "unistd.h"   // FINDING I14
""",
    "sgcl/demo/detail/i14_more.h": """#pragma once
#include <pthread.h>   // FINDING I14
""",
    "sgcl/demo/detail/i14_alone.h": """#pragma once
#include <pwd.h>   // FINDING I14
""",
    "sgcl/demo/i14.h": """#pragma once
#include <sgcl/demo/detail/i14.h>
#include "fcntl.h"   // FINDING I10
""",
    "sgcl/demo/i14_too.h": """#pragma once
#include <sgcl/demo/i14.h>
""",
    # ---------------------------------------------------------------- blanking: each literal or comment form, then
    # a name that must still be read (E10's virtual), and words inside literals that must not be
    "sgcl/core/blank.h": r"""#pragma once
namespace sgcl::detail {
    struct Blanks {
        char q = '"'; virtual void after_quote();   // FINDING E10
        const char* r1 = R"x(")x"; virtual void after_raw();   // FINDING E10
        const char* r2 = R"(
virtual "
)"; virtual void after_raw_lines();   // FINDING E10
        const char* s = "a // b"; virtual void after_slashes();   // FINDING E10
        // a line comment with /* inside
        virtual void after_comment();   // FINDING E10
        // */
        char e = '\'', f = '"'; virtual void after_escape();   // FINDING E10
        int n = 1'000'000; virtual void after_separators();   // FINDING E10
        int m = 1'0, c = '"'; virtual void after_separator();   // FINDING E10
        char u = u8'x', w = L'"'; virtual void after_prefix();   // FINDING E10
        const char* t = R"y(virtual)y" "virtual" 'v';
    };
}
""",
    # ---------------------------------------------------------------- X2
    "sgcl/async/x2.h": """#pragma once
namespace sgcl::detail {
    struct alignas(64) Slot { int n; };   // FINDING X2
    struct Counters {
        alignas(64) int counter;   // FINDING X2
        char pad[std::hardware_destructive_interference_size];   // FINDING X2
        alignas(64) std::atomic<const int*> published;   // FINDING X2
        alignas(64) const char* cursor;   // FINDING X2
        alignas(64) const char* const Fixed = "x";
    };
    alignas(64) inline constexpr unsigned char Table[4] = {1, 2, 3, 4};
    alignas(64) static const int Fixed[2] = {1, 2};
    struct alignas(config::cache_line_size) Good { int n; };
    struct alignas(128) Wide { int n; };
}
""",
    # ---------------------------------------------------------------- I12
    # a header's asm labels and their compatibility test: held where the test includes the header and a system
    # header, names the declaration and the system's symbol (as code, or as dlsym's string) and compares an address
    "sgcl/demo/detail/i12_os.h": """#pragma once
namespace sgcl::demo::detail {
    extern "C" {   // FINDING I13
        int held_call(int x) noexcept __asm__("_held");
        int held_by_dlsym(int x) noexcept __asm__("_by_dlsym");
        int named_alone(int x) noexcept __asm__("_alone_symbol");   // FINDING I12
        int not_named(int x) noexcept __asm__("_not_named");   // FINDING I12
        extern const char held_object[] __asm__("_kHeldObject");
        int split_declaration(const char* a,
                              int b) noexcept __asm__("_split");
        int split_missing(const char* a,
                          int b) noexcept __asm__("_split_missing");   // FINDING I12
        int variant(int x) noexcept __asm__("_variant$INODE64");
#if defined(__linux__)
        // lint-rules-grep: ok I12: Linux only, held on the Linux machine
        int other_system(int x) noexcept __asm__("other_system");
#endif
    }
    inline void barrier(int v) { __asm__ volatile("" : "+r"(v)); __asm__("" : "+r"(v)); }
    inline void pause() { asm("yield"); }
}
""",
    "tests/demo/i12_compat.cpp": """#include <gtest/gtest.h>
#include <dlfcn.h>
#include <sys/demo_system.h>
#include <sgcl/demo/detail/i12_os.h>
namespace d = sgcl::demo::detail;
TEST(I12, Held) {
    EXPECT_EQ(reinterpret_cast<void*>(&d::held_call), reinterpret_cast<void*>(&held));
    EXPECT_EQ(reinterpret_cast<void*>(&d::held_by_dlsym), dlsym(RTLD_DEFAULT, "by_dlsym"));
    EXPECT_EQ(d::held_object, kHeldObject);
    EXPECT_EQ(&d::split_declaration, &split);
    EXPECT_EQ(&d::variant, &variant);
    (void)d::named_alone;   // named, its symbol not: a use, not a comparison
    // not_named in a comment is no name, alone_symbol neither
}
""",
    # a test that includes its header and a system header and names both, with no address compared: no holder
    "src/demo/detail/i12_used.h": """#pragma once
namespace sgcl::demo::detail {
    extern "C" int used_call(int x) noexcept __asm__("_used");   // FINDING I12
}
""",
    "tests/demo/i12_use.cpp": """#include <gtest/gtest.h>
#include <unistd.h>
#include <src/demo/detail/i12_used.h>
TEST(I12, Used) {
    EXPECT_EQ(sgcl::demo::detail::used_call(1), used(1));
}
""",
    # a test whose only system header is <dlfcn.h>: it declares nothing of the symbol it finds
    "src/demo/detail/i12_dlfcn.h": """#pragma once
namespace sgcl::demo::detail {
    extern "C" int loader_only(int x) noexcept __asm__("_loader_only");   // FINDING I12
}
""",
    "tests/demo/i12_dlfcn.cpp": """#include <gtest/gtest.h>
#include <dlfcn.h>
#include <src/demo/detail/i12_dlfcn.h>
TEST(I12, Loader) {
    EXPECT_EQ(reinterpret_cast<void*>(&sgcl::demo::detail::loader_only), dlsym(RTLD_DEFAULT, "loader_only"));
}
""",
    # ---------------------------------------------------------------- I13 (DESIGN 1231)
    # a C-linkage name of a header of sgcl/ is `sgcl_` and the system's C name: a block is one finding at its
    # extern "C" line, a single declaration at its own, an asm-labelled declaration outside a block at its label;
    # the mark, not the _WIN32 branch, clears a block of the SDK's own declarations
    "sgcl/demo/detail/i13.h": """#pragma once
namespace sgcl::demo::detail {
    extern "C" {
        int sgcl_tcflush(int fd, int queue) noexcept __asm__("_tcflush");   // FINDING I12
        extern char sgcl_dso_handle __asm__("___dso_handle");   // FINDING I12
    }
    extern "C" {   // FINDING I13
        int sgcl_tcdrain(int fd) noexcept __asm__("_tcdrain");   // FINDING I12
        int tty_flush(int fd, int queue) noexcept __asm__("_tcflush");   // FINDING I12
#if defined(__linux__)
        // lint-rules-grep: ok I12: Linux only
        int tty_drain(int fd) noexcept __asm__("tcdrain");
#endif
    }
    extern "C" {   // FINDING I13
        extern char dso_handle __asm__("___dso_handle");   // FINDING I12
    }
    extern "C" int short_c_name(int x);   // FINDING I13
    extern "C" int sgcl_lgamma_r(double x, int* sign) noexcept __asm__("_lgamma_r");   // FINDING I12
    int short_label(int x) noexcept __asm__("_short_label");   // FINDING I12 I13
    int sgcl_long_label(int x) noexcept __asm__("_long_label");   // FINDING I12
    extern "C++" { int cpp_linkage(int x); }
    extern int plain_object;
    // extern "C" int in_a_comment();
    inline constexpr const char* text = "extern \"C\" int in_a_string();";
    inline void barrier(int v) { __asm__ volatile("" : "+r"(v)); }
}
extern "C" SGCL_API const char SGCL_ABI_SYMBOL;
#if defined(_WIN32)
struct HINSTANCE__;
namespace sgcl::demo::detail::win {
    // lint-rules-grep: ok the SDK's own declarations under its names, one entity with windows.h's
    extern "C" {
        __declspec(dllimport) void* __stdcall GetProcAddress(::HINSTANCE__* module, const char* name);
        __declspec(dllimport) unsigned long __stdcall GetLastError();
    }
    extern "C" {   // FINDING I13
        __declspec(dllimport) int __stdcall FreeLibrary(::HINSTANCE__* module);
        long long __cdecl _get_osfhandle(int fd);
    }
}
#endif
""",
    # src/ is never seen by a program: not read by I13
    "src/demo/detail/i13_src.h": """#pragma once
namespace sgcl::demo::detail {
    extern "C" int src_short_name(int x);
}
""",
    # ---------------------------------------------------------------- L2 (DESIGN 1482)
    # a test's dial of the name localhost at a port joined at run time: a literal ending in localhost: (alone, after a
    # scheme and userinfo, a space or a quote) followed by +, its closing parentheses aside, or "localhost" given to a
    # member call .at(...) or .url(...); the listener's address, a name given apart (server_name, a helper of another
    # name), a literal port, a comment, a lookup and a mark are none
    "tests/net/l2.cpp": """void dials(const net::listener& l, const Fixture& f, const Fixture* p, int port) {
    auto a = net::tcp::connect("localhost:" + std::to_string(port));   // FINDING L2
    auto b = net::tcp::connect(sgcl::string("localhost:") + to_string(port));   // FINDING L2
    auto c = web.get("https://localhost:" + std::to_string(port) + "/hi");   // FINDING L2
    auto d = imap::client::connect("imaps://alice:secret@localhost:" + std::to_string(port));   // FINDING L2
    run("curl -s --socks5-hostname 127.0.0.1:1080 http://localhost:" + std::to_string(port) + "/hi");   // FINDING L2
    raw.write("CONNECT localhost:" + std::to_string(port) + " HTTP/1.1");   // FINDING L2
    auto e = web.get(f.url("/hi", "https", "localhost"));   // FINDING L2
    auto g = web.get(f.at("localhost", "/hi"));   // FINDING L2
    auto h = web.get(p->url("ws", "localhost"));   // FINDING L2
    // the two branches of a quote and an equals sign before the name, each both ways, in spellings the tree does not use
    auto u = run("curl --url=localhost:" + std::to_string(port) + "/hi");   // FINDING L2
    auto v = run("printf %s 'localhost:" + std::to_string(port) + "'");   // FINDING L2
    auto w = run("curl --url=mylocalhost:" + std::to_string(port) + "/hi");
    auto x = run("printf %s 'mylocalhost:" + std::to_string(port) + "'");
    auto y = run("curl --url=localhost:" "80");
    auto z = run("printf %s 'localhost:" "80'");
    auto i = net::tcp::connect(l.local_endpoint().to_string());
    cfg.server_name = "localhost";
    auto j = sgcl_test::named_url("http", "localhost", port, "/go");
    auto k = net::tcp::connect("localhost:9000");
    auto m = dns::lookup("localhost");
    auto n = web.get(f.url("/hi", "https"));
    auto o = web.get(make_url(f.port(), "localhost"));
    std::string q = "localhost:" "80";
    // auto r = net::tcp::connect("localhost:" + std::to_string(port));
    bool s = host == "localhost" + suffix;
    // lint-rules-grep: ok the dial by name is the point; the listener holds both loopbacks
    auto t = net::tcp::connect("localhost:" + std::to_string(port));
}
""",
    # tests/ alone is read by L2: the same forms in src/ are none
    "src/net/l2_not_read.cpp": """void f(int port) { auto a = net::tcp::connect("localhost:" + std::to_string(port)); }
""",
    # ---------------------------------------------------------------- Q1 (DESIGN 1596)
    # a time cap of a test or a benchmark spelled as perl's alarm sent to the program (perl -e, alarm and exec in the
    # string literals of one line, raw ones too, read together: the form splits around its seconds; or perl's program
    # `alarm N; exec @ARGV` alone, an argument of a list) or as the shell's timeout(1) or gtimeout(1) at a command's
    # start, in any literal of the line, followed by its seconds and a command; the helper's form, a comment, an alarm
    # with no exec, a timeout that is a word of a message or an option, the literals of two lines apart, and a mark
    # are none
    "tests/compress/q1.cpp": """int caps(const std::string& c, int seconds) {
    std::system(("perl -e 'alarm " + std::to_string(seconds) + "; exec @ARGV' " + c).c_str());   // FINDING Q1
    run("perl -e 'alarm 60; exec @ARGV' zip -q -P secret c.zip a.txt");   // FINDING Q1
    run("(printf 'x\\\\n'; sleep 2) | perl -e 'alarm 15; exec @ARGV' openssl s_client");   // FINDING Q1
    run(R"(perl -e 'alarm 5; exec @ARGV' uconv)");   // FINDING Q1
    sgcl::vector<sgcl::string> a = {"-e", "alarm 60; exec @ARGV", "/usr/bin/dns-sd"};   // FINDING Q1
    a.push_back(sgcl::string("alarm " + std::to_string(seconds) + "; exec @ARGV"));   // FINDING Q1
    run_in(d, "x", "timeout 10 " + c);   // FINDING Q1
    run("(timeout 5 cat)");   // FINDING Q1
    run("echo '(timeout 5 s)'");
    run("echo 'a timeout 30 seconds long'");
    run("timeout 10 " + c);   // FINDING Q1
    run("sh -c 'cd x; gtimeout -s KILL 30 go test'");   // FINDING Q1
    run("printf a | timeout 5 cat");   // FINDING Q1
    run(sgcl_test::capped_command(c, 60));
    run("perl -e 'alarm 5; print 1'");
    run("exec @ARGV");
    std::string m = "the timeout 5 s past the cap";
    std::string o = "--timeout 10";
    // run("perl -e 'alarm 60; exec @ARGV' zip");
    run("perl -e 'alarm "
        "60; exec @ARGV' zip");
    // lint-rules-grep: ok the old form this test runs to show what it leaves
    run("perl -e 'alarm 1; exec @ARGV' sleep 5");
    return 0;
}
""",
    # tests/ and benchmarks/ alone are read by Q1: the same form in src/ is none
    "benchmarks/q1.cpp": """void f() { std::system("timeout 60 ./bench"); }   // FINDING Q1
""",
    "src/io/q1_not_read.cpp": """void f() { std::system("perl -e 'alarm 1; exec @ARGV' x"); }
""",
}

BARE = {"sgcl/i8_none.h", "sgcl/i8_no_copyright.h", "sgcl/i8_bom.h", "sgcl/i8_foreign.h", "benchmarks/i8.cpp",
        "tests/net/i8_late.h", "src/crypto/detail/i8_table.inc"}

CODES = ["S6", "S7", "E6", "E10", "E11", "E12", "B3", "I4", "I6", "I7", "I8", "I9", "I10", "N2", "X2", "S8", "E13", "R2", "P3", "O1", "H2", "G5",
         "I11", "W6", "I12", "I13", "L2", "I14", "Q1"]
FINDING = re.compile(r"// FINDING ((?:[A-Z]\d+\s*)+)")
REPORTED = re.compile(r"^(\S+):(\d+): (?:error|info): lint-rules-grep (\w+):", re.M)
ERRORS = re.compile(r"^(\S+):(\d+): error: lint-rules-grep (\w+):", re.M)
# the information codes (DESIGN 1050): printed as info, never baselined, never new, the exit status left alone
INFO_CODES = {"H2", "P3", "O1", "G5", "I11", "W6", "I12", "I13", "L2", "I14", "Q1"}
BAD_MARK = re.compile(r"^(\S+):(\d+): error: a lint-rules-grep mark", re.M)


def text_of(rel):
    t = FILES[rel]
    if rel.endswith((".h", ".cpp")) and rel not in BARE:
        t = HEADER + t
    return t


def write_tree(d, files=FILES):
    for rel in files:
        p = os.path.join(d, rel)
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w", encoding="utf-8") as f:
            f.write(text_of(rel))


def expected():
    out = set()
    for rel in FILES:
        for n, line in enumerate(text_of(rel).split("\n"), 1):
            m = FINDING.search(line)
            if m:
                for code in m.group(1).split():
                    out.add((rel, n, code))
    return out


def run(tool, *args):
    r = subprocess.run([sys.executable, "-I", tool] + list(args), capture_output=True, text=True, timeout=300)
    return r.returncode, r.stdout, r.stderr


def reported(out):
    """The findings printed, errors and information alike."""
    return {(m.group(1), int(m.group(2)), m.group(3)) for m in REPORTED.finditer(out)}


def errors(out):
    """The findings printed as errors: those that fail the run."""
    return {(m.group(1), int(m.group(2)), m.group(3)) for m in ERRORS.finditer(out)}


def main(argv):
    tool = os.path.join(TREE, "tools", "lint_rules_grep.py")
    keep = None
    i = 0
    while i < len(argv):
        if argv[i] == "--tool" and i + 1 < len(argv):
            tool = os.path.abspath(argv[i + 1])
            i += 2
        elif argv[i] == "--keep" and i + 1 < len(argv):
            keep = os.path.abspath(argv[i + 1])
            i += 2
        else:
            print(__doc__)
            return 2
    d = keep or tempfile.mkdtemp(prefix="lint_rules_grep_test_")
    failures = []

    def check(name, ok, detail=""):
        print("%s %s%s" % ("ok  " if ok else "FAIL", name, (": " + detail) if detail and not ok else ""))
        if not ok:
            failures.append(name)

    try:
        write_tree(d)
        baseline = os.path.join(d, "tools", "lint_rules_grep_baseline.txt")
        os.makedirs(os.path.dirname(baseline), exist_ok=True)
        want = expected()
        status, out, err = run(tool, "--root", d)
        got = reported(out)
        check("tree", status == 1 and got == want and not BAD_MARK.search(out),
              "status %d, missed %s, extra %s, %s" % (status, sorted(want - got), sorted(got - want), err.strip()[-300:]))
        for code in CODES:
            mine = {w for w in want if w[2] == code}
            check("code_%s_has_cases" % code, len(mine) >= 1, "no positive fixture")
            status, out, err = run(tool, "--root", d, "--codes", code)
            check("codes_%s" % code, reported(out) == mine and status == (0 if code in INFO_CODES else 1),
                  "status %d, missed %s, extra %s" % (status, sorted(mine - reported(out)), sorted(reported(out) - mine)))
        # S6 names its cause apart: the Windows headers' three, the GNU dialect's predefined two (DESIGN 1252)
        status, out, err = run(tool, "--root", d, "--codes", "S6")
        s6 = re.findall(r"^([\w/]+\.(?:h|cpp)):\d+: error: lint-rules-grep S6: (.*)$", out, re.M)
        gnu = [m for f, m in s6 if f.endswith("s6_gnu.h") or f.endswith("s6_gnu.cpp")]
        windows = [m for f, m in s6 if f == "sgcl/net/s6.h"]
        check("s6_causes", len(gnu) == 10 and len(windows) == 4 and len(s6) == 14
              and all("predefines in a GNU dialect" in m and "Windows" not in m for m in gnu)
              and all("of the Windows headers" in m and "GNU" not in m for m in windows), out.strip()[-600:])
        status, out, err = run(tool, "--root", d, "--codes", "Z9")
        check("unknown_code", status == 2, "status %d" % status)

        # marks: one without a reason and one with no finding
        marks = os.path.join(d, "sgcl", "core", "marks.h")
        with open(marks, "w") as f:
            f.write(HEADER + "#pragma once\nstruct M {\n    virtual void f();   // lint-rules-grep: ok\n"
                    "    int g();   // lint-rules-grep: ok nothing to excuse here\n};\n")
        status, out, err = run(tool, "--root", d)
        bad = {(m.group(1), int(m.group(2))) for m in BAD_MARK.finditer(out)}
        check("marks", status == 1 and bad == {("sgcl/core/marks.h", 8), ("sgcl/core/marks.h", 9)}
              and ("sgcl/core/marks.h", 8, "E10") in reported(out), "status %d, bad marks %s" % (status, sorted(bad)))
        status, out, err = run(tool, "--root", d, "sgcl/core/marks.h")
        bad = {(m.group(1), int(m.group(2))) for m in BAD_MARK.finditer(out)}
        check("marks_partial", bad == {("sgcl/core/marks.h", 8)}, "bad marks %s (a mark with no finding is a whole-tree check)" % sorted(bad))
        os.remove(marks)

        # the partial run of N2: the export of md.h (one in its #else branch too) seen from a run over detail/md.h
        # alone; a type of another file that nothing exports stays reported; and a run over sgcl/ reports what the
        # run over the whole tree reports in sgcl/: one set of exports, from sgcl/ alone, whatever the run reads
        status, out, err = run(tool, "--root", d, "sgcl/core/detail/md.h")
        check("partial_exports", status == 0 and not reported(out), "status %d: %s" % (status, out.strip()[-300:]))
        status, out, err = run(tool, "--root", d, "sgcl/core/detail/lent.h", "sgcl/txt/detail/segment_tables.h")
        lone = {("sgcl/core/detail/lent.h", "N2"), ("sgcl/txt/detail/segment_tables.h", "N2")}
        check("partial_not_exported", status == 1 and {(f, c) for f, _, c in reported(out)} == lone,
              "status %d: %s" % (status, sorted(reported(out))))
        status, out, err = run(tool, "--root", d, "sgcl")
        mine = {w for w in want if w[0].startswith("sgcl/")}
        check("partial_sgcl_as_whole", status == 1 and reported(out) == mine,
              "status %d, missed %s, extra %s" % (status, sorted(mine - reported(out)), sorted(reported(out) - mine)))

        # the codes of two files on a partial run: the run over the definition of a message() alone reads the
        # error's text members from sgcl/, the run over a header of handles alone reads the states' destructors
        # from src/; a finding is reported only in the files the run reads
        status, out, err = run(tool, "--root", d, "src/demo/error.cpp")
        mine = {w for w in want if w[0] == "src/demo/error.cpp"}
        check("partial_joined_e13", status == 1 and reported(out) == mine and mine,
              "status %d, missed %s, extra %s" % (status, sorted(mine - reported(out)), sorted(reported(out) - mine)))
        status, out, err = run(tool, "--root", d, "--codes", "R2", "sgcl/demo/handles.h")
        mine = {w for w in want if w[0] == "sgcl/demo/handles.h" and w[2] == "R2"}
        check("partial_joined_r2", status == 1 and reported(out) == mine and len(mine) == 4,
              "status %d, missed %s, extra %s" % (status, sorted(mine - reported(out)), sorted(reported(out) - mine)))
        # I12 on a run over the header alone reads the tests' facts from tests/; one over the test alone reports nothing
        status, out, err = run(tool, "--root", d, "--codes", "I12", "sgcl/demo/detail/i12_os.h")
        mine = {w for w in want if w[0] == "sgcl/demo/detail/i12_os.h" and w[2] == "I12"}
        check("partial_joined_i12", status == 0 and reported(out) == mine and len(mine) == 3 and " 1 marked," in out,
              "status %d, missed %s, extra %s: %s" % (status, sorted(mine - reported(out)), sorted(reported(out) - mine), out.strip()[-200:]))
        status, out, err = run(tool, "--root", d, "--codes", "I12", "tests/demo/i12_compat.cpp")
        check("partial_joined_i12_test", status == 0 and not reported(out), "status %d: %s" % (status, out.strip()[-200:]))
        # I14 on a run over a detail header alone reads the include lines of the rest of sgcl/: the two headers
        # outside detail/ reaching i14_more.h through i14.h are named; a header nothing reaches says so
        status, out, err = run(tool, "--root", d, "--codes", "I14", "sgcl/demo/detail/i14_more.h", "sgcl/demo/detail/i14_alone.h")
        mine = {w for w in want if w[0] in ("sgcl/demo/detail/i14_more.h", "sgcl/demo/detail/i14_alone.h") and w[2] == "I14"}
        check("partial_joined_i14", status == 0 and reported(out) == mine and len(mine) == 2
              and "2 headers of sgcl/ outside detail/ reach it, the first <sgcl/demo/i14.h>" in out
              and "no header of sgcl/ outside detail/ reaches it" in out,
              "status %d, missed %s, extra %s: %s" % (status, sorted(mine - reported(out)), sorted(reported(out) - mine), out.strip()[-400:]))

        # S8 as RULES 4 "Types" has it since DESIGN 1049 (round 2 of DESIGN 1043): a function's parameter or result
        # spelling detail:: alone, a base, a template's parameter list, an alias, an object and a field no findings;
        # the handle protocol's members exempt only where private (round 1, D2); a mark above a class covers H2 and
        # R2 over a template<...> line and a split head (round 1, D4: reported nothing, no bad mark, on a whole run)
        for name, rel in (("s8_bases", "sgcl/core/s8_bases.h"), ("s8_protocol_public", "sgcl/core/s8_protocol.h"),
                          ("s8_template_lists", "sgcl/core/s8_defaults.h"), ("s8_functions", "sgcl/core/s8_functions.h"),
                          ("s8_braces", "sgcl/core/s8_braces.h"), ("s8_page", "docs/sgcl/core/s8/README.md")):
            status, out, err = run(tool, "--root", d, "--codes", "S8", rel)
            mine = {w for w in want if w[0] == rel and w[2] == "S8"}
            check(name, status == (1 if mine else 0) and reported(out) == mine,
                  "status %d, missed %s, extra %s" % (status, sorted(mine - reported(out)), sorted(reported(out) - mine)))
        status, out, err = run(tool, "--root", d)
        heads = ("sgcl/core/h2_marks.h", "sgcl/demo/handles.h")
        mine = {w for w in want if w[0] in heads}
        bad = {(m.group(1), int(m.group(2))) for m in BAD_MARK.finditer(out) if m.group(1) in heads}
        check("marks_on_head", {w for w in reported(out) if w[0] in heads} == mine and not bad,
              "missed %s, extra %s, bad marks %s" % (sorted(mine - reported(out)), sorted({w for w in reported(out) if w[0] in heads} - mine), sorted(bad)))

        # the information codes (DESIGN 1050, 1025, 1091): H2, P3 and O1 printed as info with exit 0, counted apart on the summary line;
        # --no-info leaves its lines out and keeps the count
        mine = {w for w in want if w[2] in INFO_CODES}
        status, out, err = run(tool, "--root", d, "--codes", ",".join(sorted(INFO_CODES)))
        count = re.search(r", (\d+) information, ", out)
        check("information_code", status == 0 and reported(out) == mine and not errors(out) and mine
              and count is not None and int(count.group(1)) == len(mine) and " 0 new, 0 baselined," in out,
              "status %d, missed %s, extra %s: %s" % (status, sorted(mine - reported(out)), sorted(reported(out) - mine), out.strip()[-300:]))
        status, out, err = run(tool, "--root", d, "--codes", ",".join(sorted(INFO_CODES)), "--no-info")
        count = re.search(r", (\d+) information, ", out)
        check("information_no_info", status == 0 and not reported(out) and count is not None and int(count.group(1)) == len(mine),
              "status %d: %s" % (status, out.strip()[-300:]))

        # the baseline
        status, out, err = run(tool, "--root", d, "--update-baseline")
        lines = []
        if os.path.exists(baseline):   # a tool that wrote none fails the case, not the test
            with open(baseline) as f:
                lines = [l for l in f if l.strip() and not l.startswith("#")]
        gate = [w for w in want if w[2] not in INFO_CODES]
        check("baseline_written", status == 0 and len(lines) == len(gate) and not any(l.startswith(tuple(c + "\t" for c in INFO_CODES)) for l in lines),
              "status %d, %d entries for %d findings of gate codes" % (status, len(lines), len(gate)))
        status, out, err = run(tool, "--root", d)
        check("baseline_clean", status == 0 and not errors(out), "status %d: %s" % (status, out.strip()[-300:]))
        # a note at the end of a row is no part of the entry, and the next --update-baseline keeps it
        with open(baseline) as f:
            rows = f.read().split("\n")
        first = next(i for i, r in enumerate(rows) if r.startswith("S7\t"))
        rows[first] += "\t# DESIGN 963"
        with open(baseline, "w") as f:
            f.write("\n".join(rows))
        status, out, err = run(tool, "--root", d)
        check("baseline_note_read", status == 0 and not errors(out), "status %d: %s" % (status, out.strip()[-300:]))
        status, out, err = run(tool, "--root", d, "--update-baseline")
        with open(baseline) as f:
            kept = [r for r in f.read().split("\n") if r.endswith("\t# DESIGN 963")]
        check("baseline_note_kept", status == 0 and len(kept) == 1 and kept[0].startswith("S7\t"), "status %d: %s" % (status, kept))
        e10 = os.path.join(d, "sgcl", "core", "e10.h")
        with open(e10) as f:
            t = f.read()
        with open(e10, "w") as f:
            f.write(t.replace("namespace sgcl::detail {\n", "namespace sgcl::detail {\n\n\n    // two lines above\n", 1))
        status, out, err = run(tool, "--root", d)
        check("baseline_moved_lines", status == 0 and not errors(out), "status %d: %s" % (status, out.strip()[-300:]))
        with open(e10, "a") as f:
            f.write("struct New { virtual void added(); };\n")
        status, out, err = run(tool, "--root", d)
        got = errors(out)
        check("baseline_new", status == 1 and len(got) == 1 and next(iter(got))[2] == "E10", "status %d: %s" % (status, sorted(got)))
        with open(e10, "w") as f:
            f.write(t.replace("        virtual void run() = 0;   // FINDING E10\n", ""))
        status, out, err = run(tool, "--root", d)
        check("baseline_fixed", status == 0 and "matches nothing any more" in out and not errors(out),
              "status %d: %s" % (status, out.strip()[-300:]))
        status, out, err = run(tool, "--root", d, "--baselined", "--codes", "S6")
        check("baselined_listed", status == 0 and out.count(": baselined: lint-rules-grep S6:") == 14, out.strip()[-300:])

        # bad calls
        status, out, err = run(tool, "--root", d, "--update-baseline", "sgcl")
        check("update_with_path", status == 2, "status %d" % status)
        status, out, err = run(tool, "--root", d, "--update-baseline", "--codes", "E10")
        check("update_with_codes", status == 2, "status %d" % status)
        status, out, err = run(tool, "--root", d, "sgcl/none.h")
        check("missing_path", status == 2, "status %d" % status)
        empty = os.path.join(d, "empty")
        os.makedirs(os.path.join(empty, "src"), exist_ok=True)
        status, out, err = run(tool, "--root", empty)
        check("no_sgcl", status == 2, "status %d" % status)
        status, out, err = run(tool, "--root", d, "-j", "0")
        check("bad_jobs", status == 2, "status %d" % status)
        status, out, err = run(tool, "--root", d, "tests/net/go_oracle")
        check("nothing_to_read", status == 2, "status %d" % status)
        status, out, err = run(tool, "--list-codes")
        listed = re.findall(r"^([A-Z]\d+) ", out, re.M)
        check("list_codes", status == 0 and listed == CODES, "status %d: %s" % (status, listed))
        status, out, err = run(tool, "--root", d, "-j", "1")
        check("one_process", status == 0, "status %d: %s" % (status, out.strip()[-300:]))
    finally:
        if not keep:
            shutil.rmtree(d, ignore_errors=True)
    print("%d case(s) failed" % len(failures) if failures else "all cases passed")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
