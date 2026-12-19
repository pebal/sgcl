//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/office/avro_file.h: Avro object container files
// (Apache Avro 1.12, "Object Container Files", "Required Codecs",
// "Optional Codecs"). The header is read whole when a file opens; a block
// at a time after it, its length believed only as far as its bytes arrive
// (the buffer grows as they come), its decompressed size held to
// avro_options::max_bytes.
#include <sgcl/compress/error.h>
#include <sgcl/compress/limits.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/settings.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/generator.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/avro.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/detail/tables.h>
#include <sgcl/io/reader.h>
#include <sgcl/io/writer.h>
#include <sgcl/office/avro_file.h>
#include <sgcl/compress/bzip2.h>
#include <sgcl/compress/flate.h>
#include <sgcl/compress/snappy.h>
#include <sgcl/compress/xz.h>
#include <sgcl/compress/zstd.h>
#include <sgcl/crypto/random.h>
#include <sgcl/hash/crc32.h>
#include <sgcl/io/file.h>
#include <sgcl/core/detail/bytes.h>
#include <sgcl/office/error.h>
#include <src/office/detail/package.h>
#include <src/encoding/detail/avro_schema.h>
#include <sgcl/core/detail/connection_buffer.h>
#include <src/core/detail/counted_memory.h>

#include <algorithm>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

namespace sgcl::inline v1::office {
    namespace {
        constexpr uint8_t Magic[4] = {'O', 'b', 'j', 1};

        const char* codec_name(avro_codec c) noexcept {
            switch (c) {
                case avro_codec::null: return "null";
                case avro_codec::deflate: return "deflate";
                case avro_codec::snappy: return "snappy";
                case avro_codec::zstd: return "zstandard";
                case avro_codec::bzip2: return "bzip2";
                case avro_codec::xz: return "xz";
            }
            return "null";
        }

        bool codec_of(std::string_view name, avro_codec& c) noexcept {
            for (auto k : {avro_codec::null, avro_codec::deflate, avro_codec::snappy, avro_codec::zstd, avro_codec::bzip2, avro_codec::xz}) {
                if (name == codec_name(k)) {
                    c = k;
                    return true;
                }
            }
            return false;
        }

        void put_long(std::string& out, int64_t v) {
            uint64_t z = (uint64_t(v) << 1) ^ uint64_t(v >> 63);
            while (z >= 0x80) {
                out += char(uint8_t(z) | 0x80);
                z >>= 7;
            }
            out += char(uint8_t(z));
        }

        void put_bytes(std::string& out, std::string_view b) {
            put_long(out, int64_t(b.size()));
            out.append(b);
        }

        error fail(error::reason why, uint64_t block, std::string_view words) {
            std::string where = block == UINT64_MAX ? std::string("header") : "block " + std::to_string(block);
            return detail::make_error(why, where, {}, words);
        }
    }

    namespace {
        constexpr uint64_t MaxRatio = 1000;               // a block's records / its compressed bytes (as sheet_read_options::max_ratio's default)
        constexpr uint64_t MinRatioFloor = uint64_t(64) << 10;   // ... but 64 KiB a block at least
    }

    struct avro_file_reader::State {
        optional<io::file> file;
        io::reader in;
        encoding::avro_options options;
        encoding::avro_schema schema;
        sorted_map<string, vector<byte>> metadata;
        avro_codec codec = avro_codec::null;
        uint8_t sync[16] = {};
        // The bytes read, from `at` not yet taken: a managed buffer, so a
        // block of the null codec is a slice of it that its generator holds
        // across its co_yields (Block, DESIGN 841). The bytes before `at`
        // are let go of by moving the tail down in place only while no
        // block of this buffer is held (held_blocks), else into a fresh
        // buffer, the old one staying with its blocks
        vector<byte> buffer;
        size_t at = 0;
        bool eof = false;
        std::atomic<uint32_t> held_blocks{0};   // blocks of `buffer` alive in generators; Block's destructor gives one back, in a sweep too (another thread), so atomic
        uint64_t blocks = 0;
        uint64_t record_bytes = 0;    // the blocks' records' bytes so far
        uint64_t empty_records = 0;   // records of no bytes so far
        bool done = false;

