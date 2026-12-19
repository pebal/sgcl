//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of sgcl/encoding/avro.h: a datum in Avro's binary encoding
// (Apache Avro 1.12, "Binary Encoding"), to and from its JSON encoding
// ("JSON Encoding"), from one schema to another ("Schema Resolution"), and
// to and from a program's values through their types' operations.
//
// The walks of the JSON forms and of resolution keep their place on an
// explicit stack of frames (a recursive schema's data chooses its depth);
// the typed walk follows the type's operations, whose containers hand
// their elements to a callback, so it recurses, its depth held to
// MaxTypedDepth (128) both ways, and when decoding to avro_options::max_depth
// below it (as cbor's typed walk, detail/cbor_graph.h). The containers are
// out of line, so that a level's frame holds the dispatch and the scalars
// alone, and a record's scratch field list (a type described object by
// object, ~2.1 KB) is in the frame of the first two record levels alone
// (ShallowRecords: a record a call costs no allocation), deeper the walk's
// on the heap, one a depth (ScratchLists). At the limit of 128 levels the
// walk takes (stack painted below the call, Release): decoding 33.5 KB a
// record>array type, 40.6 KB record>union>record (a pointer's level held,
// DESIGN 1521), 38.1 KB record>map; encoding 36.2, 49.8 and 62.4 KB, within a
// 128 KB stack (AvroKeptPlaces.TheWalksStackAtTheirLimit,
// Avro.SmallStackRecursiveTypes); a failure's message is made out of line
// and an entry set or read in place is reached with no callback, so that a
// build without optimisation holds no string and no closure a level. Where
// a level costs more (no optimisation, a sanitizer), a net under the
// recursion refuses before the stack ends (StackNet).
// Counts the data declares (an array's block, a string's length) are
// believed only as far as the bytes left can hold them.
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/frame_stack.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/detail/value_ops.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/field_list.h>
#include <sgcl/core/make_tracked.h>
#include <sgcl/core/mapper.h>
#include <sgcl/core/slice.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/avro.h>
#include <sgcl/encoding/detail/held_store.h>
#include <sgcl/encoding/error.h>
#include <sgcl/encoding/json.h>
#include <sgcl/time/date.h>
#include <sgcl/time/zone.h>
#include <src/encoding/detail/held_entries.h>
#include <src/encoding/detail/kept_way.h>
#include <src/encoding/detail/kind_values.h>
#include <src/encoding/detail/plain_copies.h>
#include <sgcl/time/datetime.h>
#include <src/encoding/detail/avro_schema.h>
#include <sgcl/core/detail/keyed_hash.h>
#include <sgcl/core/detail/lent.h>
#include <src/core/detail/stack_guard.h>
#include <sgcl/core/map.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <typeinfo>
#include <unordered_map>
#include <stdexcept>
#include <utility>
#include <vector>

namespace sgcl::inline v1::encoding::detail {
    namespace {
        using Schema = AvroSchemaData;

        // ---- the bytes

        struct Cursor {
            const uint8_t* begin;
            const uint8_t* p;
            const uint8_t* end;

            uint64_t left() const noexcept {
                return uint64_t(end - p);
            }

            uint64_t offset() const noexcept {
                return uint64_t(p - begin);
            }
        };

        struct Fail {
            errc code;
            uint64_t offset;
            std::string why;
        };

        [[noreturn]] void fail(errc code, const Cursor& c, std::string why) {
            throw Fail{code, c.offset(), std::move(why)};
        }

        // The same for a message that is a literal, or a literal and a name:
        // the text made here, out of line, so that the caller's frame holds
        // no string (in a build without optimisation each temporary is a
        // slot of the frame, on every level of the typed walk)
        [[noreturn]] SGCL_NOINLINE void fail(errc code, const Cursor& c, const char* why) {
            throw Fail{code, c.offset(), std::string(why)};
        }

        [[noreturn]] SGCL_NOINLINE void fail(errc code, const Cursor& c, const char* why, const char* name) {
            throw Fail{code, c.offset(), std::string(why) + name};
        }

        int64_t read_long(Cursor& c) {
            uint64_t v = 0;
            for (int shift = 0; shift < 70; shift += 7) {
                if (c.p == c.end) {
                    fail(errc::unexpected_end, c, "a varint cut off");
                }
                uint8_t b = *c.p++;
                if (shift == 63 && (b & 0x7E)) {
                    fail(errc::out_of_range, c, "a varint past 64 bits");
                }
                v |= uint64_t(b & 0x7F) << shift;
                if (!(b & 0x80)) {
                    return int64_t(v >> 1) ^ -int64_t(v & 1);
                }
            }
            fail(errc::out_of_range, c, "a varint past 10 bytes");
        }

        int32_t read_int(Cursor& c) {
            int64_t v = read_long(c);
            if (v < INT32_MIN || v > INT32_MAX) {
                fail(errc::out_of_range, c, "an int past 32 bits");
            }
            return int32_t(v);
        }

        const uint8_t* take(Cursor& c, uint64_t n) {
            if (n > c.left()) {
                fail(errc::unexpected_end, c, "a value past the end of the data");
            }
            const uint8_t* at = c.p;
            c.p += n;
            return at;
        }

