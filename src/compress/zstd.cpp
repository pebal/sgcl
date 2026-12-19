//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/compress/zstd.h (DESIGN 570: the compiled library; tools/move_bodies.py)
#include <sgcl/compress/detail/codec_stream.h>
#include <sgcl/compress/detail/stream.h>
#include <sgcl/compress/detail/zstd_decode.h>
#include <sgcl/compress/detail/zstd_encode.h>
#include <sgcl/compress/detail/zstd_train.h>
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/compress/zstd.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/api.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <src/compress/detail/codec_stream_state.h>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

namespace sgcl::inline v1::compress {
    expected<zstd::dictionary, error> zstd::dictionary::parse(span<const byte> bytes) noexcept {
        dictionary d;
        if (bytes.empty()) {
            return d;
        }
        tracked_ptr<detail::ZstdDictionaryData> data = make_tracked<detail::ZstdDictionaryData>();
        if (const char* wrong = data->parse(detail::bytes(bytes), bytes.size())) {
            return unexpected<error>(error(errc::corrupt, 0, string(wrong)));
        }
        d._state = data;
        return d;
    }

    auto zstd::dictionary::bytes() const noexcept -> vector<byte> {
        if (!_state) {
            return {};
        }
        return detail::to_vector(_state->bytes.data(), _state->bytes.size());
    }

    auto zstd::compress(span<const byte> data, const options& o) -> vector<byte> {
        auto s = detail::ZstdSettings::of(o);
        if (s.error) {
            throw std::invalid_argument(std::string("compress::zstd: ") + s.error);
        }
        if (!o.dictionary.empty() && s.window_log > detail::ZstdStreamWindowLogMax) {
            throw std::invalid_argument("compress::zstd: a window_log of 10..30 in a writer or with a dictionary");
        }
        return _compress(data, o);
    }

    auto zstd::decompress(span<const byte> data, const options& o, const limits& l) noexcept -> expected<vector<byte>, error> {
        const uint8_t* p = detail::bytes(data);
        if (o.dictionary.empty()) {
            return detail::zstd_decompress_all(p, data.size(), l);
        }
        auto d = std::make_unique<detail::ZstdFrameDecoder>(o, l);
        return detail::decompress_with(*d, p, data.size(), l, data.size() * 4);
    }

    auto zstd::content_size(span<const byte> data) noexcept -> optional<uint64_t> {
        detail::ZstdFrameHeader h;
        bool more = false;
        if (data.size() < 4 || detail::zstd_le32(detail::bytes(data)) != detail::ZstdMagic || h.read(detail::bytes(data), data.size(), more) || more ||
            !h.has_size) {
            return nullopt;
        }
        return h.content_size;
    }

    uint32_t zstd::dictionary_id(span<const byte> data) noexcept {
        detail::ZstdFrameHeader h;
        bool more = false;
        if (data.size() < 4 || detail::zstd_le32(detail::bytes(data)) != detail::ZstdMagic || h.read(detail::bytes(data), data.size(), more) || more) {
            return 0;
        }
        return h.dictionary_id;
    }

    auto zstd::_compress(span<const byte> data, const options& o) noexcept -> vector<byte> {
        const uint8_t* p = detail::bytes(data);
        const size_t n = data.size();
        detail::LentOutput lent;   // the thread's room, kept from call to call
        std::vector<uint8_t>& out = lent.out();
        out.reserve(n + n / 128 + 64);
        if (o.dictionary.empty()) {
            detail::zstd_compress_frame(out, detail::ZstdSettings::of(o), p, n);
        } else {
            auto enc = std::make_unique<detail::ZstdFrameEncoder>(o, n);
            const uint64_t size = n;
            enc->start(out, &size);
            enc->write(p, n, out);
            enc->finish(out);
        }
        return detail::to_vector(out.data(), out.size());
    }