        // At least n bytes ahead, read as they come; false when the stream ends first
        expected<bool, error> need(size_t n) {
            if (at > (size_t(1) << 20) && at * 2 > buffer.size()) {
                // what was taken let go: the unread tail moved down in place,
                // or, while a generator holds a block of this buffer, copied
                // into a fresh buffer of the same capacity (the old stays
                // with the block, garbage once the block is read)
                size_t tail = buffer.size() - at;
                if (held_blocks.load(std::memory_order_relaxed) == 0) {
                    buffer.erase(buffer.begin(), buffer.begin() + ptrdiff_t(at));
                } else {
                    vector<byte> fresh;
                    fresh.reserve(buffer.capacity());
                    sgcl::detail::VectorOverwrite::resize(fresh, tail);
                    sgcl::detail::copy_bytes(fresh.data(), buffer.data() + at, tail);
                    buffer = std::move(fresh);
                }
                at = 0;
            }
            while (buffer.size() - at < n) {
                if (eof) {
                    return false;
                }
                size_t room = std::max<size_t>(size_t(64) << 10, std::min<size_t>(n - (buffer.size() - at), size_t(16) << 20));
                size_t old = buffer.size();
                if (old + room > buffer.capacity()) {
                    buffer.reserve(std::max(old + room, buffer.capacity() * 2));   // doubled, as a std::string grows; the old buffer stays as it was for the blocks held of it
                }
                sgcl::detail::VectorOverwrite::resize(buffer, old + room);   // every kept byte is read below
                // over a stream whose read is io's bounce (async_read alone,
                // io/reader.h: SourceBounce), a block of the request's size
                // for every piece it gives: asked 32 KB at most, the blocks
                // grow with the stream, not with the room times its pieces
                size_t ask = room;
                if (io::detail::reads_through_async(in, room)) [[unlikely]] {
                    ask = config::io_copy_buffer_size;
                }
                auto got = in.read(span<byte>(buffer.data() + old, ask));
                if (!got) {
                    buffer.resize(old);
                    return unexpected<error>(detail::make_error(error::reason::io, {}, {}, got.error().message().as_string_view()));
                }
                buffer.resize(old + *got);
                if (*got == 0) {
                    eof = true;
                }
            }
            return true;
        }

        expected<int64_t, error> varint(uint64_t block) {
            uint64_t v = 0;
            for (int shift = 0; shift < 70; shift += 7) {
                auto ok = need(1);
                if (!ok) {
                    return unexpected<error>(ok.error());
                }
                if (!*ok) {
                    return unexpected<error>(fail(error::reason::corrupt, block, "the file ends inside a number"));
                }
                uint8_t b = uint8_t(buffer.data()[at++]);
                if (shift == 63 && (b & 0x7E)) {
                    return unexpected<error>(fail(error::reason::corrupt, block, "a number past 64 bits"));
                }
                v |= uint64_t(b & 0x7F) << shift;
                if (!(b & 0x80)) {
                    return int64_t(v >> 1) ^ -int64_t(v & 1);
                }
            }
            return unexpected<error>(fail(error::reason::corrupt, block, "a number past 10 bytes"));
        }

        expected<std::string_view, error> bytes(size_t n, uint64_t block) {
            auto ok = need(n);
            if (!ok) {
                return unexpected<error>(ok.error());
            }
            if (!*ok) {
                return unexpected<error>(fail(error::reason::corrupt, block, "the file ends inside a block"));
            }
            std::string_view v(reinterpret_cast<const char*>(buffer.data()) + at, n);
            at += n;
            return v;
        }
    };

    namespace detail {
        struct AvroWriterData {
            optional<io::file> file;
        io::writer out;
        encoding::avro_schema schema;
        avro_write_options options;
        uint8_t sync[16] = {};
        // The records gathered, written out at block_bytes (64 KiB by
        // default): at most block_bytes and one record, its room kept to
        // twice block_bytes, at least twice BufferKeep (128 KiB), between
        // blocks (block_keep) and given back whole
        // at close() and at the first error. Counted plain memory (RULES 3.6
        // e): a writer let go of unclosed is counted by the collector's
        // trigger and goes with its sweep (OfficeAvroFile.
        // AWriterLetGoOfMidBlockIsCounted, AClosedOrFailedWriterHoldsNoBlock;
        // DESIGN 1419)
        sgcl::detail::CountedString block;
            uint64_t count = 0;
            optional<error> failed;
            bool closed = false;
        };
    }