        // A length or a count: not negative, within the limit and the bytes left
        uint64_t read_length(Cursor& c, uint64_t limit) {
            int64_t n = read_long(c);
            if (n < 0) {
                fail(errc::syntax, c, "a negative length");
            }
            if (uint64_t(n) > limit) {
                fail(errc::limit_exceeded, c, "a value past avro_options::max_bytes");
            }
            if (uint64_t(n) > c.left()) {
                fail(errc::unexpected_end, c, "a length past the end of the data");
            }
            return uint64_t(n);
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

        void put_float(std::string& out, float f) {
            uint32_t u;
            std::memcpy(&u, &f, 4);
            for (int i = 0; i < 4; ++i) {
                out += char(uint8_t(u >> (8 * i)));
            }
        }

        void put_double(std::string& out, double d) {
            uint64_t u;
            std::memcpy(&u, &d, 8);
            for (int i = 0; i < 8; ++i) {
                out += char(uint8_t(u >> (8 * i)));
            }
        }

        float get_float(Cursor& c) {
            const uint8_t* p = take(c, 4);
            uint32_t u = uint32_t(p[0]) | uint32_t(p[1]) << 8 | uint32_t(p[2]) << 16 | uint32_t(p[3]) << 24;
            float f;
            std::memcpy(&f, &u, 4);
            return f;
        }

        double get_double(Cursor& c) {
            const uint8_t* p = take(c, 8);
            uint64_t u = 0;
            for (int i = 7; i >= 0; --i) {
                u = u << 8 | p[i];
            }
            double d;
            std::memcpy(&d, &u, 8);
            return d;
        }

        bool valid_utf8(std::string_view s) noexcept {
            size_t i = 0;
            while (i < s.size()) {
                uint8_t c = uint8_t(s[i]);
                if (c < 0x80) {
                    ++i;
                    continue;
                }
                size_t len = (c >= 0xC2 && c <= 0xDF) ? 2 : (c >= 0xE0 && c <= 0xEF) ? 3 : (c >= 0xF0 && c <= 0xF4) ? 4 : 0;
                if (!len || i + len > s.size()) {
                    return false;
                }
                uint32_t cp = c & (len == 2 ? 0x1F : len == 3 ? 0x0F : 0x07);
                for (size_t k = 1; k < len; ++k) {
                    uint8_t d = uint8_t(s[i + k]);
                    if ((d & 0xC0) != 0x80) {
                        return false;
                    }
                    cp = cp << 6 | (d & 0x3F);
                }
                if ((len == 3 && (cp < 0x800 || (cp >= 0xD800 && cp < 0xE000))) || (len == 4 && (cp < 0x10000 || cp > 0x10FFFF))) {
                    return false;
                }
                i += len;
            }
            return true;
        }

        // Bytes as the JSON encoding writes them: each byte the code point of its value
        std::string latin1(std::string_view b) {
            std::string out;
            out.reserve(b.size());
            for (unsigned char c : b) {
                if (c < 0x80) {
                    out += char(c);
                } else {
                    out += char(0xC0 | (c >> 6));
                    out += char(0x80 | (c & 0x3F));
                }
            }
            return out;
        }

        // And back: false for a code point past 255
        bool from_latin1(std::string_view s, std::string& out) {
            out.clear();
            size_t i = 0;
            while (i < s.size()) {
                uint8_t c = uint8_t(s[i]);
                if (c < 0x80) {
                    out += char(c);
                    ++i;
                } else if ((c == 0xC2 || c == 0xC3) && i + 1 < s.size() && (uint8_t(s[i + 1]) & 0xC0) == 0x80) {
                    out += char(((c & 0x03) << 6) | (uint8_t(s[i + 1]) & 0x3F));
                    i += 2;
                } else {
                    return false;
                }
            }
            return true;
        }

        json real(double d) {
            if (std::isnan(d)) {
                return json(string("NaN"));
            }
            if (std::isinf(d)) {
                return json(string(d > 0 ? "Infinity" : "-Infinity"));
            }
            return json(d);
        }

        bool real_of(const json& j, double& d) {
            if (auto v = encoding::detail::number_double(j)) {
                d = *v;
                return true;
            }
            if (!j.is_string()) {
                return false;
            }
            auto s = j.as_string();
            if (s.as_string_view() == "NaN") {
                d = std::nan("");
            } else if (s.as_string_view() == "Infinity") {
                d = HUGE_VAL;
            } else if (s.as_string_view() == "-Infinity") {
                d = -HUGE_VAL;
            } else {
                return false;
            }
            return true;
        }

        // ---- a datum to json, by an explicit stack

        // What a datum may cost beside its bytes:
        // - items of a type of no bytes (null, an empty record): a few bytes
        //   of count would make any number of them, so a datum holds 1024 and
        //   one more each 8 bytes of its data (a json value of one is about
        //   72 bytes: then no more than a value of one byte costs);
        // - the values walked (each a step of a decoder): 1024, its schema's
        //   free walk (AvroSchemaData::free_walk: its root's walk, at most
        //   1024 and 16 a byte of its text) and 16 a byte of its data; the
        //   root's whole walk (AvroNode::walk: a record's fields, its records'
        //   fields: what any datum of it walks) is charged first. A record
        //   of many fields of no bytes (null, empty records) is walked field
        //   by field however few bytes hold it: a block's 1024 such records of
        //   10 000 nulls were 10^7 steps from 20 bytes. The walk is charged
        //   where it is chosen, not a value at a time: a block's items (its
        //   count times the item's walk), a union's branch (its walk).
        // A container's records share one (AvroWork): its bytes so far pay,
        // its schema's free walk is had once, not each record its own 1024.
        struct Budget {
            uint64_t zero_items = 1024;
            uint64_t visits = 1024;

            Budget() noexcept = default;

            Budget(uint64_t bytes, uint64_t free_walk) noexcept
            : zero_items(1024 + bytes / 8), visits(1024 + free_walk + 16 * bytes) {
            }

            // the container's running work: what its bytes allow, less what its records took
            Budget(const AvroWork& w, uint64_t free_walk) noexcept {
                uint64_t z = 1024 + w.bytes / 8, v = 1024 + free_walk + 16 * w.bytes;
                zero_items = z > w.zero_items ? z - w.zero_items : 0;
                visits = v > w.visits ? v - w.visits : 0;
            }
        };

        // n values to walk (a block's items' walks, a union branch's)
        SGCL_INLINE_HOT void charge(const Cursor& c, Budget& b, uint64_t n) {
            if (n > b.visits) {
                fail(errc::limit_exceeded, c, "values walked past 1024 and 16 a byte of the data");
            }
            b.visits -= n;
        }

        // What a datum took of a container's running work
        struct WorkTaken {
            AvroWork* work;
            const Budget& b;
            uint64_t zero_items, visits;

            WorkTaken(AvroWork* w, const Budget& budget) noexcept
            : work(w), b(budget), zero_items(budget.zero_items), visits(budget.visits) {
            }

            ~WorkTaken() {
                if (work) {
                    work->zero_items += zero_items - b.zero_items;
                    work->visits += visits - b.visits;
                }
            }
        };

        // How many items of a block the bytes left can hold, and what they walk
        void check_count(Cursor& c, uint64_t count, uint64_t per_item, uint64_t walk, uint64_t& total, const avro_options& o, Budget& budget) {
            total += count;
            if (total > o.max_items) {
                fail(errc::limit_exceeded, c, "an array or map past avro_options::max_items");
            }
            if (per_item) {
                if (count > c.left() / per_item) {
                    fail(errc::unexpected_end, c, "a block's count past what the data left can hold");
                }
            } else {
                if (count > budget.zero_items) {
                    fail(errc::limit_exceeded, c, "items of no bytes past 1024 and one each 8 bytes of the datum");
                }
                budget.zero_items -= count;
            }
            if (count > budget.visits / walk) {
                fail(errc::limit_exceeded, c, "values walked past 1024 and 16 a byte of the data");
            }
            budget.visits -= count * walk;
        }

        // The next block's count of an array or a map (a negative count is
        // followed by the block's byte size, which is read and passed)
        uint64_t block_count(Cursor& c) {
            int64_t n = read_long(c);
            if (n < 0) {
                if (n == INT64_MIN) {
                    fail(errc::out_of_range, c, "a block count past 63 bits");
                }
                n = -n;
                (void)read_long(c);
            }
            return uint64_t(n);
        }

        struct JsonFrame {
            uint32_t node = 0;
            uint32_t index = 0;          // a record's next field
            uint64_t left = 0;           // an array's or map's items left in the block
            uint64_t total = 0;
            bool started = false;        // an array's or map's first block read
            json::builder b;
            string key;                  // a map's key read, its value next
            string branch;               // a union's branch, its value next (JSON encoding)
        };

        // A scalar of the node read as json; false when the node is a container (its frame pushed)
        bool scalar(const Schema& s, uint32_t node, Cursor& c, const avro_options& o, json& out, vector<JsonFrame>& stack, bool plain, Budget& budget) {
            const AvroNode& n = s.nodes[node];
            switch (n.type) {
                case AvroType::null: out = json(); return true;
                case AvroType::boolean: {
                    uint8_t b = *take(c, 1);
                    if (b > 1) {
                        fail(errc::syntax, c, "a boolean that is neither 0 nor 1");
                    }
                    out = json(b == 1);
                    return true;
                }
                case AvroType::int_: out = json(read_int(c)); return true;
                case AvroType::long_: out = json(read_long(c)); return true;
                case AvroType::float_: out = real(double(get_float(c))); return true;
                case AvroType::double_: out = real(get_double(c)); return true;
                case AvroType::bytes: {
                    uint64_t len = read_length(c, o.max_bytes);
                    out = json(string(latin1(std::string_view(reinterpret_cast<const char*>(take(c, len)), len))));
                    return true;
                }
                case AvroType::string: {
                    uint64_t len = read_length(c, o.max_bytes);
                    std::string_view v(reinterpret_cast<const char*>(take(c, len)), len);
                    if (!valid_utf8(v)) {
                        fail(errc::invalid_utf8, c, "a string that is not UTF-8");
                    }
                    out = json(string(v));
                    return true;
                }
                case AvroType::fixed:
                    out = json(string(latin1(std::string_view(reinterpret_cast<const char*>(take(c, n.size)), n.size))));
                    return true;
                case AvroType::enum_: {
                    int64_t i = read_long(c);
                    if (i < 0 || uint64_t(i) >= n.symbols.size()) {
                        fail(errc::out_of_range, c, "an enum index past its symbols");
                    }
                    out = json(string(n.symbols[size_t(i)]));
                    return true;
                }
                case AvroType::union_: {
                    int64_t i = read_long(c);
                    if (i < 0 || uint64_t(i) >= n.children.size()) {
                        fail(errc::out_of_range, c, "a union index past its branches");
                    }
                    uint32_t branch = n.children[size_t(i)];
                    charge(c, budget, s.nodes[branch].walk);
                    if (s.nodes[branch].type == AvroType::null) {
                        out = json();
                        return true;
                    }
                    if (stack.size() >= o.max_depth) {
                        fail(errc::depth_limit, c, "values nested past avro_options::max_depth");
                    }
                    JsonFrame f;
                    f.node = node;
                    f.branch = plain ? string() : string(avro_branch_key(s.nodes[branch]));
                    f.index = uint32_t(i);
                    stack.push_back(std::move(f));
                    return false;
                }
                default: {
                    if (stack.size() >= o.max_depth) {
                        fail(errc::depth_limit, c, "values nested past avro_options::max_depth");
                    }
                    JsonFrame f;
                    f.node = node;
                    stack.push_back(std::move(f));
                    return false;
                }
            }
        }

        // shared: the budget of a typed walk this datum is a json of
        json to_json(const Schema& s, uint32_t root, Cursor& c, const avro_options& o, bool plain, AvroWork* work = nullptr, Budget* shared = nullptr) {
            vector<JsonFrame> stack;
            Budget own = work ? Budget(*work, s.free_walk) : Budget(c.left(), s.free_walk);
            Budget& budget = shared ? *shared : own;
            WorkTaken taken(shared ? nullptr : work, own);
            if (!shared) {
                charge(c, budget, s.nodes[root].walk);   // the root's walk (a shared budget's walker charged it)
            }
            json result;
            if (scalar(s, root, c, o, result, stack, plain, budget)) {
                return result;
            }
            json done;           // a value finished, to hand to the frame below
            bool have = false;
            while (!stack.empty()) {
                JsonFrame& f = stack.back();
                const AvroNode& n = s.nodes[f.node];
                if (have) {
                    have = false;
                    switch (n.type) {
                        case AvroType::record: f.b.set(string(n.fields[f.index - 1].name), done); break;
                        case AvroType::array: f.b.push_back(done); break;
                        case AvroType::map: f.b.set(f.key, done); break;
                        case AvroType::union_: {
                            // the branch's value: wrapped in {"branch": value} (plain: as it is)
                            json v = f.branch.empty() ? done : json::object({json::member{f.branch, done}});
                            stack.pop_back();   // f is gone past this
                            if (stack.empty()) {
                                return v;
                            }
                            done = v;
                            have = true;
                            continue;
                        }
                        default: break;
                    }
                }
                uint32_t child = UINT32_MAX;
                switch (n.type) {
                    case AvroType::record:
                        if (f.index < n.fields.size()) {
                            child = n.fields[f.index++].type;
                        }
                        break;
                    case AvroType::array:
                    case AvroType::map:
                        if (f.left == 0) {
                            f.started = true;
                            uint64_t count = block_count(c);
                            if (count) {
                                uint64_t per = s.nodes[n.children[0]].min_size + (n.type == AvroType::map ? 1 : 0);
                                check_count(c, count, per, s.nodes[n.children[0]].walk, f.total, o, budget);
                            }
                            f.left = count;
                        }
                        if (f.left) {
                            --f.left;
                            if (n.type == AvroType::map) {
                                uint64_t len = read_length(c, o.max_bytes);
                                std::string_view k(reinterpret_cast<const char*>(take(c, len)), len);
                                if (!valid_utf8(k)) {
                                    fail(errc::invalid_utf8, c, "a map key that is not UTF-8");
                                }
                                f.key = string(k);
                            }
                            child = n.children[0];
                        }
                        break;
                    case AvroType::union_:
                        child = n.children[f.index];
                        f.index = UINT32_MAX;   // its value next; then the frame ends
                        break;
                    default:
                        break;
                }
                if (child == UINT32_MAX) {
                    // the frame ends: its value
                    json v;
                    if ((n.type == AvroType::record || n.type == AvroType::map) && f.b.size() == 0) {
                        v = json::object({});
                    } else {
                        v = f.b.build();
                    }
                    stack.pop_back();
                    if (stack.empty()) {
                        return v;
                    }
                    done = v;
                    have = true;
                    continue;
                }
                json v;
                if (scalar(s, child, c, o, v, stack, plain, budget)) {
                    done = v;
                    have = true;
                }
            }
            return result;
        }

        // ---- json to a datum, by an explicit stack

        // A value to write under its node, or (node UINT32_MAX) bytes of the
        // encoder's own between values: a block's end, a map's key
        // A value being written (from_json): a view of it inside the json
        // given (which outlives the call), and of its place under the frame
        // below; a container's next child
        struct EncodeFrame {
            const json* value = nullptr;
            uint32_t node = 0;
            bool named = false;
            bool started = false;      // a container: checked, its count written
            size_t next = 0;           // a record's next field, an array's or a map's next item
            std::string_view name;     // a field's name or a map's key (named), else
            uint64_t index = 0;        // an array's element
        };
        static_assert(sizeof(void*) != 8 || sizeof(EncodeFrame) == 48, "from_json's frame: 48 bytes a level");

        // The work of encoding a schema's defaults (avro_encode_defaults): a
        // field's default may be made of other fields' defaults (a record's
        // value without them), which are encoded first; their total bounded
        struct DefaultWork {
            // a field among all (a node's first: base): its default's place
            // in the parse's list, and its state: 0 not encoded, 1 being
            // encoded (on the stack), 2 encoded
            struct Field {
                uint32_t value = UINT32_MAX;
                uint32_t node = 0;
                uint32_t index = 0;
                uint8_t state = 0;
            };

            std::vector<uint32_t> base;
            std::vector<Field> fields;
            uint64_t work = 0;               // the values walked and the bytes encoded so far
            uint64_t limit = 0;
        };

        struct DefaultsTooLarge {};

        struct Mismatch {
            std::string path;
            std::string why;
        };

        [[noreturn]] void mismatch(const std::string& path, std::string why) {
            throw Mismatch{path.empty() ? std::string("/") : path, std::move(why)};
        }

        std::string kind_of(const json& j) {
            switch (j.type()) {
                case json::kind::null: return "null";
                case json::kind::boolean: return "a boolean";
                case json::kind::number: return "a number";
                case json::kind::string: return "a string";
                case json::kind::array: return "an array";
                default: return "an object";
            }
        }

        // The branch of a union named so in the JSON encoding, or -1
        int64_t named_branch(const Schema& s, const AvroNode& u, std::string_view name) noexcept {
            if (u.branches) {
                const auto& v = u.branches->by_name;
                auto it = std::lower_bound(v.begin(), v.end(), name, [&](uint32_t i, std::string_view k) { return avro_branch_key(s.nodes[u.children[i]]) < k; });
                return it != v.end() && avro_branch_key(s.nodes[u.children[*it]]) == name ? int64_t(*it) : -1;
            }
            for (size_t i = 0; i < u.children.size(); ++i) {
                if (avro_branch_key(s.nodes[u.children[i]]) == name) {
                    return int64_t(i);
                }
            }
            return -1;
        }

        // The union's branch of a type (the first of a named one), or -1
        int64_t typed_branch(const Schema& s, const AvroNode& u, AvroType t) noexcept {
            if (u.branches) {
                uint32_t i = u.branches->first[size_t(t)];
                return i == UINT32_MAX ? -1 : int64_t(i);
            }
            for (size_t i = 0; i < u.children.size(); ++i) {
                if (s.nodes[u.children[i]].type == t) {
                    return int64_t(i);
                }
            }
            return -1;
        }

        // The first branch of a union a value of the plain form matches (its kind)
        int64_t plain_branch(const Schema& s, const AvroNode& u, const json& v) {
            for (size_t i = 0; i < u.children.size(); ++i) {
                const AvroNode& b = s.nodes[u.children[i]];
                bool ok = false;
                switch (b.type) {
                    case AvroType::null: ok = v.is_null(); break;
                    case AvroType::boolean: ok = v.type() == json::kind::boolean; break;
                    case AvroType::int_: {
                        auto x = encoding::detail::number_int(v);
                        ok = x && *x >= INT32_MIN && *x <= INT32_MAX;
                        break;
                    }
                    case AvroType::long_: ok = bool(encoding::detail::number_int(v)); break;
                    case AvroType::float_: case AvroType::double_: {
                        double d;
                        ok = real_of(v, d);
                        break;
                    }
                    case AvroType::bytes: case AvroType::string: ok = v.is_string(); break;
                    case AvroType::enum_: {
                        auto x = encoding::detail::string_of(v);
                        ok = x && avro_symbol(b, x->as_string_view()) >= 0;
                        break;
                    }
                    case AvroType::fixed: {
                        std::string raw;
                        auto x = encoding::detail::string_of(v);
                        ok = x && from_latin1(x->as_string_view(), raw) && raw.size() == b.size;
                        break;
                    }
                    case AvroType::record: case AvroType::map: ok = v.is_object(); break;
                    case AvroType::array: ok = v.is_array(); break;
                    default: break;
                }
                if (ok) {
                    return int64_t(i);
                }
            }
            return -1;
        }

        [[noreturn]] void default_fault(const Schema& s, const std::string& path, const AvroField& field) {
            const AvroFault& x = s.faults[field.default_fault - 1];
            mismatch(x.path == "/" ? path : path + x.path.str(), x.why.str());
        }

        // A json of the JSON encoding in the binary one; with work, a field's
        // default (the plain form: a union's value unwrapped, of its first
        // branch the value's kind matches), and then UINT32_MAX when it is
        // done, or a field whose default it holds and is to be encoded first.
        // A container's frame takes its children one at a time, so the stack
        // holds a frame a level (48 bytes), never a frame a child; a
        // frame names its place under the one below (a field's name, a map's
        // key: views into the value; an element's index), and the path is
        // made of them only when a mismatch is reported (pitfall 10)
        uint32_t from_json(const Schema& s, uint32_t root, const json& top, std::string& out, DefaultWork* work = nullptr) {
            const bool plain = work != nullptr;
            std::vector<EncodeFrame> stack;
            stack.push_back(EncodeFrame{&top, root});
            // the path of the top frame, then name below it when given
            auto path = [&](std::string_view name = {}, bool named = false) {
                std::string p;
                for (size_t k = 1; k < stack.size(); ++k) {
                    p += '/';
                    if (stack[k].named) {
                        p += stack[k].name;
                    } else {
                        p += std::to_string(stack[k].index);
                    }
                }
                if (named) {
                    p += '/';
                    p += name;
                }
                return p;
            };
            while (!stack.empty()) {
                if (work && ++work->work + out.size() > work->limit) {
                    throw DefaultsTooLarge{};
                }
                EncodeFrame& f = stack.back();
                const AvroNode& n = s.nodes[f.node];
                const json& v = *f.value;
                if (!f.started) {
                    switch (n.type) {
                        case AvroType::null:
                            if (!v.is_null()) mismatch(path(), "null expected, " + kind_of(v) + " found");
                            stack.pop_back();
                            continue;
                        case AvroType::boolean: {
                            auto b = encoding::detail::boolean_of(v);
                            if (!b) mismatch(path(), "a boolean expected, " + kind_of(v) + " found");
                            out += char(*b ? 1 : 0);
                            stack.pop_back();
                            continue;
                        }
                        case AvroType::int_: {
                            auto x = encoding::detail::number_int(v);
                            if (!x || *x < INT32_MIN || *x > INT32_MAX) mismatch(path(), "an int expected");
                            put_long(out, *x);
                            stack.pop_back();
                            continue;
                        }
                        case AvroType::long_: {
                            auto x = encoding::detail::number_int(v);
                            if (!x) mismatch(path(), "a long expected");
                            put_long(out, *x);
                            stack.pop_back();
                            continue;
                        }
                        case AvroType::float_:
                        case AvroType::double_: {
                            double d;
                            if (!real_of(v, d)) mismatch(path(), "a number expected, " + kind_of(v) + " found");
                            if (n.type == AvroType::float_) put_float(out, float(d)); else put_double(out, d);
                            stack.pop_back();
                            continue;
                        }
                        case AvroType::string: {
                            auto x = encoding::detail::string_of(v);
                            if (!x) mismatch(path(), "a string expected, " + kind_of(v) + " found");
                            put_bytes(out, x->as_string_view());
                            stack.pop_back();
                            continue;
                        }
                        case AvroType::bytes:
                        case AvroType::fixed: {
                            auto x = encoding::detail::string_of(v);
                            std::string raw;
                            if (!x || !from_latin1(x->as_string_view(), raw)) mismatch(path(), "bytes expected (a string of code points 0-255)");
                            if (n.type == AvroType::fixed) {
                                if (raw.size() != n.size) mismatch(path(), "a fixed of " + std::to_string(n.size) + " bytes expected, " + std::to_string(raw.size()) + " found");
                                out += raw;
                            } else {
                                put_bytes(out, raw);
                            }
                            stack.pop_back();
                            continue;
                        }
                        case AvroType::enum_: {
                            auto x = encoding::detail::string_of(v);
                            int64_t i = x ? avro_symbol(n, x->as_string_view()) : -1;
                            if (i < 0) mismatch(path(), "one of the enum's symbols expected");
                            put_long(out, i);
                            stack.pop_back();
                            continue;
                        }
                        case AvroType::union_: {
                            // the branch's value in this frame, at the union's place
                            int64_t branch = -1;
                            const json* inner = &v;
                            if (plain) {
                                branch = plain_branch(s, n, v);
                            } else if (v.is_null()) {
                                branch = typed_branch(s, n, AvroType::null);
                            } else if (v.is_object() && v.size() == 1) {
                                const json::member& m = v.members()[0];
                                branch = named_branch(s, n, m.key.as_string_view());
                                inner = &m.value;
                            }
                            if (branch < 0) mismatch(path(), "a value of none of the union's branches");
                            put_long(out, branch);
                            f.node = n.children[size_t(branch)];
                            f.value = inner;
                            continue;
                        }
                        case AvroType::record:
                            if (!v.is_object()) mismatch(path(), "a record (an object) expected, " + kind_of(v) + " found");
                            break;
                        case AvroType::array:
                            if (!v.is_array()) mismatch(path(), "an array expected, " + kind_of(v) + " found");
                            if (v.size()) {
                                put_long(out, int64_t(v.size()));
                            }
                            break;
                        case AvroType::map:
                            if (!v.is_object()) mismatch(path(), "a map (an object) expected, " + kind_of(v) + " found");
                            if (v.size()) {
                                put_long(out, int64_t(v.size()));
                            }
                            break;
                    }
                    f.started = true;
                }
                // a container's next child, or its end
                const size_t i = f.next;
                if (n.type == AvroType::record) {
                    if (i == n.fields.size()) {
                        stack.pop_back();
                        continue;
                    }
                    ++f.next;
                    // found by the object's index past 16 members, not by a scan
                    const auto& field = n.fields[i];
                    const json* fv = nullptr;
                    if (v.size() > AvroScan) {
                        fv = JsonAccess::member_of(v, field.name);
                    } else {
                        for (const auto& m : v.members()) {
                            if (m.key.as_string_view() == field.name) {
                                fv = &m.value;
                                break;
                            }
                        }
                    }
                    if (fv) {
                        EncodeFrame child{fv, field.type};
                        child.name = field.name;
                        child.named = true;
                        stack.push_back(child);   // f is gone past this
                        continue;
                    }
                    if (!field.has_default) mismatch(path(field.name, true), "a field without a value or a default");
                    if (work) {
                        // a default's own value without the field: its default encoded first
                        uint32_t id = work->base[f.node] + uint32_t(i);
                        if (work->fields[id].state == 1) mismatch(path(field.name, true), "a default that holds itself");
                        if (work->fields[id].state == 0) return id;
                    }
                    // the default encoded once (the plain form: its unions unwrapped)
                    if (field.default_fault) {
                        default_fault(s, path(field.name, true), field);
                    }
                    out += field.default_bin;
                    continue;
                }
                if (i == v.size()) {
                    out += '\0';   // an array's or a map's end (after its block)
                    stack.pop_back();
                    continue;
                }
                ++f.next;
                EncodeFrame child{nullptr, n.children[0]};
                if (n.type == AvroType::array) {
                    child.value = &v[i];
                    child.index = i;
                } else {
                    const json::member& m = v.members()[i];
                    put_bytes(out, m.key.as_string_view());
                    child.value = &m.value;
                    child.name = m.key.as_string_view();
                    child.named = true;
                }
                stack.push_back(child);
            }
            return UINT32_MAX;
        }


        // ---- a value passed over (a writer's field the reader has not), by an explicit stack

        void skip(const Schema& s, uint32_t root, Cursor& c, const avro_options& o, Budget& budget) {
            struct Skip {
                uint32_t node;
                uint32_t index;
                uint64_t left;
                uint64_t total;
            };
            std::vector<Skip> stack;
            stack.push_back({root, 0, 0, 0});
            bool fresh = true;   // the top frame's node not yet entered
            while (!stack.empty()) {
                Skip& f = stack.back();
                const AvroNode& n = s.nodes[f.node];
                if (fresh) {
                    fresh = false;
                    switch (n.type) {
                        case AvroType::null: stack.pop_back(); continue;
                        case AvroType::boolean: take(c, 1); stack.pop_back(); continue;
                        case AvroType::int_: case AvroType::long_: case AvroType::enum_: read_long(c); stack.pop_back(); continue;
                        case AvroType::float_: take(c, 4); stack.pop_back(); continue;
                        case AvroType::double_: take(c, 8); stack.pop_back(); continue;
                        case AvroType::bytes: case AvroType::string: take(c, read_length(c, o.max_bytes)); stack.pop_back(); continue;
                        case AvroType::fixed: take(c, n.size); stack.pop_back(); continue;
                        case AvroType::union_: {
                            int64_t i = read_long(c);
                            if (i < 0 || uint64_t(i) >= n.children.size()) {
                                fail(errc::out_of_range, c, "a union index past its branches");
                            }
                            f.node = n.children[size_t(i)];
                            charge(c, budget, s.nodes[f.node].walk);
                            fresh = true;
                            continue;
                        }
                        default: break;
                    }
                    if (stack.size() > o.max_depth) {
                        fail(errc::depth_limit, c, "values nested past avro_options::max_depth");
                    }
                }
                uint32_t child = UINT32_MAX;
                if (n.type == AvroType::record) {
                    if (f.index < n.fields.size()) {
                        child = n.fields[f.index++].type;
                    }
                } else {
                    if (f.left == 0) {
                        uint64_t count = block_count(c);
                        if (count) {
                            check_count(c, count, s.nodes[n.children[0]].min_size + (n.type == AvroType::map ? 1 : 0), s.nodes[n.children[0]].walk, f.total, o, budget);
                        }
                        f.left = count;
                    }
                    if (f.left) {
                        --f.left;
                        if (n.type == AvroType::map) {
                            take(c, read_length(c, o.max_bytes));
                        }
                        child = n.children[0];
                    }
                }
                if (child == UINT32_MAX) {
                    stack.pop_back();
                    continue;
                }
                stack.push_back({child, 0, 0, 0});
                fresh = true;
            }
        }

        // ---- schema resolution, by a plan of the (writer, reader) pairs of types

        bool named(AvroType t) noexcept {
            return t == AvroType::record || t == AvroType::enum_ || t == AvroType::fixed;
        }

        // The aliases of a schema's named types whose unqualified name is k
        // (AvroSchemaData::aliases), a run sorted by the node
        std::pair<const AvroAlias*, const AvroAlias*> aliases_named(const Schema& s, std::string_view k) noexcept {
            auto text = [&](const AvroAlias& a) { return avro_unqualified(s.nodes[a.field].aliases[a.alias]); };
            const AvroAlias* b = s.aliases.data();
            const AvroAlias* e = b + s.aliases.size();
            const AvroAlias* lo = std::lower_bound(b, e, k, [&](const AvroAlias& a, std::string_view x) { return text(a) < x; });
            const AvroAlias* hi = std::upper_bound(lo, e, k, [&](std::string_view x, const AvroAlias& a) { return x < text(a); });
            return {lo, hi};
        }

        // Whether the reader's named type r reads the writer's name: the
        // same unqualified name, or an alias of r of it (spec, "Aliases";
        // a full alias equal to the name is one of them). Past AvroScan
        // aliases by the schema's alias index, not a scan of r's aliases
        bool same_name(std::string_view writer_name, const Schema& rs, uint32_t r) noexcept {
            const AvroNode& rn = rs.nodes[r];
            const std::string_view k = avro_unqualified(writer_name);
            if (avro_unqualified(rn.name) == k) {
                return true;
            }
            if (rn.aliases.size() <= AvroScan) {
                for (const auto& a : rn.aliases) {
                    if (avro_unqualified(a) == k) {
                        return true;
                    }
                }
                return false;
            }
            auto [lo, hi] = aliases_named(rs, k);
            const AvroAlias* it = std::lower_bound(lo, hi, r, [](const AvroAlias& a, uint32_t n) { return a.field < n; });
            return it != hi && it->field == r;
        }

        // The spec's promotions: int to long, float or double; long to float
        // or double; float to double; string and bytes to each other
        bool promotes(AvroType w, AvroType r) noexcept {
            switch (w) {
                case AvroType::int_: return r == AvroType::long_ || r == AvroType::float_ || r == AvroType::double_;
                case AvroType::long_: return r == AvroType::float_ || r == AvroType::double_;
                case AvroType::float_: return r == AvroType::double_;
                case AvroType::string: return r == AvroType::bytes;
                case AvroType::bytes: return r == AvroType::string;
                default: return false;
            }
        }

        // Whether the writer's type is read as the reader's at this level
        // (spec, "Schema Resolution": the same type, a promotion; a union
        // is the caller's)
        bool matches(const AvroNode& w, const Schema& rs, uint32_t r) noexcept {
            const AvroNode& rn = rs.nodes[r];
            if (w.type == rn.type) {
                return !named(w.type) || (same_name(w.name, rs, r) && (w.type != AvroType::fixed || w.size == rn.size));
            }
            return promotes(w.type, rn.type);
        }

        // The key of a union's branch in AvroUnionIndex::by_match
        struct MatchKey {
            AvroType type;
            std::string_view name;   // unqualified
            uint32_t size;           // a fixed's

            static MatchKey of(const AvroNode& n) noexcept {
                return MatchKey{n.type, avro_unqualified(n.name), n.type == AvroType::fixed ? n.size : 0};
            }

            int compare(const MatchKey& o) const noexcept {
                if (type != o.type) {
                    return type < o.type ? -1 : 1;
                }
                if (int c = name.compare(o.name)) {
                    return c;
                }
                return size == o.size ? 0 : size < o.size ? -1 : 1;
            }
        };

        // The first branch of the reader's union u the writer's type w is read
        // as, or -1; steps counts the work past a lookup (the plan's budget).
        // Past AvroScan branches by the union's index: an unnamed type its
        // type's first branch and its promotions', a named one the run of its
        // unqualified name, and each reader's type with an alias of that name
        // found in the run of its own
        int64_t reader_branch(const AvroNode& w, const Schema& rs, const AvroNode& u, uint64_t& steps) noexcept {
            if (!u.branches) {
                steps += u.children.size();
                for (size_t i = 0; i < u.children.size(); ++i) {
                    if (matches(w, rs, u.children[i])) {
                        return int64_t(i);
                    }
                }
                return -1;
            }
            const AvroUnionIndex& x = *u.branches;
            uint32_t best = UINT32_MAX;
            if (!named(w.type)) {
                for (size_t t = 0; t < AvroTypes; ++t) {
                    if (AvroType(t) == w.type || promotes(w.type, AvroType(t))) {
                        best = std::min(best, x.first[t]);
                    }
                }
                return best == UINT32_MAX ? -1 : int64_t(best);
            }
            auto run = [&](const MatchKey& k) {
                return std::lower_bound(x.by_match.begin(), x.by_match.end(), k,
                                        [&](uint32_t i, const MatchKey& key) { return MatchKey::of(rs.nodes[u.children[i]]).compare(key) < 0; });
            };
            const MatchKey k = MatchKey::of(w);
            auto it = run(k);
            if (it != x.by_match.end() && MatchKey::of(rs.nodes[u.children[*it]]).compare(k) == 0) {
                best = *it;   // a run's first is its least index
            }
            auto [lo, hi] = aliases_named(rs, k.name);
            steps += uint64_t(hi - lo);
            for (const AvroAlias* a = lo; a != hi; ++a) {
                const AvroNode& cn = rs.nodes[a->field];
                if ((a != lo && a[-1].field == a->field) || cn.type != w.type || (w.type == AvroType::fixed && cn.size != w.size)) {
                    continue;
                }
                const MatchKey ck = MatchKey::of(cn);
                for (auto jt = run(ck); jt != x.by_match.end() && *jt < best && MatchKey::of(rs.nodes[u.children[*jt]]).compare(ck) == 0; ++jt) {
                    ++steps;
                    if (u.children[*jt] == a->field) {
                        best = *jt;
                        break;
                    }
                }
            }
            return best == UINT32_MAX ? -1 : int64_t(best);
        }

        // The reader's field a writer's field goes to, or -1: the first
        // named so or with that alias (the record's indexes: no scan of its
        // fields a field, past AvroScan)
        int64_t reader_field(const AvroNode& r, const AvroField& wf) noexcept {
            if (r.order.empty() && r.alias_order.empty()) {
                // up to AvroScan fields and aliases: one scan
                for (size_t j = 0; j < r.fields.size(); ++j) {
                    const auto& rf = r.fields[j];
                    if (rf.name == wf.name || std::find(rf.aliases.begin(), rf.aliases.end(), wf.name) != rf.aliases.end()) {
                        return int64_t(j);
                    }
                }
                return -1;
            }
            int64_t j = avro_field(r, wf.name);
            int64_t a = avro_field_alias(r, wf.name);
            return j < 0 ? a : a < 0 ? j : std::min(j, a);
        }

        // A pair of the plan: the writer's type w read as the reader's r,
        // checked once, when a datum (or can_read) first reaches it. Its
        // lists are runs of the plan's pools (28 bytes a pair and 4 a slot)
        struct PlanEntry {
            uint32_t w = 0;
            uint32_t r = 0;
            int32_t branch = -1;          // (a writer's type, a reader's union): the reader's branch
            uint32_t next = UINT32_MAX;   // the first of its slots: the pairs below, UINT32_MAX until reached: a
                                          // writer's union one a branch (up to AvroScan: past them by the plan's
                                          // index, no slots each pair of a large union), a record one a writer's
                                          // field, an array, a map, a reader's union one; UINT32_MAX: none
            uint32_t to = 0;              // a record: the first of its writer's fields' reader fields (-1: passed over)
            uint32_t fill = 0;            // a record: the first of the reader's fields written from their defaults
            uint32_t fills = 0;
        };

        // The plan of a resolution: its pairs made as they are reached, each
        // once (the index of pairs), so that a datum costs its own bytes: the
        // branch of a reader's union, the fields of a record and its defaults
        // are found when the pair is made. Making them is bounded by 16 steps
        // a byte of the two schemas' texts and 4096 (a pair 16, and 1 each
        // field, branch or alias it looks at): two schemas of shared named
        // types could pair every type of one with every type of the other,
        // n^2 pairs from n bytes; so a plan holds at most a pair a byte of
        // the texts (about 80 bytes with its index and slots).
        //
        // Two lives, two forms of its lists (DESIGN 919): a plan a call makes
        // and drops before it returns (decode through a reader's schema,
        // can_read, decode_json) keeps them in the thread's lent scratch,
        // plain memory given back when the call returns (LentPlanLists,
        // DESIGN 681); the plan a container's
        // reader keeps from one record to the next (AvroPlan) keeps them
        // managed, as the state that holds it (ManagedPlanLists)
        // A call's lists: the thread's lent scratch (core/detail/lent.h), the
        // call synchronous, never suspended, its plan never handed on; the
        // call after the first allocates nothing
        struct PlanScratch {
            sgcl::detail::ScratchVector<PlanEntry> entries;
            sgcl::detail::ScratchVector<uint32_t> next;
            sgcl::detail::ScratchVector<int32_t> to;
            sgcl::detail::ScratchVector<uint32_t> fill;
            sgcl::detail::ScratchVector<int32_t> filled;
        };

        template<class F>
        void lent_each(PlanScratch& s, F& f) noexcept {
            f(s.entries);
            f(s.next);
            f(s.to);
            f(s.fill);
            f(s.filled);
        }

        struct LentPlanLists {
            sgcl::detail::Lent<PlanScratch> lent;

            PlanScratch* operator->() const noexcept {
                return lent.operator->();
            }

            // past AvroScan pairs only
            using index = std::unordered_map<uint64_t, uint32_t, sgcl::detail::KeyedHash>;
        };

        // A kept plan's lists: managed, as the state that holds them
        struct ManagedPlanLists {
            vector<PlanEntry> entries;
            vector<uint32_t> next;
            vector<int32_t> to;
            vector<uint32_t> fill;
            vector<int32_t> filled;

            ManagedPlanLists* operator->() noexcept {
                return this;
            }

            const ManagedPlanLists* operator->() const noexcept {
                return this;
            }

            using index = map<uint64_t, uint32_t, sgcl::detail::KeyedHash>;
        };

        template<class Lists>
        class BasicPlanner {
        public:
            BasicPlanner(const Schema& ws, const Schema& rs)
            : _ws(ws), _rs(rs), _left(16 * (uint64_t(ws.text.size()) + uint64_t(rs.text.size())) + 4096) {
                // a datum's few pairs without a growth of the pools
                _l->entries.reserve(AvroScan);
                _l->next.reserve(2 * AvroScan);
                _l->to.reserve(2 * AvroScan);
            }

            const Schema& writer() const noexcept {
                return _ws;
            }

            const Schema& reader() const noexcept {
                return _rs;
            }

            const PlanEntry& operator[](uint32_t e) const noexcept {
                return _l->entries[e];
            }

            size_t size() const noexcept {
                return _l->entries.size();
            }

            // A record's writer field i: its reader field, or -1
            int32_t to(uint32_t e, size_t i) const noexcept {
                return _l->to[_l->entries[e].to + i];
            }

            const uint32_t* fills(uint32_t e) const noexcept {
                return _l->fill.data() + _l->entries[e].fill;
            }

            uint32_t root(const Cursor& c) {
                return _entry(_ws.root, _rs.root, c);
            }

            // The pair below e at its slot i, made when first reached
            uint32_t next(uint32_t e, size_t i, const Cursor& c) {
                const PlanEntry& p = _l->entries[e];
                if (p.next == UINT32_MAX) {
                    // a writer's union past AvroScan branches
                    return _entry(_ws.nodes[p.w].children[i], p.r, c);
                }
                uint32_t n = _l->next[p.next + i];
                if (n != UINT32_MAX) {
                    return n;
                }
                const AvroNode& wn = _ws.nodes[p.w];
                const AvroNode& rn = _rs.nodes[p.r];
                uint32_t w, r;
                if (wn.type == AvroType::union_) {
                    w = wn.children[i];
                    r = p.r;
                } else if (rn.type == AvroType::union_) {
                    w = p.w;
                    r = rn.children[size_t(p.branch)];
                } else if (wn.type == AvroType::record) {
                    w = wn.fields[i].type;
                    r = rn.fields[size_t(_l->to[p.to + i])].type;
                } else {
                    w = wn.children[0];
                    r = rn.children[0];
                }
                const uint32_t slot = p.next + uint32_t(i);
                n = _entry(w, r, c);
                _l->next[slot] = n;
                return n;
            }

            void charge(uint64_t steps, const Cursor& c) {
                if (steps > _left) {
                    fail(errc::limit_exceeded, c, "a resolution of the two schemas past 16 steps a byte of their texts");
                }
                _left -= steps;
            }

        private:
            // The pair (w, r), made when new: up to AvroScan pairs found by a
            // scan of them, past them by the index
            uint32_t _entry(uint32_t w, uint32_t r, const Cursor& c) {
                const uint64_t key = uint64_t(w) << 32 | r;
                if (_index.empty()) {
                    for (uint32_t i = 0; i < _l->entries.size(); ++i) {
                        if (_l->entries[i].w == w && _l->entries[i].r == r) {
                            return i;
                        }
                    }
                } else if (auto it = _index.find(key); it != _index.end()) {
                    return it->second;
                }
                _make(w, r, c);
                const uint32_t id = uint32_t(_l->entries.size() - 1);
                if (!_index.empty()) {
                    _index.emplace(key, id);
                } else if (_l->entries.size() > AvroScan) {
                    for (uint32_t i = 0; i < _l->entries.size(); ++i) {
                        _index.emplace(uint64_t(_l->entries[i].w) << 32 | _l->entries[i].r, i);
                    }
                }
                return id;
            }

            uint32_t _slots(size_t n) {
                uint32_t first = uint32_t(_l->next.size());
                for (size_t k = 0; k < n; ++k) {
                    _l->next.push_back(UINT32_MAX);
                }
                return first;
            }

            void _make(uint32_t w, uint32_t r, const Cursor& c) {
                charge(16, c);
                PlanEntry p;
                p.w = w;
                p.r = r;
                const AvroNode& wn = _ws.nodes[w];
                const AvroNode& rn = _rs.nodes[r];
                if (wn.type == AvroType::union_) {
                    if (wn.children.size() <= AvroScan) {
                        p.next = _slots(wn.children.size());
                    }
                } else if (rn.type == AvroType::union_) {
                    uint64_t steps = 0;
                    int64_t j = reader_branch(wn, _rs, rn, steps);
                    charge(steps, c);
                    if (j < 0) {
                        fail(errc::type_mismatch, c, "no branch of the reader's union reads the writer's " + avro_branch_name(_ws, w));
                    }
                    p.branch = int32_t(j);
                    p.next = _slots(1);
                } else {
                    if (!matches(wn, _rs, r)) {
                        fail(errc::type_mismatch, c, "the writer's " + avro_branch_name(_ws, w) + " is not read as the reader's " + avro_branch_name(_rs, r));
                    }
                    if (wn.type == AvroType::record) {
                        charge(wn.fields.size() + rn.fields.size(), c);
                        p.to = uint32_t(_l->to.size());
                        // each reader field read from one writer field at most: a writer's field of its name and
                        // another of its alias would both be written into it (the datum one value too long)
                        auto& filled = _l->filled;
                        filled.assign(rn.fields.size(), -1);
                        for (size_t i = 0; i < wn.fields.size(); ++i) {
                            int64_t j = reader_field(rn, wn.fields[i]);
                            _l->to.push_back(int32_t(j));
                            if (j >= 0) {
                                if (filled[size_t(j)] >= 0) {
                                    fail(errc::type_mismatch, c, "the writer's fields " + wn.fields[size_t(filled[size_t(j)])].name.str() + " and " + wn.fields[i].name.str() +
                                                                     " are both read as the reader's field " + rn.fields[size_t(j)].name.str() + " of " + rn.name.str());
                                }
                                filled[size_t(j)] = int32_t(i);
                            }
                        }
                        p.next = _slots(wn.fields.size());
                        p.fill = uint32_t(_l->fill.size());
                        for (size_t j = 0; j < rn.fields.size(); ++j) {
                            if (filled[j] >= 0) {
                                continue;
                            }
                            const auto& rf = rn.fields[j];
                            if (!rf.has_default) {
                                fail(errc::missing_field, c, "the reader's field " + rf.name.str() + " of " + rn.name.str() + " has no default and the writer has no such field");
                            }
                            if (rf.default_fault) {
                                fail(errc::type_mismatch, c, "the default of " + rf.name.str() + ": " + _rs.faults[rf.default_fault - 1].why.str());
                            }
                            _l->fill.push_back(uint32_t(j));
                        }
                        p.fills = uint32_t(_l->fill.size()) - p.fill;
                    } else if (wn.type == AvroType::array || wn.type == AvroType::map) {
                        p.next = _slots(1);
                    }
                }
                _l->entries.push_back(p);
            }

            const Schema& _ws;
            const Schema& _rs;
            uint64_t _left;
            // entries, next, to, fill and filled (a record's reader fields: the writer's field read into each,
            // or -1; scratch): lent in a call's plan, managed in a kept one (Lists, above)
            Lists _l;
            // the pairs made past AvroScan, by (w, r): keyed, as the indexes are the input's (pitfall 23)
            typename Lists::index _index;
        };

        // a call's plan, dropped before the call returns
        using Planner = BasicPlanner<LentPlanLists>;
        // a container reader's plan, kept from one record to the next
        using KeptPlanner = BasicPlanner<ManagedPlanLists>;

        struct ResolveFrame {
            uint32_t e = 0;                   // its pair in the plan
            uint32_t index = 0;
            uint64_t left = 0;
            uint64_t total = 0;
            std::string out;                  // an array's or map's bytes
            std::vector<std::string> slots;   // a record's fields, in the reader's order
            int64_t target = -1;              // the reader field the writer field read now goes to
        };

        // The writer's datum as the reader's, in the binary encoding
        template<class P>
        std::string resolve(P& plan, Cursor& c, const avro_options& o, AvroWork* work = nullptr) {
            const Schema& ws = plan.writer();
            const Schema& rs = plan.reader();
            std::vector<ResolveFrame> stack;
            std::string result;
            Budget budget = work ? Budget(*work, ws.free_walk) : Budget(c.left(), ws.free_walk);
            WorkTaken taken(work, budget);
            charge(c, budget, ws.nodes[ws.root].walk);   // the root's walk
            auto target = [&]() -> std::string& {
                if (stack.empty()) {
                    return result;
                }
                auto& f = stack.back();
                return rs.nodes[plan[f.e].r].type == AvroType::record ? f.slots[size_t(f.target)] : f.out;
            };
            // a value of the pair e: a scalar written at once, a container's frame pushed
            auto start = [&](uint32_t e) {
                for (;;) {
                    const PlanEntry& p = plan[e];
                    const AvroNode& wn = ws.nodes[p.w];
                    if (wn.type == AvroType::union_) {
                        int64_t i = read_long(c);
                        if (i < 0 || uint64_t(i) >= wn.children.size()) {
                            fail(errc::out_of_range, c, "a union index past its branches");
                        }
                        charge(c, budget, ws.nodes[wn.children[size_t(i)]].walk);
                        e = plan.next(e, size_t(i), c);
                        continue;
                    }
                    if (rs.nodes[p.r].type == AvroType::union_) {
                        put_long(target(), p.branch);
                        e = plan.next(e, 0, c);
                        continue;
                    }
                    break;
                }
                const PlanEntry& p = plan[e];
                const AvroNode& wn = ws.nodes[p.w];
                const AvroNode& rn = rs.nodes[p.r];
                std::string& out = target();
                switch (wn.type) {
                    case AvroType::null: return;
                    case AvroType::boolean: {
                        uint8_t b = *take(c, 1);
                        if (b > 1) {
                            fail(errc::syntax, c, "a boolean that is neither 0 nor 1");
                        }
                        out += char(b);
                        return;
                    }
                    case AvroType::int_:
                    case AvroType::long_: {
                        int64_t v = wn.type == AvroType::int_ ? read_int(c) : read_long(c);
                        if (rn.type == AvroType::float_) put_float(out, float(v));
                        else if (rn.type == AvroType::double_) put_double(out, double(v));
                        else put_long(out, v);
                        return;
                    }
                    case AvroType::float_: {
                        float v = get_float(c);
                        if (rn.type == AvroType::double_) put_double(out, double(v)); else put_float(out, v);
                        return;
                    }
                    case AvroType::double_: put_double(out, get_double(c)); return;
                    case AvroType::bytes:
                    case AvroType::string: {
                        uint64_t len = read_length(c, o.max_bytes);
                        std::string_view v(reinterpret_cast<const char*>(take(c, len)), len);
                        if (rn.type == AvroType::string && !valid_utf8(v)) {
                            fail(errc::invalid_utf8, c, "bytes read as a string that are not UTF-8");
                        }
                        put_bytes(out, v);
                        return;
                    }
                    case AvroType::fixed: out.append(reinterpret_cast<const char*>(take(c, wn.size)), wn.size); return;
                    case AvroType::enum_: {
                        int64_t i = read_long(c);
                        if (i < 0 || uint64_t(i) >= wn.symbols.size()) {
                            fail(errc::out_of_range, c, "an enum index past its symbols");
                        }
                        const string& sym = wn.symbols[size_t(i)];
                        int64_t j = avro_symbol(rn, sym);
                        if (j < 0 && rn.has_enum_default) {
                            j = avro_symbol(rn, rn.enum_default);
                        }
                        if (j < 0) {
                            fail(errc::type_mismatch, c, "the writer's symbol " + sym.str() + " is none of the reader's");
                        }
                        put_long(out, j);
                        return;
                    }
                    default: break;
                }
                if (stack.size() >= o.max_depth) {
                    fail(errc::depth_limit, c, "values nested past avro_options::max_depth");
                }
                ResolveFrame f;
                f.e = e;
                if (wn.type == AvroType::record) {
                    // the reader's fields the writer has not: their defaults, encoded once
                    f.slots.resize(rn.fields.size());
                    const uint32_t* fill = plan.fills(e);
                    for (uint32_t k = 0; k < p.fills; ++k) {
                        f.slots[fill[k]] = rn.fields[fill[k]].default_bin;
                    }
                }
                stack.push_back(std::move(f));
            };
            start(plan.root(c));
            while (!stack.empty()) {
                ResolveFrame& f = stack.back();
                const AvroNode& wn = ws.nodes[plan[f.e].w];
                if (wn.type == AvroType::record) {
                    if (f.index < wn.fields.size()) {
                        size_t i = f.index++;
                        int32_t to = plan.to(f.e, i);
                        if (to < 0) {
                            skip(ws, wn.fields[i].type, c, o, budget);
                            continue;
                        }
                        f.target = to;
                        start(plan.next(f.e, i, c));
                        continue;
                    }
                    std::string done;
                    for (auto& slot : f.slots) {
                        done += slot;
                    }
                    stack.pop_back();
                    target() += done;
                    continue;
                }
                // an array or a map: block by block
                if (f.left == 0) {
                    uint64_t count = block_count(c);
                    if (count) {
                        check_count(c, count, ws.nodes[wn.children[0]].min_size + (wn.type == AvroType::map ? 1 : 0), ws.nodes[wn.children[0]].walk, f.total, o, budget);
                        put_long(f.out, int64_t(count));
                    }
                    f.left = count;
                    if (!count) {
                        f.out += '\0';
                        std::string done = std::move(f.out);
                        stack.pop_back();
                        target() += done;
                        continue;
                    }
                }
                --f.left;
                if (wn.type == AvroType::map) {
                    uint64_t len = read_length(c, o.max_bytes);
                    put_bytes(f.out, std::string_view(reinterpret_cast<const char*>(take(c, len)), len));
                }
                start(plan.next(f.e, 0, c));
            }
            return result;
        }

        // Whether the writer's schema is read as the reader's: every pair of
        // types reachable made once (the plan's index, its budget), in the
        // order they are found, each checked as it is made; an enum's
        // symbols checked against a reader's without a default
        std::string unreadable(const Schema& rs, const Schema& ws) {
            Planner plan(ws, rs);
            const Cursor none{nullptr, nullptr, nullptr};
            try {
                plan.root(none);
                for (uint32_t e = 0; e < plan.size(); ++e) {
                    const AvroNode& wn = ws.nodes[plan[e].w];
                    const AvroNode& rn = rs.nodes[plan[e].r];
                    if (wn.type == AvroType::enum_ && rn.type == AvroType::enum_ && !rn.has_enum_default) {
                        plan.charge(wn.symbols.size(), none);
                        for (const auto& sym : wn.symbols) {
                            if (avro_symbol(rn, sym) < 0) {
                                return "the writer's symbol " + sym.str() + " of " + wn.name.str() + " is none of the reader's, which has no default";
                            }
                        }
                    }
                    // every pair below: a writer's union's branches, a record's fields the reader reads, an array's items...
                    size_t slots = 0;
                    if (wn.type == AvroType::union_) {
                        slots = wn.children.size();
                    } else if (rn.type == AvroType::union_ || wn.type == AvroType::array || wn.type == AvroType::map) {
                        slots = 1;
                    } else if (wn.type == AvroType::record) {
                        slots = wn.fields.size();
                    }
                    const bool record = wn.type == AvroType::record && rn.type == AvroType::record;
                    for (size_t i = 0; i < slots; ++i) {
                        if (record && plan.to(e, i) < 0) {
                            continue;   // a writer's field the reader has not: passed over
                        }
                        plan.next(e, i, none);
                    }
                }
            } catch (const Fail& f) {
                return f.why;
            }
            return {};
        }
    }
}

namespace sgcl::inline v1::encoding::detail {
    constinit TestCount avro_held_walks;

