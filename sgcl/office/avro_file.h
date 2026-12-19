//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/encoding/error.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/office/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/generator.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/avro.h>

#include <cstdint>
#include <ranges>
#include <type_traits>

// Avro object container files (Apache Avro 1.12, "Object Container Files"):
// the header (magic, metadata with the schema and the codec, a sync
// marker) and blocks of records, each block compressed by the codec
namespace sgcl::inline v1::office {
    enum class avro_codec : uint8_t {
        null,
        deflate,
        snappy,
        zstd,
        bzip2,
        xz
    };

    struct avro_write_options {
        avro_codec codec = avro_codec::deflate;
        int level = 0;                                  // the codec's level; 0: its default
        uint64_t block_bytes = uint64_t(64) << 10;      // the records gathered into a block before it is written
        sorted_map<string, vector<byte>> metadata;      // more of the header's metadata (names not starting "avro.")
    };

    // A container read a block at a time: the header when it is opened, a
    // block of records in memory while its records are read. A handle of one
    // word; every operation of an empty one (default-constructed) throws
    // std::logic_error at the call
    class avro_file_reader {
    public:
        [[nodiscard]] SGCL_API static expected<avro_file_reader, error> open(const string& path, const encoding::avro_options& o = {});

        // std::invalid_argument when in is empty, before anything is made
        [[nodiscard]] SGCL_API static expected<avro_file_reader, error> open(const io::reader& in, const encoding::avro_options& o = {});

        // The writer's schema (the header's avro.schema)
        SGCL_API const encoding::avro_schema& schema() const;

        SGCL_API sorted_map<string, vector<byte>> metadata() const;

        // The records as values of T; a failure is the last element
        template<class T>
        generator<expected<T, error>> read(const mapper<T>& m = mapper<T>()) const {
            return _read<T>(sgcl::io::detail::held(_s, "office::avro_file_reader"), nullopt, m);
        }

        // The records as values of T, read through a reader's schema (resolution)
        template<class T>
        generator<expected<T, error>> read(const encoding::avro_schema& reader, const mapper<T>& m = mapper<T>()) const {
            return _read<T>(sgcl::io::detail::held(_s, "office::avro_file_reader"), reader, m);
        }

        // The records as json values of the JSON encoding
        SGCL_API generator<expected<encoding::json, error>> read_json() const;

    private:
        struct State;   // src/office/avro_file.cpp (the library's alone)

        // The next block's records, decompressed, with what keeps them: the
        // slice holds the block's buffer, a codec's output or, for the null
        // codec, the reader's read buffer, so a generator suspended in the
        // middle of a block reads bytes that no later _next of another
        // generator of the same reader moves or replaces (DESIGN 841). A
        // block of the read buffer is counted in the state while it lives
        // (the destructor gives it back, in a sweep too), and the buffer
        // moves its unread tail down in place only while no block of it is
        // held, else into a fresh buffer. A block of no records (count 0)
        // is a block like another: its generator goes on to the next
        struct Block {
            slice<const byte> records;
            uint64_t count = 0;
            tracked_ptr<State> holder;   // the state counting this block of its read buffer; null for a codec's block

            Block() noexcept = default;
            Block(const Block&) = delete;
            Block& operator=(const Block&) = delete;
            SGCL_API Block(Block&& o) noexcept;
            SGCL_API Block& operator=(Block&& o) noexcept;
            SGCL_API ~Block();
        };

        // The file's next block, or nothing at the end of its bytes (after the last sync marker)
        SGCL_API static expected<optional<Block>, error> _next(const tracked_ptr<State>& s);
        SGCL_API expected<void, error> _header();
        SGCL_API static generator<expected<encoding::json, error>> _read_json(tracked_ptr<State> s);
        SGCL_API static const encoding::avro_options& _options(const tracked_ptr<State>& s) noexcept;
        SGCL_API static error _error(const encoding::error& e, uint64_t block);