    struct avro_file_writer::State : detail::AvroWriterData {
    };

    // ---- reading

    expected<avro_file_reader, error> avro_file_reader::open(const string& path, const encoding::avro_options& o) {
        auto f = io::open(path);
        if (!f) {
            return unexpected<error>(detail::make_error(error::reason::io, {}, {}, f.error().message().as_string_view()));
        }
        tracked_ptr<State> s = make_tracked<State>();
        s->file = *f;
        s->in = io::reader(*s->file);
        s->options = o;
        avro_file_reader r;
        r._s = s;
        auto h = r._header();
        if (!h) {
            (void)s->file->close();
            return unexpected<error>(h.error());
        }
        return r;
    }

    expected<avro_file_reader, error> avro_file_reader::open(const io::reader& in, const encoding::avro_options& o) {
        (void)io::detail::kept(in, "office::avro_file_reader", "reader");   // an empty reader refused at the call, before anything is made (DESIGN 782)
        tracked_ptr<State> s = make_tracked<State>();
        s->in = in;
        s->options = o;
        avro_file_reader r;
        r._s = s;
        auto h = r._header();
        if (!h) {
            return unexpected<error>(h.error());
        }
        return r;
    }

    expected<void, error> avro_file_reader::_header() {
        State& s = *_s;
        auto magic = s.bytes(4, UINT64_MAX);
        if (!magic || std::memcmp(magic->data(), Magic, 4) != 0) {
            if (!magic && magic.error().why() == error::reason::io) {
                return unexpected<error>(magic.error());
            }
            return unexpected<error>(fail(error::reason::not_recognized, UINT64_MAX, "not an Avro container file (Obj 1)"));
        }
        // the metadata: a map of bytes
        uint64_t total = 0;
        for (;;) {
            auto count = s.varint(UINT64_MAX);
            if (!count) {
                return unexpected<error>(count.error());
            }
            if (*count == 0) {
                break;
            }
            int64_t n = *count;
            if (n < 0) {
                if (n == INT64_MIN) {
                    return unexpected<error>(fail(error::reason::corrupt, UINT64_MAX, "a block count past 63 bits"));
                }
                n = -n;
                if (auto size = s.varint(UINT64_MAX); !size) {
                    return unexpected<error>(size.error());
                }
            }
            for (int64_t i = 0; i < n; ++i) {
                std::string kv[2];
                for (auto& part : kv) {
                    auto len = s.varint(UINT64_MAX);
                    if (!len) {
                        return unexpected<error>(len.error());
                    }
                    if (*len < 0 || uint64_t(*len) > s.options.max_bytes || (total += uint64_t(*len)) > s.options.max_bytes) {
                        return unexpected<error>(fail(error::reason::limit_exceeded, UINT64_MAX, "the metadata past avro_options::max_bytes"));
                    }
                    auto b = s.bytes(size_t(*len), UINT64_MAX);
                    if (!b) {
                        return unexpected<error>(b.error());
                    }
                    part = std::string(*b);
                }
                s.metadata.insert_or_assign(string(kv[0]), vector<byte>(reinterpret_cast<const byte*>(kv[1].data()), reinterpret_cast<const byte*>(kv[1].data()) + kv[1].size()));
            }
        }
        auto sync = s.bytes(16, UINT64_MAX);
        if (!sync) {
            return unexpected<error>(sync.error());
        }
        std::memcpy(s.sync, sync->data(), 16);
        auto schema = s.metadata.find(string("avro.schema"));
        if (schema == s.metadata.end()) {
            return unexpected<error>(fail(error::reason::corrupt, UINT64_MAX, "no avro.schema in the metadata"));
        }
        auto parsed = encoding::avro_schema::parse(string(std::string_view(reinterpret_cast<const char*>(schema->second.data()), schema->second.size())));
        if (!parsed) {
            return unexpected<error>(fail(error::reason::corrupt, UINT64_MAX, "avro.schema: " + std::string(parsed.error().message().as_string_view())));
        }
        s.schema = *parsed;
        auto codec = s.metadata.find(string("avro.codec"));
        if (codec != s.metadata.end()) {
            std::string name(reinterpret_cast<const char*>(codec->second.data()), codec->second.size());
            if (!codec_of(name, s.codec)) {
                return unexpected<error>(fail(error::reason::unsupported, UINT64_MAX, "a codec this reader does not have: " + name.substr(0, 64)));
            }
        }
        return {};
    }

