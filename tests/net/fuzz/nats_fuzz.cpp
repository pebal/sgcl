//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// net::nats's protocol on any bytes; the first byte picks what the rest is:
//   0  a server's bytes to the client's parser: each unit read; a message
//      with headers written back as HPUB reads the same headers; a
//      message's data the bytes after its header block, in a string of its
//      own that text() gives back (DESIGN 1037)
//   1  a header block: one that reads is written and reads the same
//   2  subjects: "filter\nsubject", validated and matched (a valid subject
//      matches itself, ">" every subject of a token or more)
//   3  an nkey seed's text, read; one that reads signs a nonce; the seed
//      reads exactly when encoding's codec (base32 without padding,
//      strict) gives 36 bytes of the seed's prefix and CRC-16, and every
//      line and last word decodes through net's constant-time road as
//      through the codec (DESIGN 1582)
// The parsers run on libFuzzer's own bytes (their end the input's) or a
// malloc'd block of exactly the bytes written, never a managed copy.
// Built with libFuzzer (tests/fuzz/run.sh tests/net/fuzz/nats_fuzz.cpp) or
// replayed by the library's own driver (tests/fuzz/driver.cpp).
#include <sgcl/net/nats.h>
#include <src/net/nats/client_state.h>
#include <src/net/nats/detail/protocol.h>
#include <sgcl/encoding/base32.h>
#include <tests/net/fuzz/secret_text_same.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

namespace {
    using namespace sgcl;
    namespace nd = sgcl::net::nats::detail;
    namespace nats = sgcl::net::nats;

    // The bytes in a malloc'd block of exactly their size
    class Exact {
    public:
        explicit Exact(std::string_view s)
        : _p(static_cast<char*>(std::malloc(s.size()))), _n(s.size()) {
            std::copy_n(s.data(), s.size(), _p);
        }

        Exact(const Exact&) = delete;
        Exact& operator=(const Exact&) = delete;

        ~Exact() {
            std::free(_p);
        }

        std::string_view view() const noexcept {
            return std::string_view(_p, _n);
        }

    private:
        char* _p;
        size_t _n;
    };

    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }

    void headers_round_trip(const nats::message& m) {
        if (!nd::nats_header_valid(m)) {
            return;
        }
        std::string block;
        nd::nats_write_headers(block, m);
        Exact b(block);
        nats::message back;
        check(nd::nats_read_headers(b.view(), back));
        check(back.headers == m.headers && back.status == m.status);
    }

    void stream(std::string_view bytes) {
        for (int i = 0; i < 64 && !bytes.empty(); ++i) {
            nd::NatsFrame f;
            const char* why = nullptr;
            long used = nd::nats_parse(bytes, 1 << 20, f, why);
            if (used <= 0) {
                check(used == 0 || why != nullptr);
                return;
            }
            check(size_t(used) <= bytes.size());
            if (f.k == nd::NatsFrame::kind::msg) {
                // the reader's head of a large message (nats_msg_head) reads the line as the parser did
                nd::NatsMsgHead h;
                const char* why_head = nullptr;
                long line = nd::nats_msg_head(bytes, 1 << 20, h, why_head);
                check(line > 0 && h.sid == f.sid && size_t(line) + h.total + 2 == size_t(used) && h.subject == f.m.subject.as_string_view() && h.reply == f.m.reply.as_string_view());
                // the data, after the header block, is a string of its own: text() is that string, no copy
                check(f.m.data.size() == size_t(h.total - h.hlen) && (f.m.data.empty() || f.m.text().data() == reinterpret_cast<const char*>(f.m.data.data())));
                check(std::string_view(reinterpret_cast<const char*>(f.m.data.data()), f.m.data.size()) == bytes.substr(size_t(line) + size_t(h.hlen), f.m.data.size()));
            }
            bytes.remove_prefix(size_t(used));
            if (f.k == nd::NatsFrame::kind::msg && (!f.m.headers.empty() || f.m.status)) {
                headers_round_trip(f.m);
            }
        }
    }

    void block(std::string_view bytes) {
        nats::message m;
        if (nd::nats_read_headers(bytes, m)) {
            headers_round_trip(m);
        }
    }

    void subjects(std::string_view text) {
        size_t cut = text.find('\n');
        std::string_view filter = text.substr(0, cut);
        std::string_view subject = cut == std::string_view::npos ? std::string_view() : text.substr(cut + 1);
        bool fv = nd::nats_subject_valid(filter, true);
        bool sv = nd::nats_subject_valid(subject, false);
        if (sv) {
            check(nd::nats_match(subject, subject));
            check(nd::nats_match(">", subject));
            check(nd::nats_subject_valid(subject, true));
        }
        if (fv && sv) {
            (void)nd::nats_match(filter, subject);
        }
    }

    void seed(std::string_view text) {
        sgcl_fuzz_secret_text::base32_lines(text);
        // the model: encoding's codec, the prefix, the CRC-16/XMODEM bit by bit
        bool model = false;
        if (text.size() <= 64) {
            auto raw = sgcl::encoding::base32::standard.without_padding().decode(text);
            if (raw && raw->size() == 36) {
                const auto* b = reinterpret_cast<const uint8_t*>(raw->data());
                uint16_t crc = 0;
                for (size_t i = 0; i < 34; ++i) {
                    crc ^= uint16_t(b[i] << 8);
                    for (int k = 0; k < 8; ++k) {
                        crc = (crc & 0x8000) != 0 ? uint16_t((crc << 1) ^ 0x1021) : uint16_t(crc << 1);
                    }
                }
                model = crc == uint16_t(b[34] | b[35] << 8) && (b[0] & 0xF8) == nd::NkeySeedPrefix;
            }
        }
        uint8_t kind = 0;
        check(nd::nats_seed(text, kind).has_value() == model);
        sgcl::string pub, sig;
        if (nd::nats_sign_nonce(text, "nonce", pub, sig)) {
            check(pub.size() == 56 && sig.size() == 86);
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    if (size < 1) {
        return 0;
    }
    std::string_view text(reinterpret_cast<const char*>(data + 1), size - 1);
    switch (data[0] % 4) {
        case 0: stream(text); break;
        case 1: block(text); break;
        case 2: subjects(text); break;
        case 3: seed(text); break;
    }
    return 0;
}
