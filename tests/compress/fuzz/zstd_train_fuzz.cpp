//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// zstd::dictionary::train on any samples: the input after its first two
// bytes cut into samples at every byte 0x0A, each sample in a buffer of its
// own size (tests/fuzz/input.h); the first byte the dictionary's size (256
// to 8 KB), the second its k (0: searched, else 16 + its value) and d. A
// dictionary made must be of zstd's format, at most the size, parse back
// from its bytes, and every sample compressed with it must decompress to
// itself (a trap otherwise); too few samples, or a size too small for the
// tables and 8 bytes of content, must be an error, not a crash.
#include <sgcl/compress/compress.h>
#include <tests/fuzz/input.h>

#include <cstring>
#include <memory>
#include <vector>

namespace {
    void check(bool ok) {
        if (!ok) {
            __builtin_trap();
        }
    }
}

extern "C" int LLVMFuzzerTestOneInput(const uint8_t* data, size_t size) {
    using namespace sgcl;
    if (size < 2 || size > (64u << 10)) {
        return 0;
    }
    using dictionary = compress::zstd::dictionary;
    const size_t dict_size = 256 + size_t(data[0]) * 31;
    const unsigned k = data[1] & 0x80 ? 0u : 16u + (data[1] & 0x7F) * 15u;
    const unsigned d = data[1] & 1 ? 6u : 8u;
    vector<slice<const std::byte>> samples;   // each part in a buffer of its exact size, held by its slice's owner (tests/fuzz/input.h)
    size_t at = 2;
    for (size_t i = 2; i <= size; ++i) {
        if (i == size || data[i] == 0x0A) {
            samples.push_back(sgcl_fuzz::exact(data + at, i - at).bytes());
            at = i + 1;
        }
    }
    auto trained = dictionary::train(samples, dict_size, {.id = 1234, .level = 3, .k = k, .d = d});
    size_t total = 0;
    for (const auto& s : samples) {
        total += s.size();
    }
    if (samples.size() < 5 || total < 8) {
        check(!trained);
        return 0;
    }
    if (!trained) {
        // a size whose tables leave no room for the 8 bytes of content the
        // repeat offsets reach into (audit compress-enc 5): the tables are
        // a few hundred bytes at most
        check(trained.error().code() == compress::errc::invalid_argument && dict_size < 512);
        return 0;
    }
    auto b = trained->bytes();
    check(b.size() <= dict_size);
    check(trained->id() == 1234);
    sgcl_fuzz::exact copy(b.data(), b.size());
    auto again = dictionary::parse(span<const std::byte>(reinterpret_cast<const std::byte*>(copy.data()), copy.size()));
    check(again && again->id() == 1234 && again->size() == trained->size());
    for (const auto& s : samples) {
        auto f = compress::zstd::compress(s, {.dictionary = *trained});
        sgcl_fuzz::exact frame(f.data(), f.size());
        auto back = compress::zstd::decompress(span<const std::byte>(reinterpret_cast<const std::byte*>(frame.data()), frame.size()), {.dictionary = *again});
        check(back && back->size() == s.size() && (s.empty() || std::memcmp(back->data(), s.data(), s.size()) == 0));
    }
    return 0;
}