    namespace {
        // An empty handle's operation: the logic_error at the call (DESIGN 782)
        constexpr const char* ReaderName = "office::avro_file_reader";
        constexpr const char* WriterName = "office::avro_file_writer";
    }

    const encoding::avro_schema& avro_file_reader::schema() const {
        return io::detail::held(_s, ReaderName)->schema;
    }

    const encoding::avro_schema& avro_file_reader::schema_of(const tracked_ptr<State>& s) noexcept {
        return s->schema;
    }

    const encoding::avro_options& avro_file_reader::_options(const tracked_ptr<State>& s) noexcept {
        return s->options;
    }

    // A record's failure: past a limit (avro_options' or the file's bound on
    // what its records walk) limit_exceeded, as the page says; else corrupt
    // (every one was corrupt)
    error avro_file_reader::_error(const encoding::error& e, uint64_t block) {
        bool limit = e.code() == encoding::errc::limit_exceeded || e.code() == encoding::errc::depth_limit;
        return fail(limit ? error::reason::limit_exceeded : error::reason::corrupt, block, e.message().as_string_view());
    }

    sorted_map<string, vector<byte>> avro_file_reader::metadata() const {
        return io::detail::held(_s, ReaderName)->metadata;
    }

    // The end is the end of the file's bytes after a sync marker, told apart
    // from a block of no records (count 0, no bytes after its codec), which
    // the specification allows anywhere: its generator reads none and goes
    // on. A run of such blocks costs each its count, its size and its sync
    // marker read and checked (18 bytes at least), nothing kept
    auto avro_file_reader::_next(const tracked_ptr<State>& sp) -> expected<optional<Block>, error> {
        State& s = *sp;
        if (s.done) {
            return optional<Block>();
        }
        auto more = s.need(1);
        if (!more) {
            return unexpected<error>(more.error());
        }
        if (!*more) {
            s.done = true;
            return optional<Block>();
        }
        uint64_t block = s.blocks++;
        auto count = s.varint(block);
        if (!count) {
            return unexpected<error>(count.error());
        }
        auto size = s.varint(block);
        if (!size) {
            return unexpected<error>(size.error());
        }
        if (*count < 0 || *size < 0) {
            return unexpected<error>(fail(error::reason::corrupt, block, "a negative count or size"));
        }
        if (uint64_t(*count) > s.options.max_items) {
            return unexpected<error>(fail(error::reason::limit_exceeded, block, "a block's records past avro_options::max_items"));
        }
        if (uint64_t(*size) > s.options.max_bytes) {
            return unexpected<error>(fail(error::reason::limit_exceeded, block, "a block past avro_options::max_bytes"));
        }
        // the block and its sync marker at once; a null block's records are the
        // buffer's bytes themselves (the Block's slice holds the buffer)
        auto ahead = s.need(size_t(*size) + 16);
        if (!ahead) {
            return unexpected<error>(ahead.error());
        }
        if (!*ahead) {
            return unexpected<error>(fail(error::reason::corrupt, block, "the file ends inside a block"));
        }
        const size_t start = s.at;
        span<const byte> in(s.buffer.data() + start, size_t(*size));
        const byte* sync = s.buffer.data() + start + size_t(*size);
        s.at += size_t(*size) + 16;
        if (std::memcmp(sync, s.sync, 16) != 0) {
            return unexpected<error>(fail(error::reason::corrupt, block, "the sync marker after the block is not the header's"));
        }
        // a codec's output held to MaxRatio times its input (a block of 197 bytes of bzip2 made 200 MB),
        // at least 64 KiB (a writer's block of one value repeated compresses past the ratio)
        compress::limits l;
        l.max_size = std::min<uint64_t>(s.options.max_bytes, std::max<uint64_t>(MinRatioFloor, uint64_t(in.size()) * MaxRatio));
        vector<byte> unpacked;   // a codec's output: a buffer of its own, which the Block's slice holds
        auto put = [&](expected<vector<byte>, compress::error>&& r) -> expected<void, error> {
            if (!r) {
                bool limit = r.error().code() == compress::errc::too_large;
                return unexpected<error>(fail(limit ? error::reason::limit_exceeded : error::reason::corrupt, block,
                                              std::string(codec_name(s.codec)) + ": " + std::string(r.error().message().as_string_view()) +
                                                  (limit ? " (a block's records past 1000 times its compressed bytes, or avro_options::max_bytes)" : "")));
            }
            unpacked = std::move(*r);   // no copy
            return {};
        };
        span<const byte> records = in;
        expected<void, error> made;
        switch (s.codec) {
            case avro_codec::null: break;
            case avro_codec::deflate: made = put(compress::flate::decompress(in, l)); break;
            case avro_codec::zstd: made = put(compress::zstd::decompress(in, l)); break;
            case avro_codec::bzip2: made = put(compress::bzip2::decompress(in, l)); break;
            case avro_codec::xz: made = put(compress::xz::decompress(in, l)); break;
            case avro_codec::snappy: {
                // the block format, then the CRC-32 of the uncompressed data, big-endian
                if (in.size() < 4) {
                    return unexpected<error>(fail(error::reason::corrupt, block, "a snappy block shorter than its CRC-32"));
                }
                made = put(compress::snappy::decompress_block(in.first(in.size() - 4), l));
                if (made) {
                    hash::crc32 h;
                    h.update(unpacked.as_span());
                    const uint8_t* c = reinterpret_cast<const uint8_t*>(in.data()) + in.size() - 4;
                    uint32_t want = uint32_t(c[0]) << 24 | uint32_t(c[1]) << 16 | uint32_t(c[2]) << 8 | c[3];
                    if (h.value() != want) {
                        return unexpected<error>(fail(error::reason::corrupt, block, "snappy: the CRC-32 does not match"));
                    }
                }
                break;
            }
        }
        if (!made) {
            return unexpected<error>(made.error());
        }
        if (s.codec != avro_codec::null) {
            records = unpacked.as_span();
        }
        // the records a block declares held to what its bytes can make: the
        // schema's fewest bytes a record, else (a record of no bytes: null,
        // an empty record) 1024 in the file and one for each 8 bytes of its
        // blocks so far, as a datum's items (encoding::avro's budget; it was
        // 1024 a block: a block of 20 bytes made 1024 records): 2^24 records
        // of null from a block of 22 bytes made 2^24 calls. What the records
        // walk is bounded as they are read (encoding::detail::AvroWork)
        const auto& d = encoding::detail::AvroSchemaData::of(s.schema);
        uint64_t least = d.nodes[d.root].min_size;
        s.record_bytes += records.size();
        if (least) {
            if (uint64_t(*count) > records.size() / least) {
                return unexpected<error>(fail(error::reason::corrupt, block, "more records than the block's bytes can hold"));
            }
        } else {
            s.empty_records += uint64_t(*count);
            if (s.empty_records > 1024 + s.record_bytes / 8) {
                return unexpected<error>(fail(error::reason::limit_exceeded, block, "records of no bytes past 1024 and one for each 8 bytes of the blocks"));
            }
        }
        Block b;
        b.count = uint64_t(*count);
        if (s.codec == avro_codec::null) {
            b.records = s.buffer.as_slice(start, size_t(*size));
            b.holder = sp;
            s.held_blocks.fetch_add(1, std::memory_order_relaxed);
        } else {
            b.records = unpacked.as_slice();
        }
        return optional<Block>(std::move(b));
    }

