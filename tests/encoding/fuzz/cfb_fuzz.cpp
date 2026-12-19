//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The compound file ([MS-CFB]) on any bytes. The first byte chooses: the
// input whole as a file (any bytes: no crash, the limits held, every stream
// read whole and as a reader in pieces the same; a file that reads is
// written again and read equal: its entries, its streams' bytes), or the
// input as the entries of a writer (paths and sizes from its bytes):
// read(write(entries)) == entries, and a prefix of the file written (cut
// at a place the input's last two bytes choose) either refused or read
// with the whole file's entries and every stream's bytes the same: no
// byte past the file's end made up (package 1599).
//
//   tests/fuzz/run.sh tests/encoding/fuzz/cfb_fuzz.cpp 300
#include <tests/fuzz/input.h>
#include <tests/fuzz/memory.h>
#include <sgcl/encoding/compound_file.h>

#include <cstring>
#include <string>
#include <vector>

namespace {
    using namespace sgcl;
    using sgcl::encoding::compound_file;
    using sgcl::encoding::compound_file_writer;

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    // Every stream of f read as a reader in pieces of `piece`, up to
    // min(its size, 8 x the input) bytes, whether stream() takes it or not
    // (a declared size past max_stream or the file reaches the reader: it
    // ends cleanly or with an error); read whole too: the same bytes
    void read_streams(const compound_file& f, size_t piece, size_t input) {
        for (const auto& e : f.entries()) {
            if (e.storage) {
                continue;
            }
            auto whole = f.stream(e.path);
            if (whole) {
                check(whole->size() == e.size);
                sgcl_fuzz::output(whole->size() + 64);
            }
            auto r = f.open_stream(e.path);
            check(r.has_value());
            std::vector<std::byte> buf(piece);
            uint64_t cap = std::min<uint64_t>(e.size, uint64_t(8) * input);
            uint64_t at = 0;
            while (at < cap) {
                auto n = r->read(span<std::byte>(buf.data(), size_t(std::min<uint64_t>(buf.size(), cap - at))));
                if (!n) {
                    check(!whole);   // a stream read whole never fails as a reader
                    break;
                }
                if (*n == 0) {
                    break;
                }
                if (whole) {
                    check(at + *n <= whole->size() && std::memcmp(buf.data(), whole->data() + at, *n) == 0);
                }
                at += *n;
            }
            check(!whole || at == std::min<uint64_t>(whole->size(), cap));
            sgcl_fuzz::output(size_t(at) + 64);
        }
    }

    // f written again and read: the same entries and bytes
    void rewrite(const compound_file& f, const encoding::compound_file::limits& l) {
        compound_file_writer w;
        for (const auto& e : f.entries()) {
            if (e.storage) {
                check(w.add_storage(e.path).has_value());
            } else {
                auto data = f.stream(e.path);
                if (!data) {
                    return;
                }
                check(w.add_stream(e.path, std::move(*data)).has_value());
            }
        }
        auto bytes = w.to_bytes();
        check(bytes.has_value());
        auto g = compound_file::read(bytes->as_slice(), l);
        check(g.has_value());
        check(g->entries().size() == f.entries().size());
        for (size_t i = 0; i < f.entries().size(); ++i) {
            const auto& a = f.entries()[i];
            const auto& b = g->entries()[i];
            check(a.path == b.path && a.storage == b.storage && a.size == b.size);
            if (!a.storage) {
                auto x = f.stream(a.path);
                auto y = g->stream(b.path);
                check(x && y && x->size() == y->size() && (x->empty() || std::memcmp(x->data(), y->data(), x->size()) == 0));
            }
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 2) {
        return 0;
    }
    encoding::compound_file::limits l;
    l.max_entries = 4096;
    l.max_stream = 4u << 20;
    if (data[0] & 1) {
        const sgcl_fuzz::exact input(data + 1, size - 1);   // the owner the kept slice holds (DESIGN 825, 832)
        auto f = compound_file::read(input.bytes(), l);
        if (!f) {
            return 0;
        }
        read_streams(*f, 1 + data[0] % 97, size);
        rewrite(*f, l);
        return 0;
    }
    // entries from the bytes: [kind+depth][name length][name][size: 2 bytes x 64]...
    compound_file_writer w;
    struct Made {
        std::string path;
        bool storage;
        std::string data;
    };
    std::vector<Made> made;
    size_t i = 1;
    std::string parent;
    size_t budget = 8 * size;
    while (i + 4 <= size && made.size() < 256) {
        uint8_t kind = data[i], len = uint8_t(data[i + 1] % 40);
        i += 2;
        std::string name(reinterpret_cast<const char*>(data + i), std::min<size_t>(len, size - i));
        i += name.size();
        if (i + 2 > size) {
            break;
        }
        // a stream's size from two bytes, the streams together at most 8
        // times the input (the harness's own bytes: no more than the input justifies)
        size_t n = (size_t(data[i]) | size_t(data[i + 1]) << 8) * 64 % (budget + 1);
        budget -= std::min(budget, n);
        i += 2;
        std::string path = (kind & 2) && !parent.empty() ? parent + "/" + name : name;
        if (kind & 1) {
            if (w.add_storage(path)) {
                made.push_back({path, true, {}});
                parent = path;
            }
        } else {
            std::string bytes(n, '\0');
            for (size_t k = 0; k < n; ++k) {
                bytes[k] = char(data[(i + k * 7) % size]);
            }
            vector<std::byte> v(n);
            if (n) {
                std::memcpy(v.data(), bytes.data(), n);
            }
            if (w.add_stream(path, std::move(v))) {
                made.push_back({path, false, std::move(bytes)});
            }
        }
    }
    auto file = w.to_bytes();
    check(file.has_value());
    auto f = compound_file::read(file->as_slice(), l);
    check(f.has_value());
    // every entry made is there (storages made as needed are there too)
    for (const auto& m : made) {
        auto e = f->find(m.path);
        check(e.has_value() && e->storage == m.storage);
        if (!m.storage) {
            auto s = f->stream(m.path);
            check(s && s->size() == m.data.size() && (m.data.empty() || std::memcmp(s->data(), m.data.data(), m.data.size()) == 0));
            sgcl_fuzz::output(s->size() + 64);
        }
    }
    // a prefix of the valid file: refused, or the whole file's entries and
    // streams (only the zeros that pad its last sector may be missing)
    const size_t back = (size_t(data[size - 1]) | size_t(data[size - 2]) << 8) % file->size();
    const size_t cut = file->size() - 1 - back;
    auto p = compound_file::read(span<const std::byte>(file->data(), cut), l);
    if (p) {
        check(p->entries().size() == f->entries().size());
        for (size_t k = 0; k < f->entries().size(); ++k) {
            const auto& a = f->entries()[k];
            const auto& b = p->entries()[k];
            check(a.path == b.path && a.storage == b.storage && a.size == b.size);
            if (!a.storage) {
                auto x = f->stream(a.path);
                auto y = p->stream(b.path);
                check(x && y && x->size() == y->size() && (x->empty() || std::memcmp(x->data(), y->data(), x->size()) == 0));
            }
        }
        // what is missing is zeros alone
        for (size_t k = cut; k < file->size(); ++k) {
            check((*file)[k] == std::byte{0});
        }
    }
    return 0;
}
