//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// Arrow IPC written: the schema message, a dictionary batch before a record
// batch whose dictionary changed, the record batches (their buffers 64-byte
// aligned, each compressed with its uncompressed length before it when
// asked), the end marker; a file's magic, its footer of blocks and the
// footer's length
#include <sgcl/core/aliases.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/sorted_map.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/io/file.h>
#include <sgcl/io/writer.h>
#include <sgcl/office/arrow.h>
#include <sgcl/office/error.h>
#include <src/encoding/detail/flatbuffers.h>
#include <src/office/arrow_state.h>
#include <sgcl/compress/lz4.h>
#include <sgcl/compress/zstd.h>
#include <src/office/detail/package.h>

#include <array>
#include <cstdint>
#include <cstring>
#include <map>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace sgcl::inline v1::office {
    namespace {
        using detail::ArrowBuf;
        using detail::ArrowNode;
        using detail::BatchData;
        using detail::FbBuilder;
        using Ref = FbBuilder::Ref;

        int16_t unit_code(std::string_view u, int16_t fallback) noexcept {
            if (u == "s") return 0;
            if (u == "ms") return 1;
            if (u == "us") return 2;
            if (u == "ns") return 3;
            return fallback;
        }

        // A field's type table and its union kind
        pair<uint8_t, Ref> put_type(FbBuilder& b, const arrow_field& f) {
            auto empty = [&](uint8_t kind) {
                b.start_table();
                return pair<uint8_t, Ref>(kind, b.end_table());
            };
            auto integer = [&](int32_t bits, bool is_signed) {
                b.start_table();
                b.add_scalar<int32_t>(0, bits);
                b.add_scalar<uint8_t>(1, is_signed ? 1 : 0);
                return pair<uint8_t, Ref>(2, b.end_table());
            };
            switch (f.type) {
                case arrow_type::null: return empty(1);
                case arrow_type::int8: return integer(8, true);
                case arrow_type::int16: return integer(16, true);
                case arrow_type::int32: return integer(32, true);
                case arrow_type::int64: return integer(64, true);
                case arrow_type::uint8: return integer(8, false);
                case arrow_type::uint16: return integer(16, false);
                case arrow_type::uint32: return integer(32, false);
                case arrow_type::uint64: return integer(64, false);
                case arrow_type::float16: case arrow_type::float32: case arrow_type::float64: {
                    b.start_table();
                    b.add_scalar<int16_t>(0, f.type == arrow_type::float16 ? 0 : f.type == arrow_type::float32 ? 1 : 2);
                    return {3, b.end_table()};
                }
                case arrow_type::binary: return empty(4);
                case arrow_type::utf8: return empty(5);
                case arrow_type::boolean: return empty(6);
                case arrow_type::decimal128: case arrow_type::decimal256: {
                    b.start_table();
                    b.add_scalar<int32_t>(0, f.precision);
                    b.add_scalar<int32_t>(1, f.scale);
                    b.add_scalar<int32_t>(2, f.type == arrow_type::decimal128 ? 128 : 256);
                    return {7, b.end_table()};
                }
                case arrow_type::date32: case arrow_type::date64: {
                    b.start_table();
                    b.add_scalar<int16_t>(0, f.type == arrow_type::date32 ? 0 : 1);
                    return {8, b.end_table()};
                }
                case arrow_type::time32: case arrow_type::time64: {
                    b.start_table();
                    b.add_scalar<int16_t>(0, unit_code(f.unit.as_string_view(), f.type == arrow_type::time32 ? 1 : 2));
                    b.add_scalar<int32_t>(1, f.type == arrow_type::time32 ? 32 : 64);
                    return {9, b.end_table()};
                }
                case arrow_type::timestamp: {
                    Ref tz = f.timezone.empty() ? 0 : b.create_string(f.timezone.as_string_view());
                    b.start_table();
                    b.add_scalar<int16_t>(0, unit_code(f.unit.as_string_view(), 2));
                    b.add_offset(1, tz);
                    return {10, b.end_table()};
                }
                case arrow_type::interval: {
                    b.start_table();
                    b.add_scalar<int16_t>(0, f.unit == "year_month" ? 0 : f.unit == "day_time" ? 1 : 2);
                    return {11, b.end_table()};
                }
                case arrow_type::list: return empty(12);
                case arrow_type::struct_: return empty(13);
                case arrow_type::sparse_union: case arrow_type::dense_union: {
                    Ref ids = 0;
                    if (!f.type_ids.empty()) {
                        std::vector<int32_t> v(f.type_ids.begin(), f.type_ids.end());
                        ids = b.create_vector(v.data(), v.size(), 4, 4);
                    }
                    b.start_table();
                    b.add_scalar<int16_t>(0, f.type == arrow_type::dense_union ? 1 : 0);
                    b.add_offset(1, ids);
                    return {14, b.end_table()};
                }
                case arrow_type::fixed_size_binary: {
                    b.start_table();
                    b.add_scalar<int32_t>(0, f.byte_width);
                    return {15, b.end_table()};
                }
                case arrow_type::fixed_size_list: {
                    b.start_table();
                    b.add_scalar<int32_t>(0, f.list_size);
                    return {16, b.end_table()};
                }
                case arrow_type::map: {
                    b.start_table();
                    b.add_scalar<uint8_t>(0, f.keys_sorted ? 1 : 0);
                    return {17, b.end_table()};
                }
                case arrow_type::duration: {
                    b.start_table();
                    b.add_scalar<int16_t>(0, unit_code(f.unit.as_string_view(), 1));
                    return {18, b.end_table()};
                }
                case arrow_type::large_binary: return empty(19);
                case arrow_type::large_utf8: return empty(20);
                case arrow_type::large_list: return empty(21);
                case arrow_type::run_end_encoded: return empty(22);
                case arrow_type::binary_view: return empty(23);
                case arrow_type::utf8_view: return empty(24);
                case arrow_type::list_view: return empty(25);
                case arrow_type::large_list_view: return empty(26);
            }
            return empty(1);
        }

        Ref put_metadata(FbBuilder& b, const sorted_map<string, string>& m) {
            if (m.empty()) {
                return 0;
            }
            std::vector<Ref> entries;
            for (const auto& [k, v] : m) {
                Ref key = b.create_string(k.as_string_view());
                Ref value = b.create_string(v.as_string_view());
                b.start_table();
                b.add_offset(0, key);
                b.add_offset(1, value);
                entries.push_back(b.end_table());
            }
            return b.create_offsets(entries);
        }
    }

    namespace detail {
        // The Schema table: the fields built children first (post order, by an explicit stack)
        FbBuilder::Ref arrow_put_schema(FbBuilder& b, const vector<arrow_field>& fields, const sorted_map<string, string>& metadata) {
            std::vector<const arrow_field*> order;   // post order
            std::vector<std::pair<const arrow_field*, bool>> stack;
            for (size_t i = fields.size(); i-- > 0;) stack.push_back({&fields[i], false});
            while (!stack.empty()) {
                auto [f, expanded] = stack.back();
                stack.pop_back();
                if (expanded) {
                    order.push_back(f);
                    continue;
                }
                stack.push_back({f, true});
                for (size_t i = f->children.size(); i-- > 0;) stack.push_back({&f->children[i], false});
            }
            std::map<const arrow_field*, Ref> refs;
            int64_t next_id = 0;
            std::map<const arrow_field*, int64_t> ids;
            // dictionary ids in pre-order: the reader's order
            std::vector<const arrow_field*> pre;
            arrow_dictionary_pre_order(fields, pre);
            for (auto* f : pre) ids[f] = next_id++;
            for (const arrow_field* f : order) {
                std::vector<Ref> children;
                for (const auto& c : f->children) children.push_back(refs[&c]);
                Ref name = b.create_string(f->name.as_string_view());
                Ref kids = b.create_offsets(children);
                Ref meta = put_metadata(b, f->metadata);
                auto [kind, type] = put_type(b, *f);
                Ref dict = 0;
                if (f->dictionary) {
                    arrow_field index;
                    index.type = f->index_type;
                    auto [ik, itype] = put_type(b, index);
                    (void)ik;
                    b.start_table();
                    b.add_scalar<int64_t>(0, ids[f]);
                    b.add_offset(1, itype);
                    dict = b.end_table();
                }
                b.start_table();
                b.add_offset(0, name);
                b.add_scalar<uint8_t>(1, f->nullable ? 1 : 0);
                b.add_scalar<uint8_t>(2, kind);
                b.add_offset(3, type);
                b.add_offset(4, dict);
                b.add_offset(5, kids);
                b.add_offset(6, meta);
                refs[f] = b.end_table();
            }
            std::vector<Ref> top;
            for (const auto& f : fields) top.push_back(refs[&f]);
            Ref list = b.create_offsets(top);
            Ref meta = put_metadata(b, metadata);
            b.start_table();
            b.add_scalar<int16_t>(0, 0);   // little-endian
            b.add_offset(1, list);
            b.add_offset(2, meta);
            return b.end_table();
        }

        void arrow_dictionary_pre_order(const vector<arrow_field>& fields, std::vector<const arrow_field*>& out) {
            std::vector<const arrow_field*> stack;
            for (size_t i = fields.size(); i-- > 0;) stack.push_back(&fields[i]);
            while (!stack.empty()) {
                const arrow_field* f = stack.back();
                stack.pop_back();
                if (f->dictionary) {
                    out.push_back(f);
                }
                for (size_t i = f->children.size(); i-- > 0;) stack.push_back(&f->children[i]);
            }
        }
    }

    namespace detail {
        struct ArrowWriterData {
        optional<io::file> file;
        io::writer out;
        vector<arrow_field> schema;
        arrow_write_options options;
        uint64_t written = 0;                                  // bytes so far
        vector<std::array<int64_t, 3>> dictionary_blocks;       // offset, metadata length, body length (managed, DESIGN 886)
        vector<std::array<int64_t, 3>> batch_blocks;
        vector<tracked_ptr<const BatchData>> last;             // the dictionary written last, a field each
        optional<error> failed;
        bool closed = false;
        };
    }

    struct arrow_writer::State : detail::ArrowWriterData {
    };

    namespace {
        expected<void, error> emit(detail::ArrowWriterData& s, std::string_view data) {
            if (auto r = detail::write_all(s.out, data); !r) {
                return unexpected<error>(detail::make_error(error::reason::io, {}, {}, r.error().message().as_string_view()));
            }
            s.written += data.size();
            return {};
        }

        // A message: 0xFFFFFFFF, its FlatBuffer's length (padded to 8), the FlatBuffer, the body
        expected<std::array<int64_t, 3>, error> emit_message(detail::ArrowWriterData& s, const std::string& fb, const std::string& body) {
            std::string head(8, '\0');
            uint32_t cont = 0xFFFFFFFFu;
            std::memcpy(head.data(), &cont, 4);
            size_t padded = (fb.size() + 7) / 8 * 8;
            int32_t len = int32_t(padded);
            std::memcpy(head.data() + 4, &len, 4);
            std::array<int64_t, 3> block{int64_t(s.written), int64_t(8 + padded), int64_t(body.size())};
            head += fb;
            head.append(padded - fb.size(), '\0');
            if (auto r = emit(s, head); !r) return unexpected<error>(r.error());
            if (auto r = emit(s, body); !r) return unexpected<error>(r.error());
            return block;
        }

        std::string message(FbBuilder& b, uint8_t header, Ref table, int64_t body) {
            b.start_table();
            b.add_scalar<int16_t>(0, 4);   // MetadataVersion V5
            b.add_scalar<uint8_t>(1, header);
            b.add_offset(2, table);
            b.add_scalar<int64_t>(3, body);
            return b.finish(b.end_table());
        }

        // A batch's nodes and buffers as a RecordBatch table and its body
        Ref put_batch(FbBuilder& b, const BatchData& d, arrow_compression c, std::string& body) {
            struct FieldNode {
                int64_t length, nulls;
            };
            struct Buffer {
                int64_t offset, length;
            };
            std::vector<FieldNode> nodes;
            std::vector<Buffer> buffers;
            std::vector<int64_t> variadic;
            auto add = [&](const ArrowBuf& x) {
                std::string piece;
                if (c != arrow_compression::none && x.n) {
                    span<const byte> raw(reinterpret_cast<const byte*>(x.p), x.n);
                    vector<byte> packed = c == arrow_compression::lz4_frame ? compress::lz4::compress(raw) : compress::zstd::compress(raw);
                    int64_t full = int64_t(x.n);
                    piece.assign(reinterpret_cast<const char*>(&full), 8);
                    piece.append(reinterpret_cast<const char*>(packed.data()), packed.size());
                } else {
                    piece.assign(reinterpret_cast<const char*>(x.p), x.n);
                }
                buffers.push_back({int64_t(body.size()), int64_t(piece.size())});
                body += piece;
                body.append((64 - body.size() % 64) % 64, '\0');
            };
            std::vector<uint32_t> stack(d.roots.rbegin(), d.roots.rend());
            while (!stack.empty()) {
                const ArrowNode& n = d.nodes[stack.back()];
                stack.pop_back();
                nodes.push_back({int64_t(n.length), int64_t(n.nulls)});
                const arrow_field& f = *n.field;
                uint32_t count = detail::arrow_buffer_count(f);
                const ArrowBuf* slots[3] = {&n.validity, &n.b1, &n.b2};
                uint32_t first = !f.dictionary && (f.type == arrow_type::sparse_union || f.type == arrow_type::dense_union) ? 1 : 0;
                for (uint32_t k = 0; k < count; ++k) add(*slots[first + k]);
                if (!f.dictionary && (f.type == arrow_type::utf8_view || f.type == arrow_type::binary_view)) {
                    variadic.push_back(int64_t(n.variadic.size()));
                    for (const auto& v : n.variadic) add(v);
                }
                if (!f.dictionary) {
                    for (size_t k = n.children.size(); k-- > 0;) stack.push_back(n.children[k]);
                }
            }
            Ref vnodes = b.create_vector(nodes.data(), nodes.size(), 16, 8);
            Ref vbuffers = b.create_vector(buffers.data(), buffers.size(), 16, 8);
            Ref vvariadic = variadic.empty() ? 0 : b.create_vector(variadic.data(), variadic.size(), 8, 8);
            Ref compression = 0;
            if (c != arrow_compression::none) {
                b.start_table();
                b.add_scalar<int8_t>(0, c == arrow_compression::lz4_frame ? 0 : 1);
                compression = b.end_table();
            }
            b.start_table();
            b.add_scalar<int64_t>(0, int64_t(d.rows));
            b.add_offset(1, vnodes);
            b.add_offset(2, vbuffers);
            b.add_offset(3, compression);
            b.add_offset(4, vvariadic);
            return b.end_table();
        }

        expected<arrow_writer, error> begin(arrow_writer w, detail::ArrowWriterData& s) {
            if (s.options.file) {
                if (auto r = emit(s, std::string_view("ARROW1\0\0", 8)); !r) return unexpected<error>(r.error());
            }
            FbBuilder b;
            Ref schema = detail::arrow_put_schema(b, s.schema, s.options.metadata);
            std::string fb = message(b, 1, schema, 0);
            if (auto r = emit_message(s, fb, std::string()); !r) return unexpected<error>(r.error());
            std::vector<const arrow_field*> dicts;
            detail::arrow_dictionary_pre_order(s.schema, dicts);
            s.last = vector<tracked_ptr<const BatchData>>(dicts.size());
            return w;
        }
    }

    expected<arrow_writer, error> arrow_writer::create(const string& path, const vector<arrow_field>& schema, const arrow_write_options& o) {
        auto f = io::create(path);
        if (!f) {
            return unexpected<error>(detail::make_error(error::reason::io, {}, {}, f.error().message().as_string_view()));
        }
        tracked_ptr<State> s = make_tracked<State>();
        s->file = *f;
        s->out = io::writer(*s->file);
        s->schema = schema;
        s->options = o;
        arrow_writer w;
        w._s = s;
        auto r = begin(w, *s);
        if (!r) {
            (void)s->file->close();
        }
        return r;
    }

    expected<arrow_writer, error> arrow_writer::create(const io::writer& out, const vector<arrow_field>& schema, const arrow_write_options& o) {
        (void)io::detail::kept(out, "office::arrow_writer", "writer");   // an empty writer refused at the call, before anything is made (DESIGN 782)
        tracked_ptr<State> s = make_tracked<State>();
        s->out = out;
        s->schema = schema;
        s->options = o;
        arrow_writer w;
        w._s = s;
        return begin(w, *s);
    }

    namespace {
        // An empty handle's operation: the logic_error at the call (DESIGN 782)
        constexpr const char* WriterName = "office::arrow_writer";
    }

    expected<void, error> arrow_writer::write(const record_batch& batch) const {
        State& s = *io::detail::held(_s, WriterName);
        if (s.failed) {
            return unexpected<error>(*s.failed);
        }
        if (s.closed) {
            return unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "a write after close"));
        }
        if (!(batch.schema() == s.schema)) {
            return unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "a batch of another schema than the writer's"));
        }
        tracked_ptr<const BatchData> held = detail::ArrowAccess::state(batch);
        const BatchData& d = *held;
        auto keep = [&](const error& e) {
            s.failed = e;
            return unexpected<error>(e);
        };
        // the dictionaries that changed, before the batch
        for (size_t k = 0; k < s.last.size(); ++k) {
            const BatchData* found = d.dictionary(int32_t(k));
            const tracked_ptr<const BatchData>& dict = found ? d.dictionary_ptr(int32_t(k)) : tracked_ptr<const BatchData>();
            if (!dict || dict.get() == s.last[k].get()) {
                continue;
            }
            if (s.options.file && s.last[k]) {
                return keep(detail::make_error(error::reason::unsupported, {}, {}, "a dictionary replaced in the file format (one dictionary an id)"));
            }
            FbBuilder b;
            std::string body;
            Ref data = put_batch(b, *dict, s.options.compression, body);
            b.start_table();
            b.add_scalar<int64_t>(0, int64_t(k));
            b.add_offset(1, data);
            Ref table = b.end_table();
            auto block = emit_message(s, message(b, 2, table, int64_t(body.size())), body);
            if (!block) return keep(block.error());
            s.dictionary_blocks.push_back(*block);
            s.last[k] = dict;
        }
        FbBuilder b;
        std::string body;
        Ref table = put_batch(b, d, s.options.compression, body);
        auto block = emit_message(s, message(b, 3, table, int64_t(body.size())), body);
        if (!block) return keep(block.error());
        s.batch_blocks.push_back(*block);
        return {};
    }

    expected<void, error> arrow_writer::close() const {
        State& s = *io::detail::held(_s, WriterName);
        if (s.closed) {
            return s.failed ? expected<void, error>(unexpected<error>(*s.failed)) : expected<void, error>();
        }
        s.closed = true;
        expected<void, error> r;
        if (s.failed) {
            r = unexpected<error>(*s.failed);
        } else {
            r = emit(s, std::string_view("\xFF\xFF\xFF\xFF\0\0\0\0", 8));
            if (r && s.options.file) {
                FbBuilder b;
                Ref schema = detail::arrow_put_schema(b, s.schema, s.options.metadata);
                auto blocks = [&](const vector<std::array<int64_t, 3>>& list) {
                    std::vector<uint8_t> raw(list.size() * 24, 0);
                    for (size_t i = 0; i < list.size(); ++i) {
                        int32_t meta = int32_t(list[i][1]);
                        std::memcpy(raw.data() + i * 24, &list[i][0], 8);
                        std::memcpy(raw.data() + i * 24 + 8, &meta, 4);
                        std::memcpy(raw.data() + i * 24 + 16, &list[i][2], 8);
                    }
                    return b.create_vector(raw.data(), list.size(), 24, 8);
                };
                Ref dicts = blocks(s.dictionary_blocks);
                Ref batches = blocks(s.batch_blocks);
                b.start_table();
                b.add_scalar<int16_t>(0, 4);
                b.add_offset(1, schema);
                b.add_offset(2, dicts);
                b.add_offset(3, batches);
                std::string footer = b.finish(b.end_table());
                int32_t len = int32_t(footer.size());
                footer.append(reinterpret_cast<const char*>(&len), 4);
                footer += "ARROW1";
                r = emit(s, footer);
            }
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
        return r;
    }
}