    // A block of the read buffer given back to its state. A generator
    // destroyed in the middle of a block destroys its Block at once; one the
    // collector frees (held in an object that became garbage) destroys it in
    // the sweep that frees the frame, on a collector thread: the state is read through
    // if_alive (RULES 3.8) and the count is atomic; a state dying in the
    // same sweep has no buffer to compact any more
    avro_file_reader::Block::~Block() {
        if (auto s = holder.if_alive()) {
            s->held_blocks.fetch_sub(1, std::memory_order_relaxed);
        }
    }

    // One block, one hold: a tracked_ptr's move keeps the source's word, so it is reset
    avro_file_reader::Block::Block(Block&& o) noexcept
    : records(o.records)
    , count(o.count)
    , holder(o.holder) {
        o.holder.reset();
        o.records = slice<const byte>();
        o.count = 0;
    }

    avro_file_reader::Block& avro_file_reader::Block::operator=(Block&& o) noexcept {
        if (this != &o) {
            if (auto s = holder.if_alive()) {
                s->held_blocks.fetch_sub(1, std::memory_order_relaxed);
            }
            records = o.records;
            count = o.count;
            holder = o.holder;
            o.holder.reset();
            o.records = slice<const byte>();
            o.count = 0;
        }
        return *this;
    }

    generator<expected<encoding::json, error>> avro_file_reader::read_json() const {
        return _read_json(io::detail::held(_s, ReaderName));
    }

