//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The 7z writer on what the input says: its first bytes pick the method,
// the level (0..3, to keep a run short), solid or not, a small solid block
// and the automatic filters; the rest is a list of entries — a kind byte
// (file, directory, link, a file written in pieces), a name and data of
// lengths the input gives. The archive, written into a buffer, is read
// back and must hold every entry as written, data and kinds, unless the
// writer kept an error (a name it refuses), which the call that met it
// returns and every later one, close() too. The entries go in by every
// operation of the archive writer's family (DESIGN 1023): add at the call
// and async_add's task, a directory by add_directory or by its name's
// trailing '/', create's stream; closed by close() or async_close().
//
//   tests/fuzz/run.sh tests/compress/fuzz/sevenzip_writer_fuzz.cpp 300
#include <sgcl/compress/sevenzip.h>
#include <tests/fuzz/input.h>

#include <string>
#include <vector>

namespace {
    using namespace sgcl;

    struct Input {
        const uint8_t* p;
        size_t n;
        size_t at = 0;

        uint8_t byte() {
            return at < n ? p[at++] : 0;
        }

        std::string bytes(size_t k) {
            k = std::min(k, n - at);
            std::string s(reinterpret_cast<const char*>(p + at), k);
            at += k;
            return s;
        }
    };

    struct Written {
        std::string name;
        std::string data;
        int kind;   // 0 file, 1 directory, 2 link
    };
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    Input in{data, size};
    uint8_t flags = in.byte();
    compress::sevenzip::options o;
    o.method = compress::sevenzip::method(flags % 6);   // bzip2 the sixth
    o.level = (flags >> 3) & 3;
    o.solid = !(flags & 0x20);
    o.auto_filters = flags & 0x40;
    o.solid_block = (flags & 0x80) ? 3000 : 0;
    io::buffer b;
    std::vector<Written> written;
    {
        compress::sevenzip::writer w(b, o);
        bool failed = false;
        // each call's answer: an error only when kept, the first one the
        // writer's own; nothing after it but that error
        auto answered = [&](bool ok) {
            if (ok == bool(w.last_error())) {
                __builtin_trap();
            }
            failed = !ok;
        };
        while (in.at < in.n && written.size() < 64 && !failed) {
            const uint8_t pick = in.byte();
            uint8_t kind = pick % 4;
            const bool task = pick & 0x10;
            std::string name = in.bytes(in.byte() % 24);
            size_t len = size_t(in.byte()) * 17 + in.byte();
            std::string body = in.bytes(len);
            // the names the reader gives back: no trailing '/', and one name
            // once (the test compares by position)
            while (name.size() > 1 && name.back() == '/') {
                name.pop_back();
            }
            // the data from a buffer of its own size outside the managed
            // heap (tests/fuzz/input.h), so that ASan sees an overread of
            // the encoder; the name is a string (the writer takes no other)
            const sgcl_fuzz::exact data(body);
            if (kind == 1) {
                if (task && !name.empty()) {
                    answered(w.add(string(name + "/"), {}).has_value());   // a directory by its '/' (DESIGN 1023)
                } else {
                    answered(w.add_directory(string(name)).has_value());
                }
                written.push_back({name, "", 1});
            } else if (kind == 2) {
                compress::sevenzip::entry_info info;
                info.symlink = true;
                answered((task ? w.async_add(string(name), data.bytes(), info).wait() : w.add(string(name), data.bytes(), info)).has_value());
                written.push_back({name, body, 2});
            } else if (kind == 3) {
                auto e = w.create(string(name));
                answered(e.has_value());
                if (e) {
                    for (size_t i = 0; i < body.size(); i += 7) {
                        const sgcl_fuzz::exact piece(std::string_view(body).substr(i, 7));
                        (void)e->write(piece.bytes());
                    }
                }
                written.push_back({name, body, 0});
            } else {
                answered((task ? w.async_add(string(name), data.bytes()).wait() : w.add(string(name), data.bytes())).has_value());
                written.push_back({name, body, 0});
            }
        }
        auto r = (size & 1) ? w.async_close().wait() : w.close();
        if (!w.is_closed() || bool(r) == bool(w.last_error())) {
            __builtin_trap();
        }
        if (!r) {
            // a name the writer refuses (empty, a NUL, not UTF-8, leaving the
            // directory) is its first error
            if (r.error().code() != compress::errc::invalid_argument) {
                __builtin_trap();
            }
            return 0;
        }
    }
    auto a = compress::sevenzip::archive::from(b.data());
    if (!a) {
        __builtin_trap();
    }
    auto entries = a->entries();
    if (entries.size() != written.size()) {
        __builtin_trap();
    }
    for (size_t i = 0; i < written.size(); ++i) {
        const auto& e = entries[i];
        const auto& x = written[i];
        if (std::string(e.name.as_string_view()) != x.name || e.is_directory != (x.kind == 1) || e.is_symlink() != (x.kind == 2)) {
            __builtin_trap();
        }
        auto d = a->read(e);
        if (!d || std::string(reinterpret_cast<const char*>(d->data()), d->size()) != x.data) {
            __builtin_trap();
        }
    }
    return 0;
}
