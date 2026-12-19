//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// slog::verify_audit (DESIGN 625) on any bytes, and audit_file's chain
// against it. The first byte picks:
//   - even: the rest as one audit file, or as two (split at a byte the input
//     names): no crash, memory bounded (one line at a time: the default
//     parser bound of tests/fuzz/memory_bounds.txt, no row of its own);
//   - odd: records made of the input (each a JSON line of its bytes in hex)
//     written by an audit_file with a checkpoint every few records, closed:
//     the file verifies whole and signed to its end; then one byte of a line
//     before the last checkpoint changed (a position and a mask the input
//     names): the change is found, at its line or the next one (the next
//     line's audit_prev).
// The files lie in $TMPDIR, named by the process, removed after each input.
#include <sgcl/slog/audit.h>
#include <sgcl/io.h>
#include <tests/fuzz/input.h>

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <unistd.h>
#include <vector>

namespace {
    using namespace sgcl;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    std::string dir() {
        const char* t = std::getenv("TMPDIR");
        std::string d = (t && *t) ? t : "/tmp";
        if (d.back() != '/') {
            d += '/';
        }
        return d + "sgcl-fz-audit-" + std::to_string(::getpid());
    }

    crypto::ed25519::private_key& key() {
        static crypto::ed25519::private_key* k = [] {
            std::vector<uint8_t> seed(32, 3);
            return new crypto::ed25519::private_key(
                crypto::ed25519::private_key::from_seed(span<const byte>(reinterpret_cast<const byte*>(seed.data()), 32)).value());
        }();
        return *k;
    }

    void write_raw(const std::string& path, const uint8_t* p, size_t n) {
        FILE* f = std::fopen(path.c_str(), "wb");
        if (f) {
            std::fwrite(p, 1, n, f);
            std::fclose(f);
        }
    }

    std::string read_raw(const std::string& path) {
        std::string s;
        FILE* f = std::fopen(path.c_str(), "rb");
        if (!f) {
            return s;
        }
        char buf[65536];
        size_t n;
        while ((n = std::fread(buf, 1, sizeof buf, f)) > 0) {
            s.append(buf, n);
        }
        std::fclose(f);
        return s;
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 2 || size > (size_t(1) << 20)) {
        return 0;
    }
    const std::string d = dir();
    (void)io::mkdir_all(string(d));
    const std::string a = d + "/a.log";
    const std::string b = d + "/b.log";
    const auto pub = key().public_key();
    if ((data[0] & 1) == 0) {
        const uint8_t* p = data + 1;
        const size_t n = size - 1;
        if (data[0] & 2) {
            const size_t cut = n ? (size_t(data[1]) * n) / 256 : 0;
            write_raw(a, p, cut);
            write_raw(b, p + cut, n - cut);
            auto r = slog::verify_audit(vector<string>{string(a), string(b)}, pub);
            check(bool(r));
        } else {
            write_raw(a, p, n);
            auto r = slog::verify_audit(string(a), pub);
            check(bool(r));
        }
    } else if (size >= 4) {
        const uint64_t every = 1 + data[1] % 8;
        std::vector<std::string> records;
        static constexpr char hex[] = "0123456789abcdef";
        for (size_t at = 3; at < size && records.size() < 512;) {
            const size_t len = 1 + data[at] % 32;
            std::string r = "{\"n\":" + std::to_string(records.size()) + ",\"d\":\"";
            for (size_t k = at; k < at + len && k < size; ++k) {
                r += hex[data[k] >> 4];
                r += hex[data[k] & 15];
            }
            r += "\"}\n";
            records.push_back(r);
            at += len;
        }
        {
            (void)io::remove(string(a));
            auto f = slog::audit_file::open(string(a), key().clone(), {.checkpoint_every = every, .checkpoint_after = duration::zero(), .sync = false});
            check(bool(f));
            for (const auto& r : records) {
                check(bool(f->write(span<const byte>(reinterpret_cast<const byte*>(r.data()), r.size()))));
            }
            check(bool(f->close()));
        }
        auto whole = slog::verify_audit(string(a), pub);
        check(whole && !whole->broken && !whole->tail_unsigned && whole->signed_through == whole->records);
        // one byte changed before the last checkpoint (the last line is the close's)
        std::string text = read_raw(a);
        const size_t last_start = text.rfind('\n', text.size() - 2);
        if (last_start != std::string::npos && last_start > 0) {
            const size_t pos = (size_t(data[2]) * 131u + size) % last_start;
            const uint8_t mask = uint8_t(data[size - 1] | 1);
            uint64_t line = 1;
            for (size_t k = 0; k < pos; ++k) {
                line += text[k] == '\n';
            }
            text[pos] = char(uint8_t(text[pos]) ^ mask);
            write_raw(a, reinterpret_cast<const uint8_t*>(text.data()), text.size());
            auto changed = slog::verify_audit(string(a), pub);
            check(bool(changed));
            check(changed->broken.has_value());
            check(changed->broken->line <= line + 1);
        }
    }
    (void)io::remove(string(a));
    (void)io::remove(string(b));
    return 0;
}