    namespace {
        using sgcl::detail::CallView;
        using sgcl::detail::MapperEntry;
        using sgcl::detail::MapperTable;
        using sgcl::detail::ValueKind;
        using sgcl::detail::ValueOps;

        // Whether an enumeration's type is unsigned: its set_int refuses -1
        // (core's table keeps no sign; DESIGN 1565, round 4)
        bool avro_enum_unsigned(const ValueOps* o) noexcept {
            alignas(uint64_t) unsigned char scratch[sizeof(uint64_t)] = {};
            return !o->set_int(scratch, -1);
        }

        bool is_datetime(const ValueOps* o) noexcept {
            return sgcl::detail::same_ops(o, sgcl::detail::value_ops<time::datetime>());
        }

        const MapperTable* entry_view(const MapperTable* t, const MapperEntry* f) noexcept {
            return t && f && (f->flags & sgcl::detail::Viewed) ? t->accessors[f->accessor - 1].view : nullptr;
        }

        // The value form in force over a value of type o (package 1565): the
        // entry's view, which an entry's view is of its values' type and
        // goes with the walk through its optionals, pointers and containers
        // down to them, else the call's view of its type; its getter
        // (writing) or its setter (reading), or nullptr. A record with named
        // entries in its view is written and read by them; inside a value
        // form's own value the walk is under no view of the entry, and the
        // call's view of the form's own type is set aside (the TypedEncoder's
        // and the others' FormScope), as json::stringify does
        const sgcl::detail::MapperAccessor* form_of(const MapperTable* view, CallView call, const ValueOps* o, bool reading) noexcept {
            const MapperTable* t = view && sgcl::detail::same_ops(view->record, o) ? view
                                 : call.table && sgcl::detail::same_ops(call.of, o) ? call.table : nullptr;
            if (!t || !t->value_form || (o->kind == ValueKind::record && t->count)) {
                return nullptr;
            }
            return (reading ? t->value_form->set != nullptr : t->value_form->get != nullptr) ? t->value_form : nullptr;
        }

        // Whether a view may give a value form here: an entry's view, or a
        // call's view with a value form (the walks' test before form_of,
        // one null test where no view is given)
        SGCL_INLINE_HOT bool may_form(const MapperTable* view, CallView call) noexcept {
            return view || (call.table && call.table->value_form);
        }

        // Inside a value form's own value: the call's view of the form's
        // type set aside (a form that gives its own type writes it by the
        // type's own form, never by the form again), given back at the end
        class FormScope {
        public:
            FormScope(CallView& call, const ValueOps* o) noexcept
            : _call(call), _was(call) {
                if (call.table && sgcl::detail::same_ops(call.of, o)) {
                    call.table = nullptr;
                }
            }

            ~FormScope() {
                _call = _was;
            }

            FormScope(const FormScope&) = delete;
            FormScope& operator=(const FormScope&) = delete;

        private:
            CallView& _call;
            CallView _was;
        };

        // The record levels whose field list (a type described object by
        // object) is a local of the record's frame: the walk's first ones,
        // which every value of a type of records nested in records has, so
        // that a record decoded or encoded a call costs no allocation (a
        // list of the walk's, R4: +3.3 % a record of four fields); two such
        // frames at most in a walk (a field_list is ~2.1 KB: one a level was
        // most of a level's stack, C1)
        constexpr uint32_t ShallowRecords = 2;

        // The typed walks' field lists below the shallow levels, one a depth,
        // made on the heap the first time a record of a type described object
        // by object is met there and kept for the records after it (a
        // record's table lives while its fields are walked, below it the next
        // depth's); none in a level's frame
        class ScratchLists {
        public:
            field_list* at(uint32_t depth) {
                size_t k = size_t(depth);
                if (_deeper.size() <= k) {
                    _deeper.resize(k + 1);
                }
                if (!_deeper[k]) {
                    _deeper[k].reset(new field_list);
                }
                return _deeper[k].get();
            }

        private:
            std::vector<std::unique_ptr<field_list>> _deeper;
        };

        // The table of a record: the entry's view, the call's view of its
        // type, its default view (a type described object by object fills
        // `list`, which the caller gives)
        SGCL_INLINE_HOT const MapperTable* table_for(const void* p, const ValueOps* o, const MapperTable* view, CallView call, field_list* list) {
            if (view && sgcl::detail::same_ops(view->record, o)) {
                return view;
            }
            if (call.table && sgcl::detail::same_ops(call.of, o)) {
                return call.table;
            }
            return o->default_view ? o->default_view(const_cast<void*>(p), o->per_object ? list : nullptr) : nullptr;
        }

        // Whether table_for fills a list for the record (none taken otherwise: a deep level's is made on the heap)
        SGCL_INLINE_HOT bool fills_list(const ValueOps* o, const MapperTable* view, CallView call) noexcept {
            return o->default_view && o->per_object && !(view && sgcl::detail::same_ops(view->record, o)) && !(call.table && sgcl::detail::same_ops(call.of, o));
        }

        // ---- decimals: two's complement, big-endian, unscaled (spec, "Decimal")

        constexpr size_t MaxDecimalBytes = 1024;

        // The digits of a decimal's text, its scale's zeros counted: the
        // scale is the schema's (any up to 2^31 - 1), so the zeros it adds
        // are bounded here, not by the datum's bytes
        constexpr size_t MaxDecimalDigits = MaxDecimalBytes * 3;

        std::string decimal_text(std::string_view b, int32_t scale) {
            bool negative = !b.empty() && (uint8_t(b[0]) & 0x80);
            std::vector<uint8_t> mag(b.begin(), b.end());
            if (negative) {
                // the magnitude: the bits turned and one added
                for (auto& x : mag) x = uint8_t(~x);
                for (size_t i = mag.size(); i-- > 0;) {
                    if (++mag[i] != 0) break;
                }
            }
            // to base 10^9 by repeated multiply-add (the length bounded by MaxDecimalBytes)
            std::vector<uint32_t> limbs;
            for (uint8_t x : mag) {
                uint64_t carry = x;
                for (auto& l : limbs) {
                    uint64_t v = uint64_t(l) * 256 + carry;
                    l = uint32_t(v % 1000000000);
                    carry = v / 1000000000;
                }
                while (carry) {
                    limbs.push_back(uint32_t(carry % 1000000000));
                    carry /= 1000000000;
                }
            }
            std::string digits = limbs.empty() ? "0" : std::to_string(limbs.back());
            for (size_t i = limbs.size() > 0 ? limbs.size() - 1 : 0; i-- > 0;) {
                std::string part = std::to_string(limbs[i]);
                digits += std::string(9 - part.size(), '0') + part;
            }
            if (scale > 0) {
                if (digits.size() <= size_t(scale)) {
                    digits = std::string(size_t(scale) - digits.size() + 1, '0') + digits;
                }
                digits.insert(digits.size() - size_t(scale), 1, '.');
            }
            bool zero = digits.find_first_not_of("0.") == std::string::npos;
            return (negative && !zero ? "-" : "") + digits;
        }

        // A decimal's text at the scale as its unscaled bytes; false for no
        // number, more fractional digits than the scale, or past `size` bytes
        bool decimal_bytes(std::string_view t, int32_t scale, size_t size, std::string& out) {
            bool negative = false;
            if (!t.empty() && (t[0] == '-' || t[0] == '+')) {
                negative = t[0] == '-';
                t.remove_prefix(1);
            }
            std::string digits;
            int64_t fraction = -1;
            for (char c : t) {
                if (c == '.' && fraction < 0) {
                    fraction = 0;
                } else if (c >= '0' && c <= '9') {
                    digits += c;
                    if (fraction >= 0) ++fraction;
                } else {
                    return false;
                }
            }
            if (digits.empty() || digits.size() > MaxDecimalDigits) {
                return false;
            }
            int64_t f = fraction < 0 ? 0 : fraction;
            if (f > scale) {
                // only zeros may go
                size_t drop = size_t(f - scale);
                for (size_t i = digits.size() - drop; i < digits.size(); ++i) {
                    if (digits[i] != '0') return false;
                }
                digits.resize(digits.size() - drop);
            } else {
                if (uint64_t(scale - f) > MaxDecimalDigits - digits.size()) {
                    return false;   // past MaxDecimalDigits: no 2^31 zeros made and multiplied
                }
                digits.append(size_t(scale - f), '0');
            }
            // decimal digits to bytes, most significant first
            std::vector<uint8_t> bytes;   // little-endian while made
            for (char c : digits) {
                uint32_t carry = uint32_t(c - '0');
                for (auto& x : bytes) {
                    uint32_t v = uint32_t(x) * 10 + carry;
                    x = uint8_t(v);
                    carry = v >> 8;
                }
                while (carry) {
                    bytes.push_back(uint8_t(carry));
                    carry >>= 8;
                }
            }
            bytes.push_back(0);   // room for the sign bit
            if (negative) {
                for (auto& x : bytes) x = uint8_t(~x);
                for (auto& x : bytes) {
                    if (++x != 0) break;
                }
            }
            // the shortest form: a leading byte that only repeats the sign dropped
            while (bytes.size() > 1) {
                uint8_t top = bytes.back(), next = bytes[bytes.size() - 2];
                if ((top == 0 && !(next & 0x80)) || (top == 0xFF && (next & 0x80))) {
                    bytes.pop_back();
                } else {
                    break;
                }
            }
            if (size) {
                if (bytes.size() > size) return false;
                uint8_t fill = negative ? 0xFF : 0;
                while (bytes.size() < size) bytes.push_back(fill);
            }
            out.assign(bytes.rbegin(), bytes.rend());
            return true;
        }

        // ---- a value of a type to the binary encoding

        [[noreturn]] void wrong(const std::string& path, const std::string& why) {
            throw std::invalid_argument("avro::encode: " + (path.empty() ? std::string("/") : path) + ": " + why);
        }

        // A value's place in the typed walk: a link a level on the C++ stack
        // (a field's name or a map's key, else an element's index), the path
        // made of them only when a mismatch is reported (no copy a value)
        struct PathLink {
            const PathLink* up = nullptr;
            std::string_view name;
            size_t index = 0;
            bool named = false;
        };

        std::string path_text(const PathLink* at) {
            std::vector<const PathLink*> links;
            for (; at; at = at->up) {
                links.push_back(at);
            }
            std::string p;
            for (size_t k = links.size(); k-- > 0;) {
                p += '/';
                if (links[k]->named) {
                    p += links[k]->name;
                } else {
                    p += std::to_string(links[k]->index);
                }
            }
            return p;
        }