    generator<expected<encoding::json, error>> avro_file_reader::_read_json(tracked_ptr<State> s) {
        encoding::detail::AvroWork work;   // the records' walks bounded by the file's bytes, not each record its own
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
                auto r = encoding::detail::avro_json_prefix(rest, s->schema, s->options, &work);
                if (!r) {
                    co_yield unexpected<error>(_error(r.error(), block));
                    co_return;
                }
                rest = rest.subspan(r->second);
                co_yield r->first;
            }
            if (!rest.empty()) {
                co_yield unexpected<error>(fail(error::reason::corrupt, block, "bytes past the block's records"));
                co_return;
            }
        }
    }

    // ---- writing

    namespace {
        expected<void, error> emit(detail::AvroWriterData& s, std::string_view data) {
            if (auto r = detail::write_all(s.out, data); !r) {
                return unexpected<error>(detail::make_error(error::reason::io, {}, {}, r.error().message().as_string_view()));
            }
            return {};
        }

        // The room the block keeps between blocks: twice block_bytes, what
        // the doubling past it gives for a block and its last record, so a
        // block refills without growing again; at least twice BufferKeep
        // (128 KiB), the room every buffer of the library keeps, so that a
        // small block_bytes with records of tens of KiB does not give back
        // and grow again at each block; a record past that room gives its
        // room back at the block's end
        size_t block_keep(const detail::AvroWriterData& s) noexcept {
            const uint64_t keep = std::max<uint64_t>(sgcl::detail::BufferKeep, s.options.block_bytes);
            return keep > SIZE_MAX / 2 ? SIZE_MAX : size_t(keep) * 2;
        }

        // The block given back: the writer's work has ended (close(), its
        // first error)
        void let_go_of_block(detail::AvroWriterData& s) noexcept {
            sgcl::detail::CountedString().swap(s.block);
        }

        expected<void, error> flush_block(detail::AvroWriterData& s) {
            if (!s.count) {
                return {};
            }
            span<const byte> raw(reinterpret_cast<const byte*>(s.block.data()), s.block.size());
            vector<byte> packed;
            const int level = s.options.level;
            switch (s.options.codec) {
                case avro_codec::null: break;
                case avro_codec::deflate: {
                    compress::flate::options o;
                    if (level) o.level = level;
                    packed = compress::flate::compress(raw, o);
                    break;
                }
                case avro_codec::zstd: {
                    compress::zstd::options o;
                    if (level) o.level = level;
                    packed = compress::zstd::compress(raw, o);
                    break;
                }
                case avro_codec::bzip2: {
                    compress::bzip2::options o;
                    if (level) o.level = level;
                    packed = compress::bzip2::compress(raw, o);
                    break;
                }
                case avro_codec::xz: {
                    compress::xz::options o;
                    if (level) o.level = level;
                    packed = compress::xz::compress(raw, o);
                    break;
                }
                case avro_codec::snappy: {
                    packed = compress::snappy::compress_block(raw);
                    hash::crc32 h;
                    h.update(raw);
                    uint32_t c = h.value();
                    for (int i = 3; i >= 0; --i) {
                        packed.push_back(byte(uint8_t(c >> (8 * i))));
                    }
                    break;
                }
            }
            std::string head;
            put_long(head, int64_t(s.count));
            std::string_view body = s.options.codec == avro_codec::null ? std::string_view(s.block) : std::string_view(reinterpret_cast<const char*>(packed.data()), packed.size());
            put_long(head, int64_t(body.size()));
            if (auto r = emit(s, head); !r) return r;
            if (auto r = emit(s, body); !r) return r;
            if (auto r = emit(s, std::string_view(reinterpret_cast<const char*>(s.sync), 16)); !r) return r;
            sgcl::detail::clear_buffer(s.block, block_keep(s));
            s.count = 0;
            return {};
        }

        expected<avro_file_writer, error> begin(avro_file_writer w, detail::AvroWriterData& s) {
            if (!s.schema) {
                return unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "an empty schema"));
            }
            if (s.options.level < 0 || (s.options.codec == avro_codec::bzip2 && s.options.level > 9) || s.options.level > 22) {
                return unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "a level the codec has not"));
            }
            std::string head(reinterpret_cast<const char*>(Magic), 4);
            std::string_view text = s.schema.to_string().as_string_view();
            uint64_t entries = 2 + s.options.metadata.size();
            put_long(head, int64_t(entries));
            put_bytes(head, "avro.schema");
            put_bytes(head, text);
            put_bytes(head, "avro.codec");
            put_bytes(head, codec_name(s.options.codec));
            for (const auto& [k, v] : s.options.metadata) {
                if (k.as_string_view().rfind("avro.", 0) == 0) {
                    return unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "metadata named avro.* is the format's own: " + std::string(k.as_string_view())));
                }
                put_bytes(head, k.as_string_view());
                put_bytes(head, std::string_view(reinterpret_cast<const char*>(v.data()), v.size()));
            }
            head += '\0';
            crypto::random::fill(span<byte>(reinterpret_cast<byte*>(s.sync), 16));
            head.append(reinterpret_cast<const char*>(s.sync), 16);
            if (auto r = emit(s, head); !r) {
                return unexpected<error>(r.error());
            }
            return w;
        }
    }

    expected<avro_file_writer, error> avro_file_writer::create(const string& path, const encoding::avro_schema& schema, const avro_write_options& o) {
        auto f = io::create(path);
        if (!f) {
            return unexpected<error>(detail::make_error(error::reason::io, {}, {}, f.error().message().as_string_view()));
        }
        tracked_ptr<State> s = make_tracked<State>();
        s->file = *f;
        s->out = io::writer(*s->file);
        s->schema = schema;
        s->options = o;
        avro_file_writer w;
        w._s = s;
        auto r = begin(w, *s);
        if (!r) {
            (void)s->file->close();
        }
        return r;
    }

    expected<avro_file_writer, error> avro_file_writer::create(const io::writer& out, const encoding::avro_schema& schema, const avro_write_options& o) {
        (void)io::detail::kept(out, "office::avro_file_writer", "writer");   // an empty writer refused at the call, before anything is made (DESIGN 782)
        tracked_ptr<State> s = make_tracked<State>();
        s->out = out;
        s->schema = schema;
        s->options = o;
        avro_file_writer w;
        w._s = s;
        return begin(w, *s);
    }

    const encoding::avro_schema& avro_file_writer::_schema() const {
        return io::detail::held(_s, WriterName)->schema;
    }

    expected<void, error> avro_file_writer::_append(span<const byte> record) const {
        State& s = *io::detail::held(_s, WriterName);
        if (s.failed) {
            return unexpected<error>(*s.failed);
        }
        if (s.closed) {
            return unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "a write after close"));
        }
        s.block.append(reinterpret_cast<const char*>(record.data()), record.size());
        ++s.count;
        if (s.block.size() >= s.options.block_bytes) {
            auto r = flush_block(s);
            if (!r) {
                s.failed = r.error();
                let_go_of_block(s);
                return r;
            }
        }
        return {};
    }

    expected<void, error> avro_file_writer::write_json(const encoding::json& value) const {
        auto bytes = encoding::avro::encode_json(value, io::detail::held(_s, WriterName)->schema);
        if (!bytes) {
            return unexpected<error>(detail::make_error(error::reason::type_mismatch, {}, {}, bytes.error().message().as_string_view()));
        }
        return _append(*bytes);
    }

    expected<void, error> avro_file_writer::close() const {
        State& s = *io::detail::held(_s, WriterName);
        if (s.closed) {
            return s.failed ? expected<void, error>(unexpected<error>(*s.failed)) : expected<void, error>();
        }
        s.closed = true;
        expected<void, error> r;
        if (!s.failed) {
            r = flush_block(s);
        } else {
            r = unexpected<error>(*s.failed);
        }
        if (s.file) {
            auto c = s.file->close();
            if (r && !c) {
                r = unexpected<error>(detail::make_error(error::reason::io, {}, {}, c.error().message().as_string_view()));
            }
        }
        if (!r && !s.failed) {
            s.failed = r.error();
        }
        let_go_of_block(s);
        return r;
    }
}