        template<class T>
        static generator<expected<T, error>> _read(tracked_ptr<State> s, optional<encoding::avro_schema> reader, mapper<T> m) {
            static_assert(std::is_default_constructible_v<T>, "office::avro_file_reader::read<T>: T needs a default constructor");
            const encoding::avro_schema& writer = schema_of(s);
            // the resolution's pairs checked once for the file, not a record
            tracked_ptr<encoding::detail::AvroPlan> plan;
            if (reader) {
                plan = encoding::detail::avro_plan(writer, *reader);
            }
            // the records' walks and items of no bytes bounded by the file's bytes, not each record its own
            encoding::detail::AvroWork work;
            for (uint64_t block = 0;; ++block) {
                auto b = _next(s);
                if (!b) {
                    co_yield unexpected<error>(b.error());
                    co_return;
                }
                if (!*b) {
                    co_return;   // the end of the file's bytes; a block of no records reads none and goes on
                }
                const Block& k = **b;
                span<const byte> rest = k.records;
                work.bytes += k.records.size();
                for (uint64_t i = 0; i < k.count; ++i) {
                    T value{};
                    auto n = encoding::detail::avro_decode_prefix(std::addressof(value), sgcl::detail::value_ops<T>(), sgcl::detail::MapperAccess::call(m), rest, writer,
                                                                  reader ? &*reader : nullptr, _options(s), plan.get(), &work);
                    if (!n) {
                        co_yield unexpected<error>(_error(n.error(), block));
                        co_return;
                    }
                    rest = rest.subspan(*n);
                    co_yield std::move(value);
                }
                if (!rest.empty()) {
                    co_yield unexpected<error>(_error(encoding::error(encoding::errc::syntax, 0, string("bytes past the block's records")), block));
                    co_return;
                }
            }
        }

        SGCL_API static const encoding::avro_schema& schema_of(const tracked_ptr<State>& s) noexcept;

        tracked_ptr<State> _s;
    };

    // A container written record by record: records gathered into a block
    // of block_bytes, compressed by the codec, written with the sync marker.
    // A writer not closed leaves its last block unwritten. A handle of one
    // word; every operation of an empty one (default-constructed) throws
    // std::logic_error at the call
    class avro_file_writer {
    public:
        SGCL_API static expected<avro_file_writer, error> create(const string& path, const encoding::avro_schema& s, const avro_write_options& o = {});

        // std::invalid_argument when out is empty, before anything is made
        SGCL_API static expected<avro_file_writer, error> create(const io::writer& out, const encoding::avro_schema& s, const avro_write_options& o = {});

        // A value of T as a record (std::invalid_argument when its view does not fit the schema)
        template<class T>
        expected<void, error> write(const T& value, const mapper_view<T>& v = mapper_view<T>()) const {
            auto bytes = encoding::avro::encode(value, _schema(), v);
            return _append(bytes);
        }

        // A json of the JSON encoding as a record; type_mismatch where it does not match
        SGCL_API expected<void, error> write_json(const encoding::json& value) const;

        // The last block written; a file made by create(path) closed
        SGCL_API expected<void, error> close() const;

    private:
        struct State;   // src/office/avro_file_state.h (the library's alone)

        SGCL_API const encoding::avro_schema& _schema() const;
        SGCL_API expected<void, error> _append(span<const byte> record) const;

        tracked_ptr<State> _s;
    };

    // The records of a container file as values of T
    template<class T>
    expected<vector<T>, error> read_avro(const string& path, const mapper<T>& m = mapper<T>()) {
        auto r = avro_file_reader::open(path);
        if (!r) {
            return unexpected<error>(r.error());
        }
        vector<T> out;
        for (auto& v : r->read(m)) {
            if (!v) {
                return unexpected<error>(v.error());
            }
            out.push_back(std::move(*v));
        }
        return out;
    }

    // Values of T (a vector, a slice, any range of them) as a container
    // file of T's schema (avro_schema::of)
    template<class R>
    requires std::ranges::input_range<const R&>
    expected<void, error> write_avro(const string& path, const R& rows, const avro_write_options& o = {}) {
        using T = std::remove_cvref_t<std::ranges::range_reference_t<const R&>>;
        auto w = avro_file_writer::create(path, encoding::avro_schema::of<T>(), o);
        if (!w) {
            return unexpected<error>(w.error());
        }
        for (const auto& row : rows) {
            if (auto r = w->write(row); !r) {
                return r;
            }
        }
        return w->close();
    }

    template<class R, class T>
    requires std::ranges::input_range<const R&>
    expected<void, error> write_avro(const string& path, const R& rows, const mapper_view<T>& v, const avro_write_options& o = {}) {
        auto w = avro_file_writer::create(path, encoding::avro_schema::of<T>(v), o);
        if (!w) {
            return unexpected<error>(w.error());
        }
        for (const auto& row : rows) {
            if (auto r = w->write(row, v); !r) {
                return r;
            }
        }
        return w->close();
    }
}