        [[noreturn]] void wrong(const PathLink* path, const std::string& why) {
            wrong(path_text(path), why);
        }

        // The same for a literal, and for "<expected> expected, <found>
        // found": the text made here, out of line, so that the caller's frame
        // holds no string (fail's forms above)
        [[noreturn]] SGCL_NOINLINE void wrong(const PathLink* path, const char* why) {
            wrong(path_text(path), std::string(why));
        }

        [[noreturn]] SGCL_NOINLINE void wrong(const PathLink* path, const char* why, const char* name) {
            wrong(path_text(path), std::string(why) + name);
        }

        [[noreturn]] SGCL_NOINLINE void wrong_kind(const PathLink* path, const char* expected, const char* found) {
            wrong(path_text(path), std::string(expected) + " expected, " + found + " found");
        }

        // Whether a value of these operations is written as a branch of this kind (a union's choice)
        bool fits(const ValueOps* o, const AvroNode& n) noexcept {
            if (is_datetime(o)) {
                return n.type == AvroType::long_ || (n.type == AvroType::int_ && n.logical == AvroLogical::date);
            }
            switch (o->kind) {
                case ValueKind::boolean: return n.type == AvroType::boolean;
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer: return n.type == AvroType::int_ || n.type == AvroType::long_ || n.type == AvroType::float_ || n.type == AvroType::double_;
                case ValueKind::floating: return n.type == AvroType::float_ || n.type == AvroType::double_;
                case ValueKind::enumeration: return n.type == AvroType::enum_ || n.type == AvroType::int_ || n.type == AvroType::long_ || n.type == AvroType::string;
                case ValueKind::string:
                case ValueKind::text: return n.type == AvroType::string || n.type == AvroType::enum_ || (n.logical == AvroLogical::decimal);
                case ValueKind::sequence:
                case ValueKind::set:
                case ValueKind::fixed: return o->bytes ? (n.type == AvroType::bytes || n.type == AvroType::fixed) : n.type == AvroType::array;
                case ValueKind::map: return n.type == AvroType::map;
                case ValueKind::record: return n.type == AvroType::record;
                default: return false;
            }
        }

        // The first branch of a union a value of these operations is written
        // as: past AvroScan branches each type's first branch weighed (the
        // branches of one type all fit or not, but for a fixed's decimal)
        int64_t fitting_branch(const Schema& s, const ValueOps* o, const AvroNode& u) noexcept {
            if (!u.branches) {
                for (size_t i = 0; i < u.children.size(); ++i) {
                    if (fits(o, s.nodes[u.children[i]])) {
                        return int64_t(i);
                    }
                }
                return -1;
            }
            uint32_t best = UINT32_MAX;
            auto weigh = [&](uint32_t i) {
                if (i < best && fits(o, s.nodes[u.children[i]])) {
                    best = i;
                }
            };
            for (uint32_t i : u.branches->first) {
                if (i != UINT32_MAX) {
                    weigh(i);
                }
            }
            if (u.branches->first_decimal_fixed != UINT32_MAX) {
                weigh(u.branches->first_decimal_fixed);
            }
            return best == UINT32_MAX ? -1 : int64_t(best);
        }

        // The typed walk's nesting, both ways (encoding: the program's value,
        // a cycle of pointers ends here; decoding: the data's, avro_options::
        // max_depth held to it): within a 128 KB stack with room in an
        // optimized build, as a level costs under 0.5 KB of it there (the
        // file's top); StackNet below holds where a level costs more
        constexpr uint32_t MaxTypedDepth = 128;

        // The net under the typed walks' recursion (RULES 5, "Small stack";
        // src/core/detail/stack_guard.h): the walk follows a type's
        // operations, which cannot be made iterative, and a level's frame
        // differs between builds, a record>array node taking 0.43 KB of stack
        // decoding and 0.42 KB encoding in an optimized build, 1.14 and 1.31 KB
        // with nothing optimized or inlined (2.24 and 5.26 KB before DESIGN
        // 933), several times that under a sanitizer, so 128 levels that fit
        // 128 KB in one build overflow 512 KB in another. From
        // NetDepth levels down, each container (an array, a map, a record
        // past the shallow ones: every level the recursion passes) asks
        // whether the stack left below its frame is under stack_guard's
        // reserve (32 KB optimized, 64 KB with assertions, 256 KB under a
        // sanitizer), and the walk ends with its depth error instead of going
        // deeper. The thread's bounds are read once a walk, by the first level
        // that asks; a walk that never goes NetDepth deep (a record of a
        // container file, any datum of a schema without recursion that deep)
        // asks nothing and pays a compare a container.
        constexpr uint32_t NetDepth = 8;

        class StackNet {
        public:
            static constexpr const char* Why = "values nested past what the thread's stack holds";

            // Whether the walk stops at a container `depth` levels down: the
            // container's frame against the floor, read by the first ask
            SGCL_INLINE_HOT bool low(uint32_t depth) noexcept {
                if (depth < NetDepth) [[likely]] {
                    return false;
                }
                if (_floor == 0) [[unlikely]] {
                    _read_floor();
                }
                return sgcl::detail::stack_here() < _floor;
            }

        private:
            SGCL_NOINLINE void _read_floor() noexcept {
                const uintptr_t here = sgcl::detail::stack_here();
                const size_t left = sgcl::detail::stack_left();
                // 1: the bounds unknown (another stack than the thread's own), never low
                _floor = left == SIZE_MAX ? 1 : here - left + sgcl::detail::StackReserve;
            }

            uintptr_t _floor = 0;   // the lowest frame a level may have; 0 before the first ask
        };

        // ---- the places a typed walk stands in across the program's code

        // A place the walk stands in that the program's code (a getter, a
        // setter, a to_text, a describe run object by object, a map key's
        // to_text) may take away while the walk is inside it (DESIGN 1514):
        // a vector's, a deque's or another sequence's element by its index,
        // an optional's value, or a held object a pointer leads to (the
        // places below it depend on nothing above). A step a level, on the
        // stack, linked both ways; kept from before the program's code may
        // run, checked after it ran
        enum class Step : uint8_t { element, value, held, entry };

        struct OpenStep {
            OpenStep* up = nullptr;
            OpenStep* down = nullptr;
            const void* holder = nullptr;     // the container's or the optional's place
            const ValueOps* ops = nullptr;
            const void* noted = nullptr;      // the open element's place, the optional's value's; entry: the held map entry's node (DESIGN 1558)
            size_t count = 0;                 // the container's count when its elements began
            size_t index = 0;
            Step kind = Step::element;
        };

        // A walk's steps and the count of the program's code it ran: raised
        // before each call of it, so that a level whose mark it passed
        // checks its places before it reads them again
        struct OpenSteps {
            OpenStep* open = nullptr;   // the innermost
            uint64_t code = 0;

            // Whether the places are where they were: every step from the
            // innermost held object (or the walk's start) in, outermost
            // first, each read only once those above it held
            SGCL_NOINLINE bool stays() const {
                OpenStep* s = open;
                if (!s) {
                    return true;
                }
                while (s->kind != Step::held && s->up) {
                    s = s->up;
                }
                if (s->kind == Step::held) {
                    s = s->down;
                }
                for (; s; s = s->down) {
                    if (s->kind == Step::entry) {
                        // a held map's entry: its node held by the walk, the
                        // entry there while the map still links it
                        if (!s->ops->held_in(s->holder, s->noted)) {
                            return false;
                        }
                    } else if (s->kind == Step::element) {
                        if (s->ops->count(s->holder) != s->count) {
                            return false;
                        }
                        const ValueOps* eo = nullptr;
                        if (s->ops->element_of(s->holder, s->index, &eo) != s->noted) {
                            return false;
                        }
                    } else if (!s->ops->has_value(s->holder) || s->ops->value(s->holder) != s->noted) {
                        return false;
                    }
                }
                return true;
            }

            // Whether no step lies between the innermost held object (or the
            // walk's start) and the place being filled: that place is then a
            // member, at any depth of records, of the walk's value, of a held
            // object, or of a value core made apart (a container's element, a
            // map's value, a setter's value), which the program's code can
            // neither empty nor move (DESIGN 1515, round 4)
            SGCL_INLINE_HOT bool none_open() const noexcept {
                return !open || open->kind == Step::held;
            }
        };

        // A step pushed for its scope and popped at its end (an exception
        // ends the walk: nothing reads its steps after)
        class Opened {
        public:
            Opened(OpenSteps& w, OpenStep& s) noexcept
            : _w(w), _s(s) {
                s.up = w.open;
                s.down = nullptr;
                if (w.open) {
                    w.open->down = &s;
                }
                w.open = &s;
            }
            Opened(const Opened&) = delete;
            Opened& operator=(const Opened&) = delete;
            ~Opened() {
                _w.open = _s.up;
                if (_w.open) {
                    _w.open->down = nullptr;
                }
            }

        private:
            OpenSteps& _w;
            OpenStep& _s;
        };

        // Whether a value of the kind is read or set once, no place of it
        // kept after the program's code that reads it (a to_text, a
        // from_text) ran
        bool leaf_kind(const ValueOps* o) noexcept {
            switch (o->kind) {
                case ValueKind::boolean:
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer:
                case ValueKind::floating:
                case ValueKind::string:
                case ValueKind::text:
                case ValueKind::enumeration:
                case ValueKind::json:
                case ValueKind::custom_json:
                    return true;
                case ValueKind::record:
                    return is_datetime(o);
                default:
                    return false;
            }
        }

        // Whether a container's own operations (its count, its iteration,
        // its element by index) are the library's or std's code, not the
        // program's: a type of namespace sgcl or std, told by its type's
        // name, which the operations carry (a program's own container's
        // begin(), size() and iterator are the program's code, DESIGN 1502
        // point 6). The Itanium ABI's names (N4sgcl..., NSt..., St...),
        // and the names MSVC gives ("class sgcl::...", "struct std::...")
        SGCL_NOINLINE bool own_code_msvc(const char* n) noexcept {
            std::string_view v(n);
            if (v.starts_with("class ")) {
                v.remove_prefix(6);
            } else if (v.starts_with("struct ")) {
                v.remove_prefix(7);
            } else {
                return false;
            }
            return v.starts_with("sgcl::") || v.starts_with("std::");
        }

        // A few characters compared a container, inline (a call of strncmp
        // measured some 7 ns a record of two containers)
        SGCL_INLINE_HOT bool own_code(const ValueOps* o) noexcept {
            if (!o->type_id) [[unlikely]] {
                return false;
            }
            const char* n = o->type_id->name();
            if (n[0] == 'N') {
                return (n[1] == 'S' && n[2] == 't') || (n[1] == '4' && n[2] == 's' && n[3] == 'g' && n[4] == 'c' && n[5] == 'l');
            }
            if (n[0] == 'S') {
                return n[1] == 't';
            }
            return own_code_msvc(n);
        }

        // Whether a map key's text is the library's: a string or a number
        // or a bool's, read and made by core; any other key's text is its
        // type's to_text and from_text, the program's code, which core
        // calls by their presence whatever the kind (a type with to_json
        // beside them is custom_json)
        bool library_key(const ValueOps* k) noexcept {
            return k->kind == ValueKind::string || k->kind == ValueKind::signed_integer || k->kind == ValueKind::unsigned_integer ||
                   k->kind == ValueKind::boolean;
        }

        // Whether writing a value of the kind runs no code of the program at
        // all (a number, a bool, a string, an enum, a json, a datetime,
        // the library's or std's bytes): a sequence of such elements is
        // walked as before, by its iteration, with no step (nothing can
        // move it while it is written)
        bool quiet(const ValueOps* o) noexcept {
            switch (o->kind) {
                case ValueKind::boolean:
                case ValueKind::signed_integer:
                case ValueKind::unsigned_integer:
                case ValueKind::floating:
                case ValueKind::string:
                case ValueKind::enumeration:
                case ValueKind::json:
                    return true;
                case ValueKind::record:
                    return is_datetime(o);
                case ValueKind::sequence:
                case ValueKind::fixed:
                    return o->bytes && own_code(o);
                default:
                    return false;
            }
        }

        // Whether writing an element of type t may run the program's code
        // anywhere in what it reaches (package 1576, round 0c): what json's,
        // cbor's, xml's and protobuf's writers ask by value_runs_code, under
        // avro's views. The call's view stands over its type wherever it is
        // met (table_for, form_of), as a ViewSet's call view does; an entry's
        // view stands over the first value of its type through optionals,
        // pointers and containers and no further (inside it each entry has
        // its own view, entry_view), so its table is read here, its entries'
        // types under the call's view alone. A view over a type that is not a
        // record, a value form, representations, a getter or an entry's view
        // inside it: true. Read once a container, from the types and the
        // views alone (a record's default table asked as the writer asks it)
        SGCL_NOINLINE bool element_runs_code(const ValueOps* t, const MapperTable* view, CallView call) {   // out of line: its view set lies in no walk's frame
            sgcl::detail::ViewSet views;
            views.use(call);
            if (!view) [[likely]] {
                return sgcl::detail::value_runs_code(t, views);
            }
            const ValueOps* leaf = t;
            for (int level = 0; !sgcl::detail::same_ops(view->record, leaf); ++level) {
                if (level == 8 || leaf->read_calls_program) {
                    return true;   // nested past the walk's look, or a program's container on the way
                }
                switch (leaf->kind) {
                    case ValueKind::optional:
                    case ValueKind::pointer:
                    case ValueKind::sequence:
                    case ValueKind::set:
                    case ValueKind::fixed:
                    case ValueKind::map:
                        leaf = leaf->inner();
                        continue;
                    default:
                        return sgcl::detail::value_runs_code(t, views);   // the entry's view meets no value here
                }
            }
            for (const ValueOps* w = t; w != leaf; w = w->inner()) {
                if (w->read_calls_program) {
                    return true;
                }
            }
            if (leaf->kind != ValueKind::record || view->value_form || view->representations) {
                return true;
            }
            for (const MapperEntry& e : *view) {
                if (e.flags & sgcl::detail::NoGet) {
                    continue;
                }
                if ((e.flags & (sgcl::detail::GetsThrough | sgcl::detail::Viewed)) || sgcl::detail::value_runs_code(e.ops, views)) {
                    return true;
                }
            }
            return false;
        }

        // Whether a container's elements are written by the held walk
        // (TypedEncoder::_held_items): a list's or a set's of the library's
        // node containers whose elements may run the program's code (a
        // getter at the container, code_at, or anywhere inside its elements
        // by the types and the views). Out of line, so that the decision
        // takes no room of the array's frame (the depth on a small stack,
        // DESIGN 1502)
        SGCL_NOINLINE bool items_held(const ValueOps* o, const MapperTable* view, const CallView& call, bool code_at) {
            return elements_held(o) && (code_at || (!quiet(o->inner()) && element_runs_code(o->inner(), view, call)));
        }

        // Whether an optional's or a pointer's innermost value is such a leaf
        bool leaf_inside(const ValueOps* o) noexcept {
            do {
                o = o->inner();
            } while (o->kind == ValueKind::optional || o->kind == ValueKind::pointer);
            return leaf_kind(o);
        }

        // The state of a held walk of a list's or a set's elements
        // (TypedEncoder::_held_items), a level of the encoder's own stack:
        // plain, no tracked word and no view; its step stays where it is
        // while the walks below push and pop above it (FrameStack). The open
        // element's link of the path, which names a view, stays on the
        // walk's frame, as it lay on the iteration's
        struct HeldItems {
            const ValueOps* ops;
            const ValueOps* inner;   // the elements', read once a walk
            const MapperTable* view;
            const PathLink* path;
            uint32_t items;
            uint32_t depth;
            uint64_t seen;        // the program's code counted when the places above were last found good
            size_t written;
            size_t at;            // where the count was written, and the count
            size_t count;
            OpenStep step;        // the open element's step
        };

        // A level of held items for one walk, popped on every way out
        class HeldLevel {
        public:
            explicit HeldLevel(sgcl::detail::FrameStack<HeldItems, 2>& levels) : _levels(levels), items(levels.push()) {}
            HeldLevel(const HeldLevel&) = delete;
            HeldLevel& operator=(const HeldLevel&) = delete;
            ~HeldLevel() {
                _levels.pop();
            }

        private:
            sgcl::detail::FrameStack<HeldItems, 2>& _levels;

        public:
            HeldItems& items;
        };

        class TypedEncoder {
        public:
            TypedEncoder(const Schema& s, CallView call) noexcept
            : _s(s), _call(call), _call_form(call.table && call.table->value_form) {
            }

            std::string out;

            // A value where a view may stand over it: through the value form
            // in force (_formed), else as value() writes it. The walks call it
            // where an entry's view or the call's value form may reach the
            // value (a record's fields, a viewed container's elements and
            // values, the root); a container under neither calls value()
            // itself, with no test an element. forms: the call's view has a
            // value form (_call_form, read once a record by its caller)
            SGCL_INLINE_HOT void viewed(const void* p, const ValueOps* o, const MapperTable* t, const MapperEntry* f, const MapperTable* view, uint32_t node,
                                        const PathLink* path, uint32_t depth, bool forms) {
                if ((forms || (view && view->value_form)) && _formed(p, o, view, node, path, depth)) [[unlikely]] {
                    return;
                }
                value(p, o, t, f, view, node, path, depth);
            }

            void value(const void* p, const ValueOps* o, const MapperTable* t, const MapperEntry* f, const MapperTable* view, uint32_t node, const PathLink* path,
                       uint32_t depth) {
                if (depth > MaxTypedDepth) {
                    static_assert(MaxTypedDepth == 128, "the message names the limit");
                    wrong(path, "values nested past 128 levels (a cycle of pointers?)");
                }
                const AvroNode* n = &_s.nodes[node];
                if (n->type == AvroType::union_) {
                    // the branch from the value's levels, read and nothing
                    // opened: an optional or a pointer to a value that holds
                    // others is opened below, where its step is kept
                    const void* q = p;
                    const ValueOps* qo = o;
                    while (qo->kind == ValueKind::optional || qo->kind == ValueKind::pointer) {
                        if (!qo->has_value(q)) {
                            int64_t i = typed_branch(_s, *n, AvroType::null);
                            if (i < 0) wrong(path, "an empty value where the union has no null");
                            put_long(out, i);
                            return;
                        }
                        q = qo->value(q);
                        qo = qo->inner();
                    }
                    int64_t chosen = fitting_branch(_s, qo, *n);
                    if (chosen < 0) {
                        wrong(path, "no branch of the union holds ", qo->name);
                    }
                    put_long(out, chosen);
                    node = n->children[size_t(chosen)];
                    n = &_s.nodes[node];
                    if (leaf_kind(qo)) [[likely]] {
                        p = q;
                        o = qo;
                    }
                }
                _value_in(p, o, t, f, view, n, path, depth);
            }

        private:
            // A value under a value form in force (form_of), through its
            // optionals and pointers (an empty one: false, the null written as
            // ever): the form's getter's value written by the schema's node,
            // a union's branch chosen by that value's type, as a level of its
            // own; false where no form is in force. The getter is the
            // program's code, counted (the places above found good by the
            // callers after it); a pointer's object held while it runs
            SGCL_NOINLINE bool _formed(const void* p, const ValueOps* o, const MapperTable* view, uint32_t node, const PathLink* path, uint32_t depth) {
                if (depth > MaxTypedDepth) {
                    wrong(path, "values nested past 128 levels (a cycle of pointers?)");
                }
                tracked_ptr<const void> hold;
                while (o->kind == ValueKind::optional || o->kind == ValueKind::pointer) {
                    if (!o->has_value(p)) {
                        return false;
                    }
                    if (o->kind == ValueKind::pointer) {
                        hold = o->pointer_of(p);
                    }
                    p = o->value(p);
                    o = o->inner();
                }
                const sgcl::detail::MapperAccessor* a = form_of(view, _call, o, false);
                if (!a) {
                    return false;
                }
                if (!a->get_place) {
                    ++_steps.code;   // the getter, the program's code
                }
                FormScope plain(_call, o);
                const AvroNode* n = &_s.nodes[node];
                // a scalar of a scalar's node, where no call's form may stand
                // over it, written as value() would reach it, at once
                const bool scalar = !_call_form && n->type != AvroType::union_ && n->type != AvroType::array && n->type != AvroType::map &&
                                    n->type != AvroType::record;
                sgcl::detail::emit_value_form(*a, p, [&](const void* v, const ValueOps* vo) {
                    if (scalar && vo->kind != ValueKind::json && vo->kind != ValueKind::custom_json && leaf_kind(vo)) [[likely]] {
                        _scalar(v, vo, nullptr, nullptr, nullptr, n, path);
                        return true;
                    }
// a value form's value, a level of its own: MaxTypedDepth (128) levels refused at value()'s entry whatever the value, StackNet under them
                    viewed(v, vo, nullptr, nullptr, nullptr, node, path, depth + 1, _call_form);
                    return true;
                });
                return true;
            }

            // A place found moved or erased: std::logic_error, the walk
            // reading nothing of it again (DESIGN 1514)
            SGCL_INLINE_HOT void _stays(const PathLink* path) {
                if (!_steps.stays()) [[unlikely]] {
                    _gone(path);
                }
            }

            [[noreturn]] SGCL_NOINLINE void _gone(const PathLink* path) {
                throw std::logic_error("avro::encode: " + (path ? path_text(path) : std::string("/")) +
                                       ": a container or an optional the walk is inside was changed by the program's code while it was written");
            }

            // An optional or a pointer to a value that holds others: an
            // optional's value kept as a step, a pointer's object held for
            // as long as its value is written (a tracked word on this frame).
            // One dispatch below, its scalars out of this frame (a level of
            // a list through pointers is this frame and value()'s)
            SGCL_NOINLINE void _opened(const void* p, const ValueOps* o, const MapperTable* t, const MapperEntry* f, const MapperTable* view, const AvroNode* n,
                                       const PathLink* path, uint32_t depth) {
                if (!o->has_value(p)) {
                    if (n->type == AvroType::null) {
                        return;
                    }
                    wrong(path, "an empty value where the schema has no null");
                }
                const bool pointer = o->kind == ValueKind::pointer;
                const tracked_ptr<const void> hold = pointer ? o->pointer_of(p) : tracked_ptr<const void>();
                OpenStep s;
                if (pointer) {
                    s.kind = Step::held;
                    s.noted = hold.get();
                } else {
                    s.kind = Step::value;
                    s.holder = p;
                    s.ops = o;
                    s.noted = o->value(p);
                }
                Opened in(_steps, s);
// rules-lint: ok the optional and pointer levels of one value in a row, bounded by its C++ type's nesting of optionals and pointers; every level of data goes through value(), MaxTypedDepth (128) refused at its entry, StackNet under it
                _value_in<false>(s.noted, o->inner(), t, f, view, n, path, depth);
            }

            SGCL_NOINLINE void _scalar_apart(const void* p, const ValueOps* o, const MapperTable* t, const MapperEntry* f, const MapperTable* view, const AvroNode* n,
                                             const PathLink* path) {
                _scalar(p, o, t, f, view, n, path);
            }