    expected<zstd::dictionary, compress::error> zstd::dictionary::train(const vector<slice<const byte>>& samples, size_t size,
                                                                              const train_options& o) {
        if (size < 256) {
            throw std::invalid_argument("compress::zstd::dictionary::train: a size of 256 bytes or more");
        }
        if (o.level < 1 || o.level > 22 || (o.k && (o.k < 16 || o.k > 2048)) || (o.d != 6 && o.d != 8)) {
            throw std::invalid_argument("compress::zstd::dictionary::train: a level of 1..22, k of 16..2048 or 0, d of 6 or 8");
        }
        detail::ZstdSamples s;
        size_t total = 0;
        for (const auto& x : samples) {
            total += x.size();
        }
        if (samples.size() < 5 || total < 8) {
            return unexpected<error>(compress::detail::no_place(errc::invalid_argument, string("zstd: too few samples to train a dictionary on")));
        }
        s.bytes.resize(total + 8);
        s.ends.reserve(samples.size());
        size_t at = 0;
        for (const auto& x : samples) {
            sgcl::detail::copy_bytes(s.bytes.data() + at, detail::bytes(x), x.size());
            at += x.size();
            s.ends.push_back(at);
        }
        const uint32_t id = o.id ? o.id : detail::zstd_random_dictionary_id();
        const size_t n = samples.size();
        auto too_small = [] {
            return unexpected<error>(compress::detail::no_place(
                errc::invalid_argument, string("zstd: a size too small for the dictionary's tables and 8 bytes of content")));
        };
        // the bytes made a dictionary; false when they do not parse
        auto make = [&](const std::vector<uint8_t>& bytes, dictionary& d) {
            d._state = make_tracked<detail::ZstdDictionaryData>();
            return d._state->parse(bytes.data(), bytes.size()) == nullptr && d._state->has_entropy;
        };
        // a content made a dictionary of at most `size` bytes: the content's
        // first bytes dropped when the tables leave no room for all of it,
        // down to the 8 bytes its third repeat offset reaches back into
        // (RFC 8878 §5: every repeat offset within the content), a shorter
        // one filled to them; empty when the tables leave no room for those 8
        // (audit compress-enc 5)
        constexpr size_t least = 8;
        auto finish = [&](std::vector<uint8_t> content, size_t first, size_t last) {
            if (content.size() < least) {
                // the samples hold less worth keeping (a few bytes, no d-mer
                // twice): the content filled to 8 bytes with their last bytes,
                // of which there are 8 at least
                const size_t need = least - content.size();
                const uint8_t* end = s.bytes.data() + s.total();
                content.insert(content.begin(), end - need, end);
            }
            auto dict = detail::zstd_finish_dictionary(content, s, first, last, o.level, id);
            // the tables' size changes a little with the content they are counted with
            while (dict.size() > size && content.size() > least) {
                const size_t drop = std::min(content.size() - least, dict.size() - size + 16);
                content.erase(content.begin(), content.begin() + std::ptrdiff_t(drop));
                dict = detail::zstd_finish_dictionary(content, s, first, last, o.level, id);
            }
            if (dict.size() > size) {
                dict.clear();
            }
            return dict;
        };
        if (o.k) {
            detail::ZstdCover cover(s, 0, n, o.d);
            auto bytes = finish(cover.content(size, o.k), 0, n);
            dictionary d;
            if (bytes.empty() || !make(bytes, d)) {
                return too_small();
            }
            return d;
        }
        // k searched: trained on the first three quarters, measured on the rest
        const size_t split = std::max<size_t>(1, std::min(n - 1, n * 3 / 4));
        detail::ZstdCover cover(s, 0, split, o.d);
        size_t best = SIZE_MAX;
        std::vector<uint8_t> best_content;
        for (unsigned k = 50; k <= 2000; k += (2000 - 50) / 4) {
            auto content = cover.content(size, k);
            auto bytes = finish(content, 0, split);
            dictionary candidate;
            if (bytes.empty() || !make(bytes, candidate)) {
                continue;   // no room for the tables with this content
            }
            const auto& data = *candidate._state;
            detail::ZstdSampleRunner runner(data.content_data(), data.content_size(), s, split, n, o.level);
            const size_t total_out = runner.measure(data);
            if (total_out < best) {
                best = total_out;
                best_content = std::move(content);
            }
        }
        auto bytes = finish(std::move(best_content), 0, n);
        dictionary d;
        if (bytes.empty() || !make(bytes, d)) {
            return too_small();
        }
        return d;
    }
}

namespace sgcl::inline v1::compress {
    auto zstd::compress(span<const byte> data) noexcept -> vector<byte> {
        return _compress(data, options{});
    }

    auto zstd::decompress(span<const byte> data) noexcept -> expected<vector<byte>, error> {
        return decompress(data, options{}, limits{});
    }

    auto zstd::decompress(span<const byte> data, const limits& l) noexcept -> expected<vector<byte>, error> {
        return decompress(data, options{}, l);
    }

    auto zstd::decompress(span<const byte> data, const options& o) noexcept -> expected<vector<byte>, error> {
        return decompress(data, o, limits{});
    }
}

// The streams' bodies, instantiated for this format (detail/codec_stream_state.h), exported: the
// public classes inherit these members, which the instantiation's mark
// exports (template arguments hidden in the library would hide them; DESIGN 931)
namespace sgcl::inline v1::compress::detail {
    template class SGCL_API CodecWriter<zstd::writer, ZstdFrameEncoder, zstd::options>;
    template class SGCL_API CodecReader<zstd::reader, ZstdFrameDecoder, zstd::options>;
}

namespace sgcl::inline v1::io::detail {
    template<>
    const WriterTable& writer_table<compress::detail::CodecWriterState<compress::detail::ZstdFrameEncoder, compress::zstd::options>>() noexcept {
        return make_writer_table<compress::detail::CodecWriterState<compress::detail::ZstdFrameEncoder, compress::zstd::options>>();
    }

    template<>
    const ReaderTable& reader_table<compress::detail::CodecReaderState<compress::detail::ZstdFrameDecoder, compress::zstd::options>>() noexcept {
        return make_reader_table<compress::detail::CodecReaderState<compress::detail::ZstdFrameDecoder, compress::zstd::options>>();
    }
}