            // A value of a node that is no union (its branch chosen); its
            // scalars inline, or out of the frame (Inline false: _opened's)
            template<bool Inline = true>
            SGCL_INLINE_HOT void _value_in(const void* p, const ValueOps* o, const MapperTable* t, const MapperEntry* f, const MapperTable* view, const AvroNode* n,
                                           const PathLink* path, uint32_t depth) {
                if ((o->kind == ValueKind::optional || o->kind == ValueKind::pointer) && !leaf_inside(o)) [[unlikely]] {
// rules-lint: ok the optional and pointer levels of one value in a row, bounded by its C++ type's nesting of optionals and pointers; every level of data goes through value(), MaxTypedDepth (128) refused at its entry, StackNet under it
                    _opened(p, o, t, f, view, n, path, depth);
                    return;
                }
                while (o->kind == ValueKind::optional || o->kind == ValueKind::pointer) {
                    if (!o->has_value(p)) {
                        if (n->type == AvroType::null) {
                            return;
                        }
                        wrong(path, "an empty value where the schema has no null");
                    }
                    p = o->value(p);
                    o = o->inner();
                }
                if (o->kind == ValueKind::json) {
                    _json(p, uint32_t(n - &_s.nodes[0]), path);   // a json: the value of the JSON encoding
                    return;
                }
                // a level's frame holds the dispatch alone: the scalars are
                // _scalar's (inline where the build inlines, a frame of their
                // own, not on the recursion, where it does not), the
                // containers out of line, so that their locals are not in
                // every level's frame (as the decoder's)
                if (!is_datetime(o)) {
                    switch (n->type) {
// MaxTypedDepth (128) levels, refused at value()'s entry whatever the value; 128 levels take at most 62.4 KB of a 128 KB stack (AvroKeptPlaces.TheWalksStackAtTheirLimit), StackNet under them
                        case AvroType::array:
                            if (view || _call_form) [[unlikely]] {
                                _array<true>(p, o, view, n, path, depth);
                            } else {
                                _array<false>(p, o, nullptr, n, path, depth);
                            }
                            return;
                        case AvroType::map:
                            if (view || _call_form) [[unlikely]] {
                                _map<true>(p, o, view, n, path, depth);
                            } else {
                                _map<false>(p, o, nullptr, n, path, depth);
                            }
                            return;
                        case AvroType::record:
                            if (depth < ShallowRecords) {
                                _record(p, o, view, n, path, depth);
                            } else {
                                _record_deep(p, o, view, n, path, depth);
                            }
                            return;
                        case AvroType::union_:
                            wrong(path, "a union inside a union");
                        default:
                            break;
                    }
                }
                if constexpr (Inline) {
                    _scalar(p, o, t, f, view, n, path);
                } else {
                    _scalar_apart(p, o, t, f, view, n, path);
                }
            }

            SGCL_NOINLINE void _json(const void* p, uint32_t node, const PathLink* path) {
                try {
                    from_json(_s, node, *static_cast<const json*>(p), out);
                } catch (const Mismatch& m) {
                    wrong(path_text(path) + (m.path == "/" ? std::string() : m.path), m.why);
                }
            }

            // A value of a type that holds no other (a datetime, a number, a
            // text, bytes)
            SGCL_INLINE_HOT void _scalar(const void* p, const ValueOps* o, const MapperTable* t, const MapperEntry* f, const MapperTable* view, const AvroNode* n,
                                         const PathLink* path) {
                if (is_datetime(o)) {
                    const auto& d = *static_cast<const time::datetime*>(p);
                    switch (n->logical) {
                        case AvroLogical::timestamp_millis: case AvroLogical::local_timestamp_millis: put_long(out, d.unix_milli()); return;
                        case AvroLogical::timestamp_nanos: case AvroLogical::local_timestamp_nanos: put_long(out, d.unix_nano()); return;
                        case AvroLogical::date: put_long(out, sgcl::time::detail::floor_div(d.unix_seconds(), 86400)); return;
                        default:
                            if (n->type == AvroType::long_) {
                                put_long(out, d.unix_micro());   // timestamp-micros, and a plain long
                                return;
                            }
                            wrong(path, "a datetime where the schema has no long (or date)");
                    }
                }
                switch (n->type) {
                    case AvroType::null: wrong(path, "a value where the schema has null");
                    case AvroType::boolean:
                        if (o->kind != ValueKind::boolean) wrong_kind(path, "a boolean", o->name);
                        out += char(o->get_bool(p) ? 1 : 0);
                        return;
                    case AvroType::int_:
                    case AvroType::long_: {
                        int64_t v;
                        if (o->kind == ValueKind::signed_integer || o->kind == ValueKind::enumeration) {
                            v = o->get_int(p);
                            // an unsigned 64-bit enum's value of 2^63 or more,
                            // which get_int gives negative: no long holds it
                            // (a narrower unsigned type's is never negative;
                            // DESIGN 1565, round 4)
                            if (v < 0 && o->size == 8 && o->kind == ValueKind::enumeration && avro_enum_unsigned(o)) [[unlikely]] {
                                wrong(path, "an unsigned value past a long's range");
                            }
                        } else if (o->kind == ValueKind::unsigned_integer) {
                            uint64_t u = o->get_uint(p);
                            if (u > uint64_t(INT64_MAX)) wrong(path, "an unsigned value past a long's range");
                            v = int64_t(u);
                        } else {
                            wrong_kind(path, "an integer", o->name);
                        }
                        if (n->type == AvroType::int_ && (v < INT32_MIN || v > INT32_MAX)) wrong(path, "a value past an int's range");
                        put_long(out, v);
                        return;
                    }
                    case AvroType::float_:
                    case AvroType::double_: {
                        double d;
                        if (o->kind == ValueKind::floating) d = o->get_double(p);
                        else if (o->kind == ValueKind::signed_integer) d = double(o->get_int(p));
                        else if (o->kind == ValueKind::unsigned_integer) d = double(o->get_uint(p));
                        else wrong_kind(path, "a number", o->name);
                        if (n->type == AvroType::float_) put_float(out, float(d)); else put_double(out, d);
                        return;
                    }
                    case AvroType::string:
                    case AvroType::enum_: {
                        std::string text;
                        if (o->kind == ValueKind::string) {
                            text = std::string(o->get_text(p).as_string_view());
                        } else {
                            if (o->kind == ValueKind::text) {
                                ++_steps.code;   // its to_text, the program's code: the place read no more after it
                            }
                            if ((o->kind != ValueKind::text && o->kind != ValueKind::enumeration) ||
                                sgcl::detail::value_text(p, o, t, f, text, false, view) != sgcl::detail::TextDone) {
                                wrong_kind(path, "a text", o->name);
                            }
                        }
                        if (n->type == AvroType::string) {
                            put_bytes(out, text);
                            return;
                        }
                        int64_t k = avro_symbol(*n, text);
                        if (k < 0 && o->kind == ValueKind::enumeration) {
                            int64_t i = o->get_int(p);   // an enum with no names: its number is the index
                            if (i >= 0 && uint64_t(i) < n->symbols.size()) {
                                put_long(out, i);
                                return;
                            }
                        }
                        if (k < 0) wrong(path, "\"" + text.substr(0, 64) + "\" is none of the enum's symbols");
                        put_long(out, k);
                        return;
                    }
                    case AvroType::bytes:
                    case AvroType::fixed: {
                        std::string raw;
                        if (n->logical == AvroLogical::decimal && !o->bytes) {
                            std::string text;
                            ++_steps.code;   // a text type's to_text, a record's value form or conversion: the program's code, read once
                            if (sgcl::detail::value_text(p, o, t, f, text, false, view) != sgcl::detail::TextDone ||
                                !decimal_bytes(text, n->scale, n->type == AvroType::fixed ? n->size : 0, raw)) {
                                wrong(path, "a decimal of the schema's scale (and size) expected");
                            }
                        } else if (o->bytes && !own_code(o)) [[unlikely]] {
                            _foreign_bytes(p, o, raw, path);   // a program's own byte sequence: its code
                        } else if (o->bytes && o->byte_data) {
                            raw.assign(reinterpret_cast<const char*>(o->byte_data(p)), o->count(p));   // the library's or std's block: no code of the program (DESIGN 1564)
                        } else if (o->bytes) {
                            struct Ctx {
                                std::string* raw;
                            } ctx{&raw};
                            o->for_each(p, &ctx, [](void* c, const void* e) -> bool {
                                static_cast<Ctx*>(c)->raw->push_back(char(*static_cast<const std::byte*>(e)));
                                return true;
                            });
                        } else if (o->kind == ValueKind::string) {
                            raw = std::string(o->get_text(p).as_string_view());
                        } else {
                            wrong_kind(path, "bytes", o->name);
                        }
                        if (n->type == AvroType::fixed) {
                            if (raw.size() != n->size) wrong(path, "a fixed of " + std::to_string(n->size) + " bytes, " + std::to_string(raw.size()) + " given");
                            out += raw;
                        } else {
                            put_bytes(out, raw);
                        }
                        return;
                    }
                    default:
                        return;
                }
            }

            // A container's elements: Viewed where an entry's view or the
            // call's value form may stand over them (each element through
            // viewed()), else by value() with no test an element
            template<bool Viewed>
            SGCL_NOINLINE void _array(const void* p, const ValueOps* o, const MapperTable* view, const AvroNode* n, const PathLink* path, uint32_t depth) {
                if (_net.low(depth)) [[unlikely]] {
                    wrong(path, StackNet::Why);
                }
                if (!(o->kind == ValueKind::sequence || o->kind == ValueKind::set || o->kind == ValueKind::fixed) || o->bytes) {
                    wrong_kind(path, "an array", o->name);
                }
                const size_t at = out.size();
                uint64_t seen = _steps.code;
                // a program's own container: its count and its begin() and
                // end() are the program's code (DESIGN 1502 point 6, 1624),
                // each counted and the places above found good after it; no
                // test follows an operation of its iterator, before an
                // element or after the last (DESIGN 1651)
                const bool foreign = o->kind != ValueKind::fixed && !own_code(o);
                if (foreign) [[unlikely]] {
                    ++_steps.code;
                }
                size_t count = o->kind == ValueKind::fixed ? o->fixed_count : o->count(p);
                if (foreign) [[unlikely]] {
                    // its size(), the program's code: what holds it found
                    // good before its begin() runs (DESIGN 1558, review O10)
                    _stays(path);
                    seen = _steps.code;
                }
                if (count) {
                    put_long(out, int64_t(count));
                }
                uint32_t items = n->children[0];
                // a value form over the elements' type, or a type inside a
                // composite element (package 1565): its getter, the
                // program's code, runs at every element, which may grow the
                // container or erase the element it is given; the walk is
                // then the one for elements that run code (as protobuf's
                // writers decide it), never the plain one
                bool code_at = false;
                if constexpr (Viewed) {
                    code_at = o->kind != ValueKind::fixed && _formed_at(view, o->inner());
                }
                if (o->kind != ValueKind::fixed && !(o->element_of && (!quiet(o->inner()) || code_at)) && items_held(o, view, _call, code_at)) {
                    // a list's or a set's of the library's node containers
                    // whose elements may run the program's code: each node
                    // held, never the container's own iteration, which would
                    // step from a node the code erased (package 1576); a
                    // record's elements whose writing reaches none of the
                    // program's code by the types and the views (round 0c)
                    // walked by the container's own iteration below. Taken
                    // first, so that nothing of the other ways is live
                    // across it (the depth on a small stack, DESIGN 1502)
                    _held_items<Viewed>(p, o, view, path, uint64_t(items) << 32 | depth, at, count);
                    out += '\0';
                    return;
                }
                if (o->kind == ValueKind::fixed) {
                    // its elements where they always are: the array's own
                    // place is the steps' above it
                    for (size_t i = 0; i < count; ++i) {
                        if (_steps.code != seen) [[unlikely]] {
                            _stays(path);
                            seen = _steps.code;
                        }
                        const ValueOps* eo = nullptr;
                        const void* e = o->element_of(p, i, &eo);
                        const PathLink in{path, {}, i, false};
// MaxTypedDepth (128) levels, refused at value()'s entry whatever the value; 128 levels take at most 62.4 KB of a 128 KB stack (AvroKeptPlaces.TheWalksStackAtTheirLimit), StackNet under them
                        _item<Viewed>(e, eo, view, items, &in, depth + 1);
                    }
                } else if (o->element_of && (!quiet(o->inner()) || code_at)) {
                    // a vector, a deque, any sequence by index: a step kept
                    // while an element is written (its index, its place and
                    // the count, noted before the program's code may run),
                    // found good after that code ran before the walk goes on,
                    // so that an element the program's code moved or erased
                    // is never read (DESIGN 1514). Walked by the container's
                    // iteration (an index's lookup costs an iterator of the
                    // container an element): with the count and the element's
                    // place as they were, the iteration's block is the one
                    // an index would read
                    OpenStep s;
                    s.kind = Step::element;
                    s.holder = p;
                    s.ops = o;
                    s.count = count;
                    struct Ctx {
                        TypedEncoder* self;
                        OpenStep* s;
                        const ValueOps* eo;
                        const MapperTable* view;
                        uint32_t items;
                        const PathLink* path;
                        uint32_t depth;
                        size_t i;
                        uint64_t seen;
                    } ctx{this, &s, o->inner(), view, items, path, depth, 0, seen};
                    auto each = [](void* c, const void* e) -> bool {
                        auto& x = *static_cast<Ctx*>(c);
                        x.s->index = x.i;
                        x.s->noted = e;
                        const PathLink in{x.path, {}, x.i++, false};
                        x.self->template _item<Viewed>(e, x.eo, x.view, x.items, &in, x.depth + 1);
                        if (x.self->_steps.code != x.seen) [[unlikely]] {
                            x.self->_stays(&in);
                            x.seen = x.self->_steps.code;
                        }
                        return true;
                    };
                    if (foreign) [[unlikely]] {
                        _foreign_each(p, o, &s, &ctx, [](void* c, const void* e, const void*) -> bool { return decltype(each){}(c, e); }, path, ctx.seen);   // its begin() and end() its code (DESIGN 1624)
                    } else {
                        Opened open(_steps, s);
                        o->for_each(p, &ctx, each);
                    }
                } else if (code_at && o->kind != ValueKind::map && std_node_container(o) && _copied_items(p, o, view, items, path, depth, at, count)) [[unlikely]] {
                    // a list's or a set's of std's whose elements run the
                    // program's code: from copies (_copied_items)
                } else {
                    // a set, a list: inside its own iteration (core hands its
                    // elements out one at a time, with no index), the
                    // count made what was written; a sequence whose elements
                    // run no code of the program so too (nothing moves it)
                    struct Ctx {
                        TypedEncoder* self;
                        const ValueOps* eo;
                        const MapperTable* view;
                        uint32_t items;
                        const PathLink* path;
                        uint32_t depth;
                        size_t i;
                        uint64_t seen;
                    } ctx{this, o->inner(), view, items, path, depth, 0, seen};
                    auto each = [](void* c, const void* e) -> bool {
                        auto& x = *static_cast<Ctx*>(c);
                        const PathLink in{x.path, {}, x.i++, false};
                        x.self->template _item<Viewed>(e, x.eo, x.view, x.items, &in, x.depth + 1);
                        if (x.self->_steps.code != x.seen) [[unlikely]] {
                            x.self->_stays(&in);
                            x.seen = x.self->_steps.code;
                        }
                        return true;
                    };
                    if (foreign) [[unlikely]] {
                        _foreign_each(p, o, nullptr, &ctx, [](void* c, const void* e, const void*) -> bool { return decltype(each){}(c, e); }, path, ctx.seen);   // its begin() and end() its code (DESIGN 1624)
                    } else {
                        o->for_each(p, &ctx, each);
                    }
                    if (ctx.i != count) [[unlikely]] {
                        _recount(at, count, ctx.i);
                    }
                }
                out += '\0';
                return;
            }

            // A list's or a set's of the library's node containers whose
            // elements may run the program's code, in its own order
            // (package 1576): every element's node held
            // (walk_held_elements), one the code erased meanwhile passed
            // over, one it added not given; each element written inside a
            // step of its node (Step::entry), found good after the program's
            // code ran: its element erased, the walk's std::logic_error
            // (DESIGN 1514). The count written first made what was written.
            // Its state a level of the encoder's own stack (HeldItems), so
            // that its frame a level keeps little more than a pointer to it
            // across the element's writing, and its arguments all in
            // registers (items_depth: the node's items above, the depth
            // below): the depth on a small stack (DESIGN 1502)
            template<bool Viewed>
            SGCL_NOINLINE void _held_items(const void* p, const ValueOps* o, const MapperTable* view, const PathLink* path, uint64_t items_depth, size_t at, size_t count) {
                if (avro_held_walks.armed.load(std::memory_order_relaxed)) [[unlikely]] {
                    avro_held_walks.count.fetch_add(1, std::memory_order_relaxed);   // a test's count alone
                }
                const HeldLevel level(_held_levels);
                HeldItems& h = level.items;
                h.ops = o;
                h.inner = o->inner();
                h.view = view;
                h.path = path;
                h.items = uint32_t(items_depth >> 32);
                h.depth = uint32_t(items_depth);
                h.seen = _steps.code;
                h.written = 0;
                h.at = at;
                h.count = count;
                // before an element: the places above found good where the
                // program's code ran since (the container never moves under
                // a step that holds: a moved one fails the step above it)
                auto again = [&](const void* q) {
                    if (_steps.code != h.seen) [[unlikely]] {
                        _stays(h.path);
                        h.seen = _steps.code;
                    }
                    return q;
                };
                (void)walk_held_elements(_held_store, p, o, true, again, [&] {
                    _gone(h.path);
                }, [&](const void* e, const void* node, const void* container) {
                    const PathLink in{h.path, {}, h.written, false};
                    {
                        // the element's step while it is written: a place
                        // inside it found good only while the container
                        // still links its node
                        h.step = OpenStep{};
                        h.step.kind = Step::entry;
                        h.step.holder = container;
                        h.step.ops = h.ops;
                        h.step.noted = node;
                        Opened open(_steps, h.step);
                        _item<Viewed>(e, h.inner, h.view, h.items, &in, h.depth + 1);
                    }
                    ++h.written;
                    return true;
                });
                if (h.written != h.count) [[unlikely]] {
                    _recount(h.at, h.count, h.written);
                }
            }

            // An element of a container, or a map's value
            template<bool Viewed>
            SGCL_INLINE_HOT void _item(const void* e, const ValueOps* eo, const MapperTable* view, uint32_t node, const PathLink* path, uint32_t depth) {
                if constexpr (Viewed) {
                    viewed(e, eo, nullptr, nullptr, view, node, path, depth, _call_form);
                } else {
                    value(e, eo, nullptr, nullptr, nullptr, node, path, depth);
                }
            }

            // Whether a value form's getter may run at a container's element
            // of type t (package 1565): the form in force over t, through its
            // optionals and pointers, or over a type inside a composite
            // element (an array, a sequence, a set, a map's values); a tuple,
            // whose parts' types are reached only through an object, and a
            // type nested past eight levels, as if it may. Read once a
            // container, from the types alone: no code of the program runs
            SGCL_NOINLINE bool _formed_at(const MapperTable* view, const ValueOps* t) const noexcept {
                for (int level = 0; level < 8; ++level) {
                    switch (t->kind) {
                        case ValueKind::optional:
                        case ValueKind::pointer:
                        case ValueKind::sequence:
                        case ValueKind::set:
                        case ValueKind::fixed:
                        case ValueKind::map:
                            if (t->bytes) {
                                return false;
                            }
                            t = t->inner();
                            continue;
                        case ValueKind::tuple:
                            return true;
                        default:
                            return form_of(view, _call, t, false) != nullptr;
                    }
                }
                return true;
            }

            // A list's or a set's of std's (core walks them on std's own
            // iteration, holding no element) whose elements may run a value
            // form's getter: their elements copied first by core's plain walk,
            // which runs nothing of the program's, then written from the
            // copies, with no iterator of std's alive, so a getter that erases
            // the element it is given, or any other, never makes the walk step
            // from a freed node (as protobuf::encode writes them, DESIGN 1564);
            // what the container held when its write began, the count written
            // before them. False: an element's type the copy cannot take
            // (PlainCopies::gather), nothing written, the container's own
            // iteration then
            SGCL_NOINLINE bool _copied_items(const void* p, const ValueOps* o, const MapperTable* view, uint32_t items, const PathLink* path, uint32_t depth, size_t at,
                                             size_t count) {
                PlainCopies copies;
                if (!copies.gather(p, o)) [[unlikely]] {
                    return false;
                }
                uint64_t seen = _steps.code;
                for (size_t i = 0; i < copies.size(); ++i) {
                    const PathLink in{path, {}, i, false};
// MaxTypedDepth (128) levels, refused at value()'s entry whatever the value; 128 levels take at most 62.4 KB of a 128 KB stack (AvroKeptPlaces.TheWalksStackAtTheirLimit), StackNet under them
                    _item<true>(copies.at(i), copies.ops(), view, items, &in, depth + 1);
                    if (_steps.code != seen) [[unlikely]] {
                        _stays(&in);   // the places above the container, after the getter
                        seen = _steps.code;
                    }
                }
                if (copies.size() != count) [[unlikely]] {
                    _recount(at, count, copies.size());
                }
                return true;
            }

            // A map of std's whose values may run a value form's getter:
            // from copies of its entries made first (PlainEntries), in its
            // own order, never on std's own iteration, which would step from
            // a node the getter erased (as protobuf::encode writes it,
            // package 1576): an entry the getter erases meanwhile is written
            // as it stood, one it adds is not. The count written first made
            // what was written
            SGCL_NOINLINE void _keyed_map(const void* p, const ValueOps* o, const MapperTable* view, const AvroNode* n, const PathLink* path, uint32_t depth, size_t at,
                                          size_t count) {
                // core's plain walk, which runs nothing of the program's for
                // a map of std's but a key's text of its own type, then each
                // entry written from the copies in the map's own order, with
                // no iterator of std's alive (package 1576)
                PlainEntries es;
                const ValueOps* vo = o->inner();
                const uint32_t values = n->children[0];
                size_t written = 0;
                if (!es.gather(p, o)) [[unlikely]] {
                    // a value the copy cannot take: the map's own iteration
                    struct Ctx {
                        TypedEncoder* self;
                        const ValueOps* vo;
                        const MapperTable* view;
                        uint32_t values;
                        const PathLink* path;
                        uint32_t depth;
                        size_t written;
                    } ctx{this, vo, view, values, path, depth, 0};
                    o->for_each_entry(p, &ctx, [](void* c, std::string_view key, const void* v) -> bool {
                        auto& x = *static_cast<Ctx*>(c);
                        const PathLink in{x.path, key, 0, true};
                        put_bytes(x.self->out, key);
                        x.self->template _item<true>(v, x.vo, x.view, x.values, &in, x.depth + 1);
                        ++x.written;
                        return true;
                    }, false);
                    written = ctx.written;
                } else {
                    for (size_t i = 0; i < es.size(); ++i) {
                        const std::string_view key = es.key(i);
                        const PathLink in{path, key, 0, true};
                        put_bytes(out, key);
                        _item<true>(es.value(i), vo, view, values, &in, depth + 1);
                        ++written;
                    }
                }
                if (written != count) [[unlikely]] {
                    _recount(at, count, written);
                }
            }

            // A program's own container's begin(), its end() or a key's text
            // of its own type ran: the places above found good before the
            // container is touched again or an element of it is read
            SGCL_NOINLINE void _foreign_step(const PathLink* path, uint64_t& seen) {
                ++_steps.code;
                _stays(path);
                seen = _steps.code;
            }

            // A program's own container's elements (DESIGN 1624): its begin()
            // and its end() are its code, which may move or destroy what
            // holds the container, the container among them; core's checked
            // iteration tests after each, so the places above are found good
            // after its begin() and again after its end(), before the
            // container is touched again and before an element is read (a
            // place gone: std::logic_error). After that the element callback
            // (each, which takes ctx itself) finds them good where an
            // element's own code ran, so that core's test after an element
            // has nothing to do, and no test follows an operation of the
            // iterator (DESIGN 1651): what comes after the walk tests a place
            // above before it reads it, the count having gone up here. The
            // element's step, where the walk keeps one (s), is opened after
            // the test that follows its end(), so that the two tests before
            // it read the places above alone
            SGCL_NOINLINE void _foreign_each(const void* p, const ValueOps* o, OpenStep* s, void* ctx, OpenElementFn each, const PathLink* path, uint64_t& seen) {
                struct Foreign {
                    TypedEncoder* self;
                    OpenStep* s;
                    const PathLink* path;
                    uint64_t* seen;
                    int tests;
                    std::optional<Opened> open;
                } f{this, s, path, &seen, 0, std::nullopt};
                if (!o->for_each_checked) [[unlikely]] {   // never: core gives every sequence and set the checked form
                    if (s) {
                        f.open.emplace(_steps, *s);
                    }
                    struct Plain {
                        OpenElementFn each;
                        void* ctx;
                    } plain{each, ctx};
                    o->for_each(p, &plain, [](void* c, const void* e) -> bool {
                        auto& q = *static_cast<Plain*>(c);
                        return q.each(q.ctx, e, nullptr);
                    });
                    return;
                }
                o->for_each_checked(p, ctx, each, [](void* c) -> bool {
                    auto& y = *static_cast<Foreign*>(c);
                    if (y.tests < 2) [[unlikely]] {
                        // after its begin(), after its end(): no element open
                        y.self->_foreign_step(y.path, *y.seen);
                        if (++y.tests == 2 && y.s) {
                            y.open.emplace(y.self->_steps, *y.s);
                        }
                    }
                    return true;   // after an element: each found the places good after its code
                }, &f);
            }

            // A program's own map's entries in its own order (DESIGN 1650):
            // its begin(), its end() and a key's text of its own type are its
            // code, which may move or destroy what holds the map, the map
            // among them; core's checked walk tests after each, so the places
            // above are found good before the map is touched again and before
            // an entry is read (a place gone: std::logic_error). No test
            // follows an operation of its iterator (DESIGN 1651). entry, which
            // finds the places good after its own code, says so (good), and
            // the test core makes after it, with none of the program's code
            // between, reads nothing: an entry pays for at most one reading
            // of the places, and for none where its value runs no code
            SGCL_NOINLINE void _foreign_entries(const void* p, const ValueOps* o, void* ctx, OpenEntryFn entry, const PathLink* path, uint64_t& seen, bool& good) {
                struct Foreign {
                    TypedEncoder* self;
                    const PathLink* path;
                    uint64_t* seen;
                    bool* good;
                } f{this, path, &seen, &good};
                o->for_each_entry_checked(p, ctx, entry, EntryOrder::unsorted, [](void* c) -> bool {
                    auto& y = *static_cast<Foreign*>(c);
                    if (*y.good) {
                        *y.good = false;
                        return true;
                    }
                    y.self->_foreign_step(y.path, *y.seen);
                    return true;
                }, &f);
            }

            // A program's own sequence of bytes: its count, its data and its
            // iteration are its code, each counted, and what holds it found
            // good after its count and after its data, before a byte is read
            // from the block data() gave (gone: std::logic_error; DESIGN
            // 1515, round 5); a type without data() (or without resize, for
            // which core gives none) its bytes through its iteration, inside
            // which what its begin() and iterator do to what holds it is
            // core's limit, as for a program's own sequence's elements
            SGCL_NOINLINE void _foreign_bytes(const void* p, const ValueOps* o, std::string& raw, const PathLink* path) {
                if (o->byte_data_checked) {
                    // one block (DESIGN 1564): core's checked read, data() and
                    // then size(), the places found good after each, the bytes
                    // copied before the program's code runs again
                    struct Look {
                        TypedEncoder* self;
                        const PathLink* path;
                    } look{this, path};
                    size_t m = 0;
                    const std::byte* d = o->byte_data_checked(p, &m, &look, [](void* c) {
                        auto& x = *static_cast<Look*>(c);
                        ++x.self->_steps.code;
                        x.self->_stays(x.path);   // gone: std::logic_error
                        return true;
                    });
                    raw.assign(reinterpret_cast<const char*>(d), m);
                    return;
                }
                ++_steps.code;
                const size_t n = o->count(p);
                _stays(path);
                if (n == 0) {
                    return;
                }
                ++_steps.code;
                if (o->byte_data) {
                    const char* d = reinterpret_cast<const char*>(o->byte_data(p));
                    _stays(path);
                    raw.assign(d, n);
                    return;
                }
                o->for_each(p, &raw, [](void* c, const void* e) -> bool {
                    static_cast<std::string*>(c)->push_back(char(*static_cast<const std::byte*>(e)));
                    return true;
                });
            }

            // A block's count made the items written: the program's code
            // erased an element ahead of the iteration, or added one it met
            // (the count written before the items)
            SGCL_NOINLINE void _recount(size_t at, size_t count, size_t written) {
                std::string was;
                if (count) {
                    put_long(was, int64_t(count));
                }
                std::string now;
                if (written) {
                    put_long(now, int64_t(written));
                }
                out.replace(at, was.size(), now);
            }

            template<bool Viewed>
            SGCL_NOINLINE void _map(const void* p, const ValueOps* o, const MapperTable* view, const AvroNode* n, const PathLink* path, uint32_t depth) {
                if (_net.low(depth)) [[unlikely]] {
                    wrong(path, StackNet::Why);
                }
                if (o->kind != ValueKind::map) wrong_kind(path, "a map", o->name);
                const size_t at = out.size();
                uint64_t seen = _steps.code;
                // a program's own map: its count and iteration the program's
                // code (DESIGN 1502 point 6)
                const bool foreign = !own_code(o);
                if (foreign) [[unlikely]] {
                    ++_steps.code;
                }
                size_t count = o->count(p);
                if (foreign) [[unlikely]] {
                    // its size(), the program's code: what holds it found
                    // good before its iteration runs (DESIGN 1558, review O10)
                    _stays(path);
                    seen = _steps.code;
                }
                if (count) {
                    put_long(out, int64_t(count));
                }
                // a value form over the values' type, or a type inside them
                // (package 1565): its getter, the program's code, runs at
                // every entry; the walk is then the one for values that run
                // code: a map of the library's held, a map of std's by its
                // keys, as protobuf's writers decide it
                bool code_at = false;
                if constexpr (Viewed) {
                    code_at = _formed_at(view, o->inner());
                }
                if ((!quiet(o->inner()) || !library_key(o->key()) || code_at) && walked_held(o)) {
                    _held_map<Viewed>(p, o, view, n, path, depth, at, count);
                    return;
                }
                if (code_at && std_node_container(o)) [[unlikely]] {
                    _keyed_map(p, o, view, n, path, depth, at, count);
                    out += '\0';
                    return;
                }
                // a map no code of the program runs for, or one core holds
                // no entry of (a map of std's or the program's own, a key of
                // its own JSON): inside the map's own iteration, where code
                // that erases the entry it stands on or grows the map is
                // core's limit (DESIGN 1558); a key whose text is not
                // the library's is made by its type's to_text, the program's
                // code, run by that iteration before each entry is handed
                // out (whatever the key's kind: a type with to_json beside it
                // is custom_json); a program's map's begin() and end() are
                // its code too, the places tested after each
                // (_foreign_entries), and nothing is after the walk: its
                // iterator's last step and the iterators' ends are not tested
                // (DESIGN 1651), and a place above is tested before it is read
                // again, the count having gone up here. The count made what
                // was written
                struct Ctx {
                    TypedEncoder* self;
                    const ValueOps* vo;
                    const MapperTable* view;
                    uint32_t values;
                    const PathLink* path;
                    uint32_t depth;
                    uint64_t seen;
                    size_t written;
                    bool key_code;
                } ctx{this, o->inner(), view, n->children[0], path, depth, seen, 0, !foreign && !library_key(o->key())};
                auto entry = [](void* c, std::string_view key, const void* v) -> bool {
                    auto& x = *static_cast<Ctx*>(c);
                    const PathLink in{x.path, key, 0, true};
                    if (x.key_code) [[unlikely]] {
                        ++x.self->_steps.code;
                    }
                    if (x.self->_steps.code != x.seen) [[unlikely]] {
                        x.self->_stays(&in);
                        x.seen = x.self->_steps.code;
                    }
                    put_bytes(x.self->out, key);
                    x.self->template _item<Viewed>(v, x.vo, x.view, x.values, &in, x.depth + 1);
                    ++x.written;
                    if (x.self->_steps.code != x.seen) [[unlikely]] {
                        x.self->_stays(&in);
                        x.seen = x.self->_steps.code;
                    }
                    return true;
                };
                if (foreign) [[unlikely]] {
                    struct Foreign {
                        Ctx* ctx;
                        EntryFn entry;   // by its pointer: called by name, its code went out of line for the library's maps too, a call an entry (7 % of a map of numbers)
                        bool good;       // the entry written, the places found good after it
                    } f{&ctx, entry, false};
                    _foreign_entries(p, o, &f, [](void* c, std::string_view key, const void* v, const void*) -> bool {
                        auto& y = *static_cast<Foreign*>(c);
                        y.entry(y.ctx, key, v);
                        y.good = true;
                        return true;
                    }, path, ctx.seen, f.good);
                } else {
                    o->for_each_entry(p, &ctx, entry, false);
                }
                if (ctx.written != count) [[unlikely]] {
                    _recount(at, count, ctx.written);
                }
                out += '\0';
                return;
            }

            // A map of the library's node containers whose entries run the
            // program's code (a value's, a key's to_text), in its own order
            // (DESIGN 1558): every entry's node held (walk_held), an entry
            // the code erased meanwhile passed over, one it added not given;
            // each value written inside a step of its entry (Step::entry),
            // found good after the program's code ran: its entry erased, the
            // walk's std::logic_error, as an element's. The count written
            // first made what was written
            template<bool Viewed>
            SGCL_NOINLINE void _held_map(const void* p, const ValueOps* o, const MapperTable* view, const AvroNode* n, const PathLink* path, uint32_t depth, size_t at,
                                         size_t count) {
                const ValueOps* vo = o->inner();
                const uint32_t values = n->children[0];
                uint64_t seen = _steps.code;
                size_t written = 0;
                // before an entry: the places above found good where the
                // program's code ran since (the map itself never moves under
                // a step that holds: a moved one fails the step above it)
                auto again = [&](const void* q) {
                    if (_steps.code != seen) [[unlikely]] {
                        _stays(path);
                        seen = _steps.code;
                    }
                    return q;
                };
                // a map in a step that does not hold never moves under it (the
                // step above it fails first): gone() for a copy never runs
                (void)walk_held(_held_store, p, o, true, &_steps.code, again, [&] {
                    _gone(path);
                }, [&](std::string_view key, const void* v, const void* node, const void* map) {
                    // the key's text the walk's copy (never a view into the
                    // node, whose key the value's code may destroy), valid
                    // for the whole entry: the path's link names it
                    const PathLink in{path, key, 0, true};
                    put_bytes(out, key);
                    {
                        // the entry's step while its value is written: a
                        // place inside the value found good only while the
                        // map still links the entry
                        OpenStep s;
                        s.kind = Step::entry;
                        s.holder = map;
                        s.ops = o;
                        s.noted = node;
                        Opened open(_steps, s);
                        _item<Viewed>(v, vo, view, values, &in, depth + 1);
                    }
                    ++written;
                    if (_steps.code != seen) [[unlikely]] {
                        _stays(&in);
                        seen = _steps.code;
                    }
                    return true;
                });
                if (written != count) [[unlikely]] {
                    _recount(at, count, written);
                }
                out += '\0';
            }

            // A record of the first levels: its field list in this frame (no allocation a call); deeper the walk's (_record_deep)
            SGCL_NOINLINE void _record(const void* p, const ValueOps* o, const MapperTable* view, const AvroNode* n, const PathLink* path, uint32_t depth) {
                field_list scratch;
                _fields(p, o, view, n, path, depth, &scratch);
            }

            SGCL_NOINLINE void _record_deep(const void* p, const ValueOps* o, const MapperTable* view, const AvroNode* n, const PathLink* path, uint32_t depth) {
                if (_net.low(depth)) [[unlikely]] {
                    wrong(path, StackNet::Why);
                }
                _fields(p, o, view, n, path, depth, fills_list(o, view, _call) ? _lists.at(depth) : nullptr);
            }

            SGCL_INLINE_HOT void _fields(const void* p, const ValueOps* o, const MapperTable* view, const AvroNode* n, const PathLink* path, uint32_t depth,
                                         field_list* list) {
                if (o->kind != ValueKind::record) wrong_kind(path, "a record", o->name);
                // the mark before the program's code: a describe run on this
                // object, the fields' getters and what lies below them; the
                // record's place found good again (_stays) before it is read
                // after any of it ran
                uint64_t seen = _steps.code;
                if (fills_list(o, view, _call)) [[unlikely]] {
                    ++_steps.code;   // describe, run on this object
                }
                const MapperTable* table = table_for(p, o, view, _call, list);
                if (!table) wrong(path, "a type with no view: ", o->type);
                const bool forms = _call_form;
                for (const auto& field : n->fields) {
                    if (_steps.code != seen) [[unlikely]] {
                        _stays(path);
                        seen = _steps.code;
                    }
                    uint32_t k = table->find(field.name);
                    if (k == table->count || ((*table)[k].flags & sgcl::detail::NoGet)) {
                        if (!field.has_default || field.default_fault) [[unlikely]] {
                            _no_default(field, path);
                        }
                        out += field.default_bin;   // encoded once, when the schema was parsed
                        continue;
                    }
                    const MapperEntry& e = (*table)[k];
                    const PathLink inner{path, field.name, 0, true};
                    if (!(e.flags & sgcl::detail::GetsThrough)) [[likely]] {
                        // in place, as emit_entry reads it, with no callback
                        // between the levels
                        viewed(e.at(p), e.ops, table, &e, entry_view(table, &e), field.type, &inner, depth + 1, forms);
                        continue;
                    }
                    _through(p, table, e, field, &inner, depth);
                }
                return;
            }

            // An entry read through its getter (emit_entry), out of the
            // level's frame
            SGCL_NOINLINE void _through(const void* p, const MapperTable* table, const MapperEntry& e, const AvroField& field, const PathLink* inner, uint32_t depth) {
                if (!table->accessors[e.accessor - 1].get_place) {
                    ++_steps.code;   // the getter, the program's code (a member a pointer names is no code)
                }
                sgcl::detail::emit_entry(*table, e, p, [&](const void* v, const ValueOps* eo) {
                    viewed(v, eo, table, &e, entry_view(table, &e), field.type, inner, depth + 1, _call_form);
                    return true;
                });
            }

            // A field the view lacks with no default that encodes
            [[noreturn]] SGCL_NOINLINE void _no_default(const AvroField& field, const PathLink* path) {
                const PathLink at{path, field.name, 0, true};
                if (!field.has_default) wrong(&at, "no entry of the view and no default");
                wrong(&at, "its default: " + _s.faults[field.default_fault - 1].why.str());
            }

            const Schema& _s;
            CallView _call;
            bool _call_form;   // the call's view has a value form (form_of may find it over any value of its type)
            ScratchLists _lists;
            StackNet _net;
            OpenSteps _steps;
            HeldStore _held_store;   // the entries of the held maps open (walk_held, DESIGN 1558)
            sgcl::detail::FrameStack<HeldItems, 2> _held_levels;   // the held walks of lists and sets open (_held_items, package 1576)
        };

        // ---- the binary encoding to a value of a type

        class TypedDecoder {
        public:
            TypedDecoder(const Schema& s, Cursor& c, const avro_options& o, CallView call, AvroWork* work = nullptr) noexcept
            : _s(s), _c(c), _o(o), _call(call), _call_form(call.table && call.table->value_form),
              _budget(work ? Budget(*work, s.free_walk) : Budget(c.left(), s.free_walk)), _taken(work, _budget),
              _max_depth(uint32_t(std::min<size_t>(o.max_depth, MaxTypedDepth))) {
            }

            optional<Fail> failure;   // a failure inside a container's callback, thrown after it returns

            // The root's walk charged, before the value is read
            void start() {
                charge(_c, _budget, _s.nodes[_s.root].walk);
            }

            // A value where a view may stand over it (forms: the call's view
            // has a value form; or an entry's view with one): read through
            // the value form in force (_filled), after its union's branch;
            // else as value() reads it. The walks call it where an entry's
            // view or the call's value form may reach the value (a record's
            // fields, a viewed container's elements and values, the root); a
            // container under neither reads its elements by value<false>(),
            // with no test an element
            SGCL_INLINE_HOT void viewed(void* p, const ValueOps* o, const MapperTable* t, const MapperEntry* f, const MapperTable* view, uint32_t node, uint32_t depth,
                                        bool forms) {
                if (forms || (view && view->value_form)) [[unlikely]] {
                    value<true>(p, o, t, f, view, node, depth);
                    return;
                }
                value<false>(p, o, t, f, view, node, depth);
            }

            template<bool Forms = false>
            void value(void* p, const ValueOps* o, const MapperTable* t, const MapperEntry* f, const MapperTable* view, uint32_t node, uint32_t depth) {
                if (depth > _max_depth) {
                    fail(errc::depth_limit, _c, depth > MaxTypedDepth ? "values nested past 128 levels (a typed value's limit)" : "values nested past avro_options::max_depth");
                }
                const AvroNode* n = &_s.nodes[node];
                if (o->kind == ValueKind::json) {
                    // a json: the value in the JSON encoding
                    _json(p, node);
                    return;
                }
                if (n->type == AvroType::union_) {
                    int64_t i = read_long(_c);
                    if (i < 0 || uint64_t(i) >= n->children.size()) {
                        fail(errc::out_of_range, _c, "a union index past its branches");
                    }
                    node = n->children[size_t(i)];
                    n = &_s.nodes[node];
                    charge(_c, _budget, n->walk);
                }
                if constexpr (Forms) {
                    if (_filled(p, o, view, n, depth)) {
                        return;
                    }
                }
                _value_in(p, o, t, f, view, n, depth);
            }

        private:
            // A place found moved or erased: std::logic_error, the walk
            // reading nothing more into it (DESIGN 1514)
            SGCL_INLINE_HOT void _stays() {
                if (!_steps.stays()) [[unlikely]] {
                    _gone();
                }
            }

            [[noreturn]] SGCL_NOINLINE void _gone() {
                throw std::logic_error("avro::decode: a container or an optional the walk is inside was changed by the program's code while it was read");
            }

            // An optional or a pointer to a value that holds others, its
            // value made: an optional's kept as a step, a pointer's new
            // object held for as long as it is read (a tracked word on this
            // frame), whatever the program's setters do to the pointer
            SGCL_NOINLINE void _opened(void* p, const ValueOps* o, const MapperTable* t, const MapperEntry* f, const MapperTable* view, const AvroNode* n,
                                       uint32_t depth) {
                if (n->type == AvroType::null) {
                    o->reset(p);
                    return;
                }
                void* v = o->emplace(p);
                const bool pointer = o->kind == ValueKind::pointer;
                const tracked_ptr<const void> hold = pointer ? o->pointer_of(p) : tracked_ptr<const void>();
                OpenStep s;
                if (pointer) {
                    s.kind = Step::held;
                } else {
                    s.kind = Step::value;
                    s.holder = p;
                    s.ops = o;
                }
                s.noted = v;
                Opened in(_steps, s);
// rules-lint: ok the optional and pointer levels of one value in a row, bounded by its C++ type's nesting of optionals and pointers; every level of data goes through value(), MaxTypedDepth (128) refused at its entry, StackNet under it
                _value_in<false>(v, o->inner(), t, f, view, n, depth);
            }

            SGCL_NOINLINE void _scalar_apart(void* p, const ValueOps* o, const MapperTable* t, const MapperEntry* f, const MapperTable* view, const AvroNode* n) {
                _scalar(p, o, t, f, view, n);
            }

            // A value under a value form in force (form_of's setter), its
            // union's branch read: through its optionals and pointers (made;
            // the null branch empties the outermost, no setter runs), the
            // form's value read by the schema's node as a level of its own
            // and given to the setter (type_mismatch where the node does not
            // fill it; the setter's refusal invalid_value with its message);
            // false where no form is in force. The setter is the program's
            // code, counted (the places above found good by the callers
            // after it); a pointer's new object held while it runs
            SGCL_NOINLINE bool _filled(void* p, const ValueOps* o, const MapperTable* view, const AvroNode* n, uint32_t depth) {
                if (depth > _max_depth) {
                    fail(errc::depth_limit, _c, depth > MaxTypedDepth ? "values nested past 128 levels (a typed value's limit)" : "values nested past avro_options::max_depth");
                }
                const ValueOps* leaf = o;
                while (leaf->kind == ValueKind::optional || leaf->kind == ValueKind::pointer) {
                    leaf = leaf->inner();
                }
                const sgcl::detail::MapperAccessor* a = form_of(view, _call, leaf, true);
                if (!a) {
                    return false;
                }
                tracked_ptr<const void> hold;
                if (o != leaf) {
                    if (n->type == AvroType::null) {
                        o->reset(p);
                        return true;
                    }
                    while (o->kind == ValueKind::optional || o->kind == ValueKind::pointer) {
                        void* v = o->emplace(p);
                        if (o->kind == ValueKind::pointer) {
                            hold = o->pointer_of(p);
                        }
                        p = v;
                        o = o->inner();
                    }
                }
                if (!a->set_place) {
                    ++_steps.code;   // the setter, the program's code
                }
                FormScope plain(_call, o);
                std::string refused;
// rules-lint: ok at most two forms in a row: an entry's form whose value is the call's type, then the call's form, whose own type FormScope sets aside, so the lambda's _filled finds none; the depth refused at _filled's entry (MaxTypedDepth 128), StackNet under the containers
                const int r = sgcl::detail::fill_value_form(*a, p, [&](void* v, const ValueOps* vo) -> bool {
                    try {
                        // a value form's value, a level of its own: the
                        // entry's view is none inside it, the call's form of
                        // the form's own type set aside, the call's of
                        // another type looked for (_filled checks the depth)
// rules-lint: ok at most two forms in a row: an entry's form whose value is the call's type, then the call's form, whose own type FormScope sets aside, so the lambda's _filled finds none; the depth refused at _filled's entry (MaxTypedDepth 128), StackNet under the containers
                        if (!(_call_form && _filled(v, vo, nullptr, n, depth + 1))) {
                            _value_in(v, vo, nullptr, nullptr, nullptr, n, depth + 1);
                        }
                        return true;
                    } catch (const Fail& fl) {
                        failure = fl;
                        return false;
                    }
                }, refused);
                _rethrow();
                if (r == sgcl::detail::SetRefused) {
                    fail(errc::invalid_value, _c, refused.empty() ? std::string("the value was refused") : refused);
                }
                return true;
            }

            // A value of a node that is no union (its branch read); its
            // scalars inline, or out of the frame (Inline false: _opened's)
            template<bool Inline = true>
            SGCL_INLINE_HOT void _value_in(void* p, const ValueOps* o, const MapperTable* t, const MapperEntry* f, const MapperTable* view, const AvroNode* n,
                                           uint32_t depth) {
                if (o->kind == ValueKind::optional || o->kind == ValueKind::pointer) [[unlikely]] {
                    if (!leaf_inside(o)) {
// rules-lint: ok the optional and pointer levels of one value in a row, bounded by its C++ type's nesting of optionals and pointers; every level of data goes through value(), MaxTypedDepth (128) refused at its entry, StackNet under it
                        _opened(p, o, t, f, view, n, depth);
                        return;
                    }
                    _leaf_opened(p, o, t, f, view, n);
                    return;
                }
                // a level's frame holds this dispatch and the scalars (inline:
                // a call a field cost 5 % of a record of four, R4); the
                // containers out of line (their locals, a record's callbacks
                // and list), as a recursive type's data deepens the walk up to
                // its depth limit
                switch (n->type) {
// MaxTypedDepth (128) levels, refused at value()'s entry whatever the data; 128 levels take at most 40.6 KB of a 128 KB stack (AvroKeptPlaces.TheWalksStackAtTheirLimit), StackNet under them
                    case AvroType::array:
                        if (view || _call_form) [[unlikely]] {
                            _array<true>(p, o, view, n, depth);
                        } else {
                            _array<false>(p, o, nullptr, n, depth);
                        }
                        return;
                    case AvroType::map:
                        if (view || _call_form) [[unlikely]] {
                            _map<true>(p, o, view, n, depth);
                        } else {
                            _map<false>(p, o, nullptr, n, depth);
                        }
                        return;
                    case AvroType::record:
                        if (depth < ShallowRecords) {
                            _record(p, o, view, n, depth);
                        } else {
                            _record_deep(p, o, view, n, depth);
                        }
                        return;
                    case AvroType::union_: fail(errc::syntax, _c, "a union inside a union");
                    default:
                        if constexpr (Inline) {
                            _scalar(p, o, t, f, view, n);
                        } else {
                            _scalar_apart(p, o, t, f, view, n);
                        }
                        return;
                }
            }

            SGCL_NOINLINE void _json(void* p, uint32_t node) {
                *static_cast<json*>(p) = to_json(_s, node, _c, _o, false, nullptr, &_budget);
            }

            // A leaf (a number, a text, an enum...) in optionals or
            // pointers: its levels made, the leaf set, and when the
            // program's code ran in it (a text type's from_text) the places
            // above found good first (outermost first, as stays() goes), then
            // its own levels found still holding it, or std::logic_error
            // before another field is read. Core sets the value right after
            // from_text returns, with no point between to check: a from_text
            // that destroys an object holding the value's place (its own
            // optional, an optional or a pointer's object above the record
            // it lies in, a container's element above it) has core assign
            // into the destroyed place (core's limit, DESIGN 1521, lifted by
            // core's change, package 1511); the reading throws after it
            SGCL_NOINLINE void _leaf_opened(void* p, const ValueOps* o, const MapperTable* t, const MapperEntry* f, const MapperTable* view, const AvroNode* n) {
                if (n->type == AvroType::null) {
                    o->reset(p);
                    return;
                }
                void* const top = p;
                const ValueOps* const top_ops = o;
                while (o->kind == ValueKind::optional || o->kind == ValueKind::pointer) {
                    p = o->emplace(p);
                    o = o->inner();
                }
                const uint64_t mark = _steps.code;
                _scalar(p, o, t, f, view, n);
                if (_steps.code != mark) [[unlikely]] {
                    _stays();   // the places above before the leaf's own levels are read again
                    const void* q = top;
                    for (const ValueOps* qo = top_ops; qo->kind == ValueKind::optional || qo->kind == ValueKind::pointer; qo = qo->inner()) {
                        if (!qo->has_value(q)) {
                            _gone();
                        }
                        q = qo->value(q);
                    }
                    if (q != p) {
                        _gone();
                    }
                }
            }

            SGCL_INLINE_HOT void _scalar(void* p, const ValueOps* o, const MapperTable* t, const MapperEntry* f, const MapperTable* view, const AvroNode* n) {
                if (is_datetime(o)) {
                    if (n->type != AvroType::long_ && !(n->type == AvroType::int_ && n->logical == AvroLogical::date)) {
                        fail(errc::type_mismatch, _c, "a datetime from neither a long nor a date");
                    }
                    int64_t v = n->type == AvroType::int_ ? read_int(_c) : read_long(_c);
                    auto& d = *static_cast<time::datetime*>(p);
                    switch (n->logical) {
                        case AvroLogical::timestamp_millis: case AvroLogical::local_timestamp_millis: d = time::datetime::from_unix_milli(v, time::zone::utc()); break;
                        case AvroLogical::timestamp_nanos: case AvroLogical::local_timestamp_nanos: d = time::datetime::from_unix_nano(v, time::zone::utc()); break;
                        case AvroLogical::date:
                            if (v < -106751 || v > 106751) fail(errc::out_of_range, _c, "a date past what a datetime holds");
                            d = time::datetime::from_unix(v * 86400, time::zone::utc());
                            break;
                        default: d = time::datetime::from_unix_micro(v, time::zone::utc()); break;
                    }
                    return;
                }
                auto set_text = [&](std::string_view text) {
                    if (o->kind == ValueKind::text || o->kind == ValueKind::record) {
                        // its from_text, a value form's setter: the program's
                        // code, after which core sets the place at once (no
                        // point between for a check: a from_text that
                        // destroys an object holding the place has core
                        // assign into it, core's limit, DESIGN 1521); the walk
                        // checks its places after, before it reads or sets
                        // another
                        ++_steps.code;
                    }
                    int r = sgcl::detail::set_value_text(p, o, t, f, text, view);
                    if (r == sgcl::detail::TextRange) fail(errc::out_of_range, _c, "a value past the field's range");
                    if (r != sgcl::detail::TextDone) fail(errc::type_mismatch, _c, std::string("a value the field (") + o->name + ") does not take");
                };
                switch (n->type) {
                    case AvroType::null: return;
                    case AvroType::boolean: {
                        uint8_t b = *take(_c, 1);
                        if (b > 1) fail(errc::syntax, _c, "a boolean that is neither 0 nor 1");
                        if (o->kind != ValueKind::boolean) fail(errc::type_mismatch, _c, "a boolean where the field is ", o->name);
                        o->set_bool(p, b == 1);
                        return;
                    }
                    case AvroType::int_:
                    case AvroType::long_: {
                        int64_t v = n->type == AvroType::int_ ? read_int(_c) : read_long(_c);
                        if (o->kind == ValueKind::signed_integer || o->kind == ValueKind::enumeration) {
                            if (!o->set_int(p, v)) fail(errc::out_of_range, _c, "a value past the field's range");
                        } else if (o->kind == ValueKind::unsigned_integer) {
                            if (v < 0 || !o->set_uint(p, uint64_t(v))) fail(errc::out_of_range, _c, "a value past the field's range");
                        } else if (o->kind == ValueKind::floating) {
                            o->set_double(p, double(v));
                        } else {
                            fail(errc::type_mismatch, _c, "an integer where the field is ", o->name);
                        }
                        return;
                    }
                    case AvroType::float_:
                    case AvroType::double_: {
                        double d = n->type == AvroType::float_ ? double(get_float(_c)) : get_double(_c);
                        if (o->kind == ValueKind::floating) o->set_double(p, d);
                        else fail(errc::type_mismatch, _c, "a number where the field is ", o->name);
                        return;
                    }
                    case AvroType::string: {
                        uint64_t len = read_length(_c, _o.max_bytes);
                        std::string_view v(reinterpret_cast<const char*>(take(_c, len)), len);
                        if (!valid_utf8(v)) fail(errc::invalid_utf8, _c, "a string that is not UTF-8");
                        if (o->kind != ValueKind::string && o->kind != ValueKind::text && o->kind != ValueKind::enumeration) {
                            fail(errc::type_mismatch, _c, "a string where the field is ", o->name);
                        }
                        set_text(v);
                        return;
                    }
                    case AvroType::enum_: {
                        int64_t i = read_long(_c);
                        if (i < 0 || uint64_t(i) >= n->symbols.size()) fail(errc::out_of_range, _c, "an enum index past its symbols");
                        if (o->kind == ValueKind::enumeration && sgcl::detail::set_value_text(p, o, t, f, n->symbols[size_t(i)], view) != sgcl::detail::TextDone) {
                            if (!o->set_int(p, i)) fail(errc::out_of_range, _c, "an enum index past the field's range");
                            return;
                        }
                        if (o->kind != ValueKind::enumeration) set_text(n->symbols[size_t(i)]);
                        return;
                    }
                    case AvroType::bytes:
                    case AvroType::fixed: {
                        uint64_t len = n->type == AvroType::fixed ? n->size : read_length(_c, _o.max_bytes);
                        const uint8_t* at = take(_c, len);
                        std::string_view raw(reinterpret_cast<const char*>(at), len);
                        if (n->logical == AvroLogical::decimal && !o->bytes) {
                            if (len > MaxDecimalBytes) fail(errc::limit_exceeded, _c, "a decimal past 1024 bytes");
                            if (size_t(n->scale) >= MaxDecimalDigits) fail(errc::limit_exceeded, _c, "a decimal's scale past 3071 (its text past 3072 digits)");
                            set_text(decimal_text(raw, n->scale));
                        } else if (o->bytes && o->assign_bytes && own_code(o)) {
                            o->assign_bytes(p, at, len);   // a library's or std's block: at once
                        } else if (o->bytes && o->assign_bytes_checked) {
                            _own_bytes_checked(p, o, at, len);
                        } else if (o->bytes && o->assign_bytes) {
                            _own_bytes(p, o, at, len);
                        } else if (o->bytes && o->kind == ValueKind::fixed) {
                            if (len != o->fixed_count) fail(errc::type_mismatch, _c, "bytes of another count than the field's array");
                            for (size_t i = 0; i < len; ++i) {
                                const ValueOps* eo = nullptr;
                                *static_cast<std::byte*>(o->element(p, i, &eo)) = std::byte(at[i]);
                            }
                        } else if (o->kind == ValueKind::string || o->kind == ValueKind::text) {
                            if (!valid_utf8(raw)) fail(errc::invalid_utf8, _c, "bytes read as a text that are not UTF-8");
                            set_text(raw);
                        } else {
                            fail(errc::type_mismatch, _c, "bytes where the field is ", o->name);
                        }
                        return;
                    }
                    default:
                        return;
                }
            }

            // A bytes field into the program's own block of bytes (its resize,
            // data() and size() its code): core's checked one-call copy, set at
            // once, the places above found good after each of its three calls
            // and before the copy (DESIGN 1564); a resize that leaves fewer
            // bytes than were read is refused, nothing copied
            SGCL_NOINLINE void _own_bytes_checked(void* p, const ValueOps* o, const uint8_t* at, uint64_t len) {
                struct Look {
                    TypedDecoder* self;
                    uint64_t seen;
                } look{this, _steps.code};
                ++_steps.code;
                const bool ok = o->assign_bytes_checked(p, at, size_t(len), &look, [](void* c) {
                    auto& x = *static_cast<Look*>(c);
                    ++x.self->_steps.code;
                    x.self->_after_code(x.seen);   // gone: std::logic_error
                    return true;
                });
                ++_steps.code;
                if (!ok) [[unlikely]] {
                    fail(errc::type_mismatch, _c, "bytes past what the field's type holds (its resize left fewer than " + std::to_string(len) + ")");
                }
            }

            // A bytes field into a sequence of bytes of the program's own that
            // core sets by no checked copy: core's read_elements, the program's
            // clear and then its push_back a byte at a time, counted and the
            // places above found good in each call of core's more (after the
            // clear, after each byte, the last before a container not filled in
            // place is assigned; DESIGN 1515, round 3)
            SGCL_NOINLINE void _own_bytes(void* p, const ValueOps* o, const uint8_t* at, uint64_t len) {
                struct Bytes {
                    TypedDecoder* self;
                    const uint8_t* at;   // the field's bytes in the input, for this call alone
                    uint64_t left;
                    uint64_t seen;
                } bytes{this, at, len, _steps.code};
                ++_steps.code;
                (void)o->read_elements(p, &bytes, [](void* c) -> bool {
                    auto& x = *static_cast<Bytes*>(c);
                    ++x.self->_steps.code;
                    x.self->_after_code(x.seen);
                    return x.left > 0;
                }, [](void* c, void* e) -> bool {
                    auto& x = *static_cast<Bytes*>(c);
                    *static_cast<std::byte*>(e) = std::byte(*x.at++);
                    --x.left;
                    return true;
                }, [](void* c) -> bool {
                    // core's test after the program's code no more() follows (its
                    // sequence built apart or gathered; DESIGN 1568)
                    auto& x = *static_cast<Bytes*>(c);
                    ++x.self->_steps.code;
                    x.self->_after_code(x.seen);
                    return true;
                });
                ++_steps.code;
            }

            // A container's elements: Viewed where an entry's view or the
            // call's value form may stand over them (each element through
            // viewed()), else by value<false>() with no test an element
            template<bool Viewed>
            SGCL_NOINLINE void _array(void* p, const ValueOps* o, const MapperTable* view, const AvroNode* n, uint32_t depth) {
                if (_net.low(depth)) [[unlikely]] {
                    fail(errc::depth_limit, _c, StackNet::Why);
                }
                if (o->kind == ValueKind::fixed && !o->bytes) {
                    // its own blocks, as a sequence's (a failure ends the
                    // reading: nothing reads the blocks after)
                    _blocks.push_back({0, 0});
                    uint64_t seen = _steps.code;
                    for (size_t i = 0; i < o->fixed_count; ++i) {
                        if (_steps.code != seen) [[unlikely]] {
                            _stays();
                            seen = _steps.code;
                        }
                        if (!_more_item(n)) fail(errc::type_mismatch, _c, "an array shorter than the field's");
                        const ValueOps* eo = nullptr;
                        void* e = o->element(p, i, &eo);
// MaxTypedDepth (128) levels, refused at value()'s entry whatever the data; 128 levels take at most 40.6 KB of a 128 KB stack (AvroKeptPlaces.TheWalksStackAtTheirLimit), StackNet under them
                        _item<Viewed>(e, eo, view, n->children[0], depth + 1);
                    }
                    if (_more_item(n)) fail(errc::type_mismatch, _c, "an array longer than the field's");
                    _blocks.pop_back();
                    return;
                }
                if (!(o->kind == ValueKind::sequence || o->kind == ValueKind::set) || o->bytes) {
                    fail(errc::type_mismatch, _c, "an array where the field is ", o->name);
                }
                // a program's own container: its clear(), its additions and
                // its iterator are the program's code (DESIGN 1502 point 6),
                // counted before each element is read and before core's
                // last write into it (after the last more())
                Items items{this, n, o->inner(), view, depth, _steps.code, !own_code(o), false};
                _blocks.push_back({0, 0});
                bool ok = o->read_elements(p, &items, [](void* c) -> bool {
                    auto& x = *static_cast<Items*>(c);
                    if (x.self->failure) return false;
                    if (x.foreign) [[unlikely]] {
                        ++x.self->_steps.code;
                        x.self->_after_code(x.seen);
                    }
                    try {
                        return x.self->_more_item(x.n);
                    } catch (const Fail& f) {
                        x.self->failure = f;
                        return false;
                    }
                }, [](void* c, void* e) -> bool {
                    auto& x = *static_cast<Items*>(c);
                    try {
                        x.self->template _item<Viewed>(e, x.eo, x.view, x.n->children[0], x.depth + 1);
                    } catch (const Fail& f) {
                        x.self->failure = f;
                        return false;
                    }
                    // the element is made apart; the container it goes
                    // into is the steps' above, found good before the
                    // container's own call takes it
                    x.self->_after_code(x.seen);
                    return true;
                }, items.foreign ? +[](void* c) -> bool {
                    // core's test after the program's code no more() follows (its
                    // container built apart or gathered; DESIGN 1568)
                    auto& x = *static_cast<Items*>(c);
                    ++x.self->_steps.code;
                    x.self->_after_code(x.seen);   // gone: std::logic_error
                    return true;
                } : nullptr);
                _blocks.pop_back();
                _rethrow();
                if (!ok) fail(errc::type_mismatch, _c, "an array the field did not take");
                return;
            }

            template<bool Viewed>
            SGCL_NOINLINE void _map(void* p, const ValueOps* o, const MapperTable* view, const AvroNode* n, uint32_t depth) {
                if (_net.low(depth)) [[unlikely]] {
                    fail(errc::depth_limit, _c, StackNet::Why);
                }
                if (o->kind != ValueKind::map) fail(errc::type_mismatch, _c, "a map where the field is ", o->name);
                // a key whose text is not the library's is made by its type's
                // from_text, the program's code, which core runs between the
                // key's callback and the value's (DESIGN 1502 point 6): it
                // is counted and the places above found good before the
                // value is read and before core puts the entry into the map;
                // a program's own map's construction, insertion and
                // assignment so too
                const bool foreign = !own_code(o);
                Items items{this, n, o->inner(), view, depth, _steps.code, foreign, foreign || !library_key(o->key())};
                _blocks.push_back({0, 0});
                auto status = o->read_entries(p, &items, [](void* c, std::string_view& key) -> bool {
                    auto& x = *static_cast<Items*>(c);
                    if (x.self->failure) return false;
                    if (x.foreign) [[unlikely]] {
                        ++x.self->_steps.code;
                        x.self->_after_code(x.seen);
                    }
                    try {
                        if (!x.self->_more_item(x.n)) return false;
                        uint64_t len = read_length(x.self->_c, x.self->_o.max_bytes);
                        key = std::string_view(reinterpret_cast<const char*>(take(x.self->_c, len)), len);
                        if (!valid_utf8(key)) fail(errc::invalid_utf8, x.self->_c, "a map key that is not UTF-8");
                        return true;
                    } catch (const Fail& f) {
                        x.self->failure = f;
                        return false;
                    }
                }, [](void* c, void* e) -> bool {
                    auto& x = *static_cast<Items*>(c);
                    if (x.key_code) [[unlikely]] {
                        ++x.self->_steps.code;   // the key's from_text, run just before
                        x.self->_after_code(x.seen);
                    }
                    try {
                        x.self->template _item<Viewed>(e, x.eo, x.view, x.n->children[0], x.depth + 1);
                    } catch (const Fail& f) {
                        x.self->failure = f;
                        return false;
                    }
                    x.self->_after_code(x.seen);
                    return true;
                });
                _blocks.pop_back();
                _rethrow();
                if (status == sgcl::detail::EntryStatus::bad_key) fail(errc::type_mismatch, _c, "a map key the field's key type does not take");
                if (status != sgcl::detail::EntryStatus::done) fail(errc::type_mismatch, _c, "a map the field did not take");
                return;
            }

            // A record of the first levels: its field list in this frame (no allocation a call); deeper the walk's
            SGCL_NOINLINE void _record(void* p, const ValueOps* o, const MapperTable* view, const AvroNode* n, uint32_t depth) {
                field_list scratch;
                _fields(p, o, view, n, depth, &scratch);
            }

            SGCL_NOINLINE void _record_deep(void* p, const ValueOps* o, const MapperTable* view, const AvroNode* n, uint32_t depth) {
                if (_net.low(depth)) [[unlikely]] {
                    fail(errc::depth_limit, _c, StackNet::Why);
                }
                _fields(p, o, view, n, depth, fills_list(o, view, _call) ? _lists.at(depth) : nullptr);
            }

            SGCL_INLINE_HOT void _fields(void* p, const ValueOps* o, const MapperTable* view, const AvroNode* n, uint32_t depth, field_list* list) {
                if (o->kind != ValueKind::record) fail(errc::type_mismatch, _c, "a record where the field is ", o->name);
                // the mark before the program's code: a describe run on this
                // object, the fields' setters and what lies below them; the
                // record's place found good again (_stays) before a field is
                // read into it after any of it ran
                uint64_t seen = _steps.code;
                if (fills_list(o, view, _call)) [[unlikely]] {
                    ++_steps.code;   // describe, run on this object
                }
                const MapperTable* table = table_for(p, o, view, _call, list);
                if (!table) fail(errc::type_mismatch, _c, "a type with no view: ", o->type);
                const bool forms = _call_form;
                for (const auto& field : n->fields) {
                    if (_steps.code != seen) [[unlikely]] {
                        _stays();
                        seen = _steps.code;
                    }
                    uint32_t k = table->find(field.name);
                    if (k == table->count || ((*table)[k].flags & sgcl::detail::NoSet)) {
                        skip(_s, field.type, _c, _o, _budget);
                        continue;
                    }
                    const MapperEntry& e = (*table)[k];
                    if (!(e.flags & sgcl::detail::SetsThrough)) [[likely]] {
                        // in place, as fill_entry fills it, with no callback
                        // between the levels: a failure goes up as it is
                        viewed(e.at(p), e.ops, table, &e, entry_view(table, &e), field.type, depth + 1, forms);
                        continue;
                    }
                    _through(p, table, e, field, depth);
                }
                return;
            }

            // An entry written through its setter (fill_entry): the value read
            // into the setter's type, then set; out of the level's frame, with
            // the setter's message
            SGCL_NOINLINE void _through(void* p, const MapperTable* table, const MapperEntry& e, const AvroField& field, uint32_t depth) {
                if (!table->accessors[e.accessor - 1].set_place) {
                    ++_steps.code;   // the setter, the program's code (a member a pointer names is no code)
                }
                std::string refused;
                int r = sgcl::detail::fill_entry(*table, e, p, [&](void* v, const ValueOps* eo) -> bool {
                    try {
                        viewed(v, eo, table, &e, entry_view(table, &e), field.type, depth + 1, _call_form);
                        return true;
                    } catch (const Fail& fl) {
                        failure = fl;
                        return false;
                    }
                }, refused);
                _rethrow();
                if (r == sgcl::detail::SetRefused) fail(errc::invalid_value, _c, field.name.str() + ": " + (refused.empty() ? std::string("the value was refused") : refused));
            }

            // An element of a container, or a map's value
            template<bool Viewed>
            SGCL_INLINE_HOT void _item(void* e, const ValueOps* eo, const MapperTable* view, uint32_t node, uint32_t depth) {
                if constexpr (Viewed) {
                    viewed(e, eo, nullptr, nullptr, view, node, depth, _call_form);
                } else {
                    value<false>(e, eo, nullptr, nullptr, nullptr, node, depth);
                }
            }

            struct Items {
                TypedDecoder* self;
                const AvroNode* n;
                const ValueOps* eo;
                const MapperTable* view;   // the entry's view, over the elements' values
                uint32_t depth;
                uint64_t seen;   // the steps' count of the program's code when the last element was checked
                bool foreign;    // a program's own container: its operations its code
                bool key_code;   // a map whose key's text is its type's from_text (or a program's own map)
            };

            // After an element read apart: the places above found good when
            // the program's code ran since the last check
            SGCL_INLINE_HOT void _after_code(uint64_t& seen) {
                if (_steps.code != seen) [[unlikely]] {
                    _stays();
                    seen = _steps.code;
                }
            }

            struct Block {
                uint64_t left;
                uint64_t total;
            };

            // Whether another item of the innermost array or map comes: its blocks read as they end
            bool _more_item(const AvroNode* n) {
                Block& b = _blocks.back();
                if (b.left == 0) {
                    uint64_t count = block_count(_c);
                    if (count == 0) {
                        return false;
                    }
                    check_count(_c, count, _s.nodes[n->children[0]].min_size + (n->type == AvroType::map ? 1 : 0), _s.nodes[n->children[0]].walk, b.total, _o, _budget);
                    b.left = count;
                }
                --b.left;
                return true;
            }

            void _rethrow() {
                if (failure) {
                    Fail f = *failure;
                    failure.reset();
                    throw f;
                }
            }

            const Schema& _s;
            Cursor& _c;
            const avro_options& _o;
            CallView _call;
            bool _call_form;   // the call's view has a value form (form_of may find it over any value of its type)
            Budget _budget;
            WorkTaken _taken;   // after _budget: it reads it when the decoder ends
            uint32_t _max_depth;   // avro_options::max_depth, held to the typed walk's MaxTypedDepth
            OpenSteps _steps;
            std::vector<Block> _blocks;
            ScratchLists _lists;
            StackNet _net;
        };

        // ---- a type's schema, from its view

        std::string avro_name_of(const char* type) {
            std::string_view t = type;
            size_t lt = t.find('<');
            if (lt != std::string_view::npos) {
                t = t.substr(0, lt);
            }
            size_t colon = t.rfind("::");
            if (colon != std::string_view::npos) {
                t = t.substr(colon + 2);
            }
            std::string out;
            for (char c : t) {
                bool ok = (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '_' || (!out.empty() && c >= '0' && c <= '9');
                out += ok ? c : '_';
            }
            return out.empty() ? std::string("record") : out;
        }

        std::string quoted(std::string_view s) {
            return "\"" + std::string(s) + "\"";
        }

        class SchemaOf {
        public:
            explicit SchemaOf(CallView call) noexcept
            : _call(call) {
            }

            // The JSON of a value's type (p a probe of it: a default value)
            std::string type(void* p, const ValueOps* o, const MapperTable* t, const MapperEntry* f, const MapperTable* view, const std::string& name, uint32_t depth) {
                if (depth > 64) {
                    throw std::invalid_argument("avro_schema::of: types nested past 64 levels");
                }
                if (may_form(view, _call) && o->kind != ValueKind::optional && o->kind != ValueKind::pointer) [[unlikely]] {
                    if (const sgcl::detail::MapperAccessor* a = form_of(view, _call, o, false)) {
                        return _form(p, o, *a, name, depth);
                    }
                }
                if (is_datetime(o)) {
                    return "{\"type\":\"long\",\"logicalType\":\"timestamp-micros\"}";
                }
                switch (o->kind) {
                    case ValueKind::boolean: return "\"boolean\"";
                    case ValueKind::signed_integer: return o->size <= 4 ? "\"int\"" : "\"long\"";
                    case ValueKind::unsigned_integer: return o->size <= 2 ? "\"int\"" : "\"long\"";
                    case ValueKind::floating: return o->size == 4 ? "\"float\"" : "\"double\"";
                    case ValueKind::string:
                    case ValueKind::text: return "\"string\"";
                    case ValueKind::enumeration: {
                        if (t && f && f->names_count) {
                            std::string s = "{\"type\":\"enum\",\"name\":" + quoted(name) + ",\"symbols\":[";
                            for (uint32_t i = 0; i < f->names_count; ++i) {
                                s += (i ? "," : "") + quoted(t->names[f->names_from + i]);
                            }
                            return s + "]}";
                        }
                        // as its underlying type: a long where an int cannot
                        // hold every value (an unsigned 32-bit type, the
                        // 64-bit ones; DESIGN 1565, round 4)
                        return o->size == 8 || (o->size == 4 && avro_enum_unsigned(o)) ? "\"long\"" : "\"int\"";
                    }
                    case ValueKind::optional:
                    case ValueKind::pointer: {
                        void* inner = o->emplace(p);
// rules-lint: ok 64 levels of the program's type, refused at type()'s entry (the types, not the data, nest; a record met inside itself is its name); 64 levels on a 128 KB stack: EncodingRecursionRows.AvroSchemaOfAType64LevelsDeep
                        std::string s = "[\"null\"," + type(inner, o->inner(), t, f, view, name, depth + 1) + "]";
                        o->reset(p);
                        return s;
                    }
                    case ValueKind::sequence:
                    case ValueKind::set:
                    case ValueKind::fixed: {
                        if (o->bytes) {
                            return o->kind == ValueKind::fixed ? "{\"type\":\"fixed\",\"name\":" + quoted(name) + ",\"size\":" + std::to_string(o->fixed_count) + "}" : "\"bytes\"";
                        }
                        if (o->kind == ValueKind::fixed) {
                            const ValueOps* eo = nullptr;
                            void* e = o->element(p, 0, &eo);
// rules-lint: ok 64 levels of the program's type, refused at type()'s entry (the types, not the data, nest; a record met inside itself is its name); 64 levels on a 128 KB stack: EncodingRecursionRows.AvroSchemaOfAType64LevelsDeep
                            return "{\"type\":\"array\",\"items\":" + type(e, eo, nullptr, nullptr, view, name + "_item", depth + 1) + "}";
                        }
                        // one default element made in the probe, its type read where it lies
                        Probe probe{this, o->inner(), view, name + "_item", depth + 1};
                        o->read_elements(p, &probe, [](void* c) -> bool { return !static_cast<Probe*>(c)->done; }, &Probe::read, nullptr /* no test: a scratch value the schema made for this probe alone, no place of the program's held across the call (DESIGN 1568) */);
                        probe.rethrow();
                        return "{\"type\":\"array\",\"items\":" + probe.result + "}";
                    }
                    case ValueKind::map: {
                        Probe probe{this, o->inner(), view, name + "_value", depth + 1};
                        o->read_entries(p, &probe, [](void* c, std::string_view& key) -> bool {
                            if (static_cast<Probe*>(c)->done) return false;
                            key = "k";
                            return true;
                        }, &Probe::read);
                        probe.rethrow();
                        return "{\"type\":\"map\",\"values\":" + probe.result + "}";
                    }
                    case ValueKind::record: {
                        const MapperTable* table = table_for(p, o, view, _call, fills_list(o, view, _call) ? _lists.at(depth) : nullptr);
                        if (!table) {
                            throw std::invalid_argument(std::string("avro_schema::of: a type with no view: ") + o->type);
                        }
                        std::string rname = depth == 0 && !_root.empty() ? _root : avro_name_of(o->type);
                        // a record met again inside itself: its name
                        for (auto& [ops, n] : _open) {
                            if (sgcl::detail::same_ops(ops, o)) {
                                return quoted(n);
                            }
                        }
                        for (auto& n : _names) {
                            if (n == rname) {
                                rname += "_" + std::to_string(_names.size());
                            }
                        }
                        _names.push_back(rname);
                        _open.push_back({o, rname});
                        std::string s = "{\"type\":\"record\",\"name\":" + quoted(rname) + ",\"fields\":[";
                        bool first = true;
                        for (const auto& e : *table) {
                            if (e.flags & sgcl::detail::NoGet) {
                                continue;
                            }
                            std::string field(e.name);
                            for (auto& c : field) {
                                if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_')) {
                                    c = '_';
                                }
                            }
                            std::string ft;
// rules-lint: ok 64 levels of the program's type, refused at type()'s entry (the types, not the data, nest; a record met inside itself is its name); 64 levels on a 128 KB stack: EncodingRecursionRows.AvroSchemaOfAType64LevelsDeep
                            sgcl::detail::emit_entry(*table, e, p, [&](const void* v, const ValueOps* eo) {
// rules-lint: ok 64 levels of the program's type, refused at type()'s entry (the types, not the data, nest; a record met inside itself is its name); 64 levels on a 128 KB stack: EncodingRecursionRows.AvroSchemaOfAType64LevelsDeep
                                ft = type(const_cast<void*>(v), eo, table, &e, entry_view(table, &e), field, depth + 1);
                                return true;
                            });
                            s += (first ? "" : ",") + std::string("{\"name\":") + quoted(field) + ",\"type\":" + ft + "}";
                            first = false;
                        }
                        _open.pop_back();
                        return s + "]}";
                    }
                    default:
                        throw std::invalid_argument("avro_schema::of: " + name + ": " + o->name + " has no Avro type (a variant, a tuple, a json)");
                }
            }

            std::string _root;

        private:
            // The type of what a value form's getter gives, as a level of its
            // own (64 at most, as json_schema::of counts a value form), the
            // getter run on the probe; a record met inside the form's value
            // is a record of its own (its name the type's, the call's root
            // name naming nothing there)
            SGCL_NOINLINE std::string _form(void* p, const ValueOps* o, const sgcl::detail::MapperAccessor& a, const std::string& name, uint32_t depth) {
                std::string out;
                FormScope plain(_call, o);
                sgcl::detail::emit_value_form(a, p, [&](const void* v, const ValueOps* vo) {
// 64 levels of the program's type, refused at type()'s entry (a value form a level of its own; a record met inside itself is its name); EncodingRecursionRows.AvroSchemaOfAType64LevelsDeep, AvroSchemaOfFormsAtTheLimit
                    out = type(const_cast<void*>(v), vo, nullptr, nullptr, nullptr, name, depth + 1);
                    return true;
                });
                return out;
            }

            // A container's one element made for its type to be read
            struct Probe {
                SchemaOf* self;
                const ValueOps* eo;
                const MapperTable* view;   // the entry's view, over the elements' values
                std::string name;
                uint32_t depth;
                bool done = false;
                std::string result;
                std::exception_ptr error;

                static bool read(void* c, void* e) {
                    auto& x = *static_cast<Probe*>(c);
                    x.done = true;
                    try {
                        x.result = x.self->type(e, x.eo, nullptr, nullptr, x.view, x.name, x.depth);
                    } catch (...) {
                        x.error = std::current_exception();
                        return false;
                    }
                    return true;
                }

                void rethrow() {
                    if (error) {
                        std::rethrow_exception(error);
                    }
                    if (!done) {
                        throw std::invalid_argument("avro_schema::of: " + name + ": a container whose elements cannot be made");
                    }
                }
            };

            CallView _call;
            std::vector<std::pair<const ValueOps*, std::string>> _open;
            std::vector<std::string> _names;
            ScratchLists _lists;
        };

        error to_error(const Fail& f) {
            return error(f.code, f.offset, string(f.why));
        }
    }

    vector<byte> avro_encode_value(const void* value, const ValueOps* ops, CallView view, const avro_schema& s) {
        if (!s) {
            throw std::invalid_argument("avro::encode: an empty schema");
        }
        const Schema& d = AvroSchemaData::of(s);
        TypedEncoder e(d, view);
        e.viewed(value, ops, nullptr, nullptr, nullptr, d.root, nullptr, 0, view.table && view.table->value_form);
        const byte* p = reinterpret_cast<const byte*>(e.out.data());
        return vector<byte>(p, p + e.out.size());
    }

    // A resolution's plan kept from one datum to the next (a container's records)
    struct AvroPlan {
        avro_schema writer;
        avro_schema reader;
        KeptPlanner plan;   // its lists managed, as this state (BasicPlanner)

        AvroPlan(const avro_schema& w, const avro_schema& r) noexcept
        : writer(w), reader(r), plan(AvroSchemaData::of(w), AvroSchemaData::of(r)) {
        }
    };

    tracked_ptr<AvroPlan> avro_plan(const avro_schema& writer, const avro_schema& reader) {
        if (!writer || !reader) {
            return {};
        }
        return make_tracked<AvroPlan>(writer, reader);
    }

    expected<size_t, error> avro_decode_prefix(void* value, const ValueOps* ops, CallView view, span<const byte> data, const avro_schema& writer,
                                               const avro_schema* reader, const avro_options& o, AvroPlan* plan, AvroWork* work) {
        if (!writer || (reader && !*reader)) {
            return unexpected<error>(error(errc::invalid_value, 0, string("avro::decode: an empty schema")));
        }
        const uint8_t* p = reinterpret_cast<const uint8_t*>(data.data());
        Cursor c{p, p, p + data.size()};
        try {
            const Schema* s = &AvroSchemaData::of(writer);
            if (reader) {
                const Schema& rs = AvroSchemaData::of(*reader);
                std::string resolved;
                if (plan && &plan->plan.writer() == s && &plan->plan.reader() == &rs) {
                    resolved = resolve(plan->plan, c, o, work);
                } else {
                    Planner once(*s, rs);
                    resolved = resolve(once, c, o, work);
                }
                s = &rs;
                const uint8_t* r = reinterpret_cast<const uint8_t*>(resolved.data());
                Cursor rc{r, r, r + resolved.size()};
                TypedDecoder d(*s, rc, o, view);
                d.start();
                d.viewed(value, ops, nullptr, nullptr, nullptr, s->root, 0, view.table && view.table->value_form);
                return size_t(c.p - c.begin);
            }
            TypedDecoder d(*s, c, o, view, work);
            d.start();
            d.viewed(value, ops, nullptr, nullptr, nullptr, s->root, 0, view.table && view.table->value_form);
        } catch (const Fail& f) {
            return unexpected<error>(to_error(f));
        }
        return size_t(c.p - c.begin);
    }

    expected<void, error> avro_decode_value(void* value, const ValueOps* ops, CallView view, span<const byte> data, const avro_schema& writer,
                                            const avro_schema* reader, const avro_options& o) {
        auto n = avro_decode_prefix(value, ops, view, data, writer, reader, o);
        if (!n) {
            return unexpected<error>(n.error());
        }
        if (*n != data.size()) {
            return unexpected<error>(error(errc::syntax, *n, string("bytes past the datum")));
        }
        return {};
    }

    expected<pair<json, size_t>, error> avro_json_prefix(span<const byte> data, const avro_schema& writer, const avro_options& o, AvroWork* work) {
        if (!writer) {
            return unexpected<error>(error(errc::invalid_value, 0, string("avro: an empty schema")));
        }
        const uint8_t* p = reinterpret_cast<const uint8_t*>(data.data());
        Cursor c{p, p, p + data.size()};
        try {
            const auto& d = AvroSchemaData::of(writer);
            json v = to_json(d, d.root, c, o, false, work);
            return pair<json, size_t>(v, size_t(c.p - c.begin));
        } catch (const Fail& f) {
            return unexpected<error>(to_error(f));
        }
    }

    avro_schema avro_schema_of(const void* probe, const ValueOps* ops, CallView view, std::string_view name) {
        SchemaOf s(view);
        s._root = std::string(name);
        std::string text = s.type(const_cast<void*>(probe), ops, nullptr, nullptr, nullptr, name.empty() ? std::string("value") : std::string(name), 0);
        auto parsed = avro_parse(string(text));
        if (!parsed) {
            throw std::invalid_argument("avro_schema::of: " + std::string(parsed.error().message().as_string_view()));
        }
        return *parsed;
    }

    namespace {
        // A default of a type that holds no other (a union's value of one, of
        // the plain form), encoded at once: false for any other, or for a value
        // that does not fit (from_json then encodes it, or says why not)
        bool scalar_default(const Schema& s, uint32_t node, const json& v, std::string& out) {
            const AvroNode* n = &s.nodes[node];
            int64_t branch = -1;
            if (n->type == AvroType::union_) {
                branch = plain_branch(s, *n, v);
                if (branch < 0) {
                    return false;
                }
                n = &s.nodes[n->children[size_t(branch)]];
            }
            std::string raw;
            int64_t number = 0;
            double real = 0;
            switch (n->type) {
                case AvroType::null:
                    if (!v.is_null()) return false;
                    break;
                case AvroType::boolean:
                    if (!encoding::detail::boolean_of(v)) return false;
                    break;
                case AvroType::int_:
                case AvroType::long_: {
                    auto x = encoding::detail::number_int(v);
                    if (!x || (n->type == AvroType::int_ && (*x < INT32_MIN || *x > INT32_MAX))) return false;
                    number = *x;
                    break;
                }
                case AvroType::float_:
                case AvroType::double_:
                    if (!real_of(v, real)) return false;
                    break;
                case AvroType::string: {
                    auto x = encoding::detail::string_of(v);
                    if (!x) return false;
                    raw.assign(x->as_string_view());
                    break;
                }
                case AvroType::bytes:
                case AvroType::fixed: {
                    auto x = encoding::detail::string_of(v);
                    if (!x || !from_latin1(x->as_string_view(), raw) || (n->type == AvroType::fixed && raw.size() != n->size)) return false;
                    break;
                }
                case AvroType::enum_: {
                    auto x = encoding::detail::string_of(v);
                    number = x ? avro_symbol(*n, x->as_string_view()) : -1;
                    if (number < 0) return false;
                    break;
                }
                default:
                    return false;
            }
            if (branch >= 0) {
                put_long(out, branch);
            }
            switch (n->type) {
                case AvroType::boolean: out += char(v.as_bool(false) ? 1 : 0); break;
                case AvroType::int_: case AvroType::long_: case AvroType::enum_: put_long(out, number); break;
                case AvroType::float_: put_float(out, float(real)); break;
                case AvroType::double_: put_double(out, real); break;
                case AvroType::string: case AvroType::bytes: put_bytes(out, raw); break;
                case AvroType::fixed: out += raw; break;
                default: break;
            }
            return true;
        }
    }

    bool avro_encode_defaults(AvroSchemaData& d, const std::vector<AvroDefault>& defaults, const vector<json>& values) {
        // first each default of a type that holds no other (most are: null,
        // a number, a text), with no bookkeeping
        const uint64_t limit = 16 * uint64_t(d.text.size()) + 4096;
        uint64_t work = 0;
        bool rest = false;
        for (size_t k = 0; k < defaults.size(); ++k) {
            AvroField& field = d.nodes[defaults[k].node].fields[defaults[k].field];
            std::string out;
            if (scalar_default(d, field.type, values[k], out)) {
                work += 1 + out.size();
                field.default_bin = std::move(out);
            } else {
                field.default_fault = UINT32_MAX;   // to encode below
                rest = true;
            }
        }
        if (work > limit) {
            return false;
        }
        if (!rest) {
            return true;
        }
        DefaultWork w;
        w.base.resize(d.nodes.size());
        uint32_t total = 0;
        for (size_t i = 0; i < d.nodes.size(); ++i) {
            w.base[i] = total;
            total += uint32_t(d.nodes[i].fields.size());
        }
        w.fields.resize(total);
        for (size_t k = 0; k < defaults.size(); ++k) {
            auto& f = w.fields[w.base[defaults[k].node] + defaults[k].field];
            f.value = uint32_t(k);
            f.node = defaults[k].node;
            f.index = defaults[k].field;
            // encoded above: done
            AvroField& field = d.nodes[f.node].fields[f.index];
            f.state = field.default_fault == UINT32_MAX ? 0 : 2;
            field.default_fault = 0;
        }
        w.work = work;
        w.limit = limit;
        std::vector<uint32_t> stack;   // the defaults being encoded, each needed by the one below it
        // the last first: a record's own fields are mostly defined after the
        // field it types (inside it), so a default made of them finds them done
        for (size_t k = defaults.size(); k-- > 0;) {
            const uint32_t id0 = w.base[defaults[k].node] + defaults[k].field;
            if (w.fields[id0].state) {
                continue;
            }
            w.fields[id0].state = 1;
            stack.push_back(id0);
            while (!stack.empty()) {
                const uint32_t id = stack.back();
                AvroField& field = d.nodes[w.fields[id].node].fields[w.fields[id].index];
                std::string out;
                try {
                    uint32_t need = from_json(d, field.type, values[w.fields[id].value], out, &w);
                    if (need != UINT32_MAX) {
                        // the default needed encoded first, then this one again
                        w.fields[need].state = 1;
                        stack.push_back(need);
                        continue;
                    }
                    w.work += 1 + out.size();
                    if (w.work > w.limit) {
                        return false;
                    }
                    field.default_bin = std::move(out);
                } catch (const Mismatch& m) {
                    d.faults.push_back(AvroFault{m.path, m.why});
                    field.default_fault = uint32_t(d.faults.size());
                } catch (const DefaultsTooLarge&) {
                    return false;
                }
                w.fields[id].state = 2;
                stack.pop_back();
            }
        }
        return true;
    }
}


namespace sgcl::inline v1::encoding {
    namespace {
        detail::Cursor cursor_of(span<const byte> data) noexcept {
            const uint8_t* p = reinterpret_cast<const uint8_t*>(data.data());
            return detail::Cursor{p, p, p + data.size()};
        }
    }

    expected<vector<byte>, error> avro::encode_json(const json& value, const avro_schema& s) {
        if (!s) {
            return unexpected<error>(error(errc::invalid_value, 0, string("avro: an empty schema")));
        }
        const auto& d = detail::AvroSchemaData::of(s);
        std::string out;
        try {
            detail::from_json(d, d.root, value, out);
        } catch (const detail::Mismatch& m) {
            error e(errc::type_mismatch, 0, string(m.why));
            e.set_path(string(m.path));
            return unexpected<error>(e);
        }
        const byte* p = reinterpret_cast<const byte*>(out.data());
        return vector<byte>(p, p + out.size());
    }

    expected<json, error> avro::decode_json(span<const byte> data, const avro_schema& writer, const avro_options& o) {
        if (!writer) {
            return unexpected<error>(error(errc::invalid_value, 0, string("avro: an empty schema")));
        }
        auto c = cursor_of(data);
        try {
            const auto& d = detail::AvroSchemaData::of(writer);
            json v = detail::to_json(d, d.root, c, o, false);
            if (c.p != c.end) {
                detail::fail(errc::syntax, c, "bytes past the datum");
            }
            return v;
        } catch (const detail::Fail& f) {
            return unexpected<error>(error(f.code, f.offset, string(f.why)));
        }
    }

    expected<json, error> avro::decode_json(span<const byte> data, const avro_schema& writer, const avro_schema& reader, const avro_options& o) {
        if (!writer || !reader) {
            return unexpected<error>(error(errc::invalid_value, 0, string("avro: an empty schema")));
        }
        auto c = cursor_of(data);
        try {
            const auto& w = detail::AvroSchemaData::of(writer);
            const auto& r = detail::AvroSchemaData::of(reader);
            detail::Planner plan(w, r);
            std::string resolved = detail::resolve(plan, c, o);
            if (c.p != c.end) {
                detail::fail(errc::syntax, c, "bytes past the datum");
            }
            const uint8_t* p = reinterpret_cast<const uint8_t*>(resolved.data());
            detail::Cursor rc{p, p, p + resolved.size()};
            return detail::to_json(r, r.root, rc, o, false);
        } catch (const detail::Fail& f) {
            return unexpected<error>(error(f.code, f.offset, string(f.why)));
        }
    }

    expected<string, error> avro::to_json_text(span<const byte> data, const avro_schema& writer) {
        auto j = decode_json(data, writer);
        if (!j) {
            return unexpected<error>(j.error());
        }
        return j->to_string();
    }

    vector<byte> avro::single_object(span<const byte> datum, const avro_schema& s) {
        vector<byte> out;
        out.reserve(10 + datum.size());
        out.push_back(byte{0xC3});
        out.push_back(byte{0x01});
        uint64_t f = s.fingerprint();
        for (int i = 0; i < 8; ++i) {
            out.push_back(byte(uint8_t(f >> (8 * i))));
        }
        out.insert(out.end(), datum.begin(), datum.end());
        return out;
    }

    expected<pair<uint64_t, slice<const byte>>, error> avro::split_single_object(const slice<const byte>& message) noexcept {
        if (message.size() < 10) {
            return unexpected<error>(error(errc::unexpected_end, message.size(), string("avro: a single object shorter than its 10 bytes of header")));
        }
        const uint8_t* p = reinterpret_cast<const uint8_t*>(message.data());
        if (p[0] != 0xC3 || p[1] != 0x01) {
            return unexpected<error>(error(errc::syntax, 0, string("avro: not a single object (C3 01 expected)")));
        }
        uint64_t f = 0;
        for (int i = 7; i >= 0; --i) {
            f = f << 8 | p[2 + i];
        }
        return pair<uint64_t, slice<const byte>>(f, message.subslice(10));
    }

    expected<void, string> avro::can_read(const avro_schema& reader, const avro_schema& writer) {
        if (!reader || !writer) {
            return unexpected<string>(string("an empty schema"));
        }
        std::string why = detail::unreadable(detail::AvroSchemaData::of(reader), detail::AvroSchemaData::of(writer));
        if (!why.empty()) {
            return unexpected<string>(string(why));
        }
        return {};
    }
}
