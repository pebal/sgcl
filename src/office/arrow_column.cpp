//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The bodies of arrow_column and record_batch (sgcl/office/arrow.h): a
// column's values read where its buffers lie, each read checked against
// the buffer it reads (the batch's checks hold them already; a reader
// without the full offset pass is held here: a value whose offsets
// decrease reads as empty). Corrupt input is an error value (column(i),
// texts(), to_json); an exception is the caller's mistake alone (a row
// past the column, a column of another type)
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>
#include <sgcl/core/expected.h>
#include <sgcl/core/string.h>
#include <sgcl/core/tracked_ptr.h>
#include <sgcl/core/vector.h>
#include <sgcl/encoding/json.h>
#include <sgcl/io/detail/bind.h>
#include <sgcl/office/arrow.h>
#include <sgcl/office/error.h>
#include <src/office/arrow_state.h>
#include <sgcl/encoding/base64.h>
#include <src/office/detail/package.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::office {
    namespace {
        using detail::ArrowBuf;
        using detail::ArrowNode;
        using detail::BatchData;

        const ArrowNode& node_of(const detail::ArrowAccessData& s) noexcept {
            return s.batch->nodes[s.node];
        }

        // to_json's bound on the parts of a value: 64 a byte its batch holds, 4096 at least (RULES §5
        // "The group rules": a bound from what the input holds; the figure changes only by a DESIGN entry)
        constexpr uint64_t ToJsonPartsPerByte = 64;
        constexpr uint64_t ToJsonFloor = 4096;
        // and on the bytes its leaves make (a text's length, a binary's base64, a decimal's text): 64 a
        // byte the batch holds, 64 KiB at least (review R2: a part is no bound in bytes, a dictionary's
        // one string of 1 MiB referenced 400 times made 417 MB of a 1082-byte file)
        constexpr uint64_t ToJsonBytesPerByte = 64;
        constexpr uint64_t ToJsonBytesFloor = uint64_t(64) << 10;

        // An empty handle's operation: the logic_error at the call (DESIGN 782)
        constexpr const char* ColumnName = "office::arrow_column";
        constexpr const char* BatchName = "office::record_batch";

        [[noreturn]] SGCL_COLD void past(const char* what) {
            throw std::out_of_range(what);
        }

        template<class T>
        T load(const ArrowBuf& b, uint64_t i) {
            if ((i + 1) * sizeof(T) > b.n) [[unlikely]] {
                past("sgcl::office::arrow_column: a value past its buffer");
            }
            T v;
            std::memcpy(&v, b.p + i * sizeof(T), sizeof(T));
            return v;
        }

        [[noreturn]] void wrong(const char* what, const arrow_field& f) {
            throw std::invalid_argument(std::string("sgcl::office::arrow_column::") + what + ": a column of another type (" + std::string(f.name.as_string_view()) + ")");
        }

        // A per-value read's one cold call, both refusals behind it: an empty handle's logic_error,
        // a column of another type's invalid_argument (two calls on the hot path cost text(i) and
        // bytes(i) their frame: measured 5 % of text(i) a value)
        [[noreturn]] SGCL_COLD SGCL_NOINLINE void refused(const detail::ArrowAccessData* s, const char* what) {
            if (!s) {
                io::detail::used_empty(ColumnName);
            }
            wrong(what, *node_of(*s).field);
        }

        template<class T>
        span<const T> values(const detail::ArrowAccessData& s, std::initializer_list<arrow_type> types, bool index, const char* what) {
            const ArrowNode& n = node_of(s);
            const arrow_field& f = *n.field;
            arrow_type t = f.dictionary && index ? f.index_type : f.type;
            bool ok = false;
            for (auto x : types) {
                ok = ok || (x == t && (!f.dictionary || index));
            }
            if (!ok || (f.dictionary && !index)) {
                wrong(what, f);
            }
            return span<const T>(reinterpret_cast<const T*>(n.b1.p), size_t(n.length));
        }

        // A value whose offsets decrease or leave the data (a batch read
        // without validate_offsets): none. Out of line, so that the read of
        // a good one is not made a select of both (+3 instructions a value)
        SGCL_NOINLINE SGCL_COLD std::string_view no_value() noexcept {
            return {};
        }

        void check_row(const ArrowNode& n, uint64_t i) {
            if (i >= n.length) [[unlikely]] {
                past("sgcl::office::arrow_column: a row past the column");
            }
        }

        // A string's or binary's bytes at row i (offsets that decrease or
        // leave the data, which only a batch read without validate_offsets
        // can hold: none)
        std::string_view raw(const ArrowNode& n, uint64_t i) {
            const arrow_field& f = *n.field;
            check_row(n, i);
            switch (f.type) {
                case arrow_type::utf8: case arrow_type::binary: {
                    // both offsets with one check (the per-element path: no
                    // second bound, the throws out of line)
                    if ((i + 2) * sizeof(int32_t) > n.b1.n) [[unlikely]] {
                        past("sgcl::office::arrow_column: a value past its buffer");
                    }
                    int32_t ab[2];
                    std::memcpy(ab, n.b1.p + i * sizeof(int32_t), sizeof ab);
                    if (ab[0] < 0 || ab[1] < ab[0] || uint64_t(ab[1]) > n.b2.n) [[unlikely]] {
                        return no_value();
                    }
                    return std::string_view(reinterpret_cast<const char*>(n.b2.p) + ab[0], size_t(ab[1] - ab[0]));
                }
                case arrow_type::large_utf8: case arrow_type::large_binary: {
                    int64_t a = load<int64_t>(n.b1, i), b = load<int64_t>(n.b1, i + 1);
                    if (a < 0 || b < a || uint64_t(b) > n.b2.n) [[unlikely]] {
                        return no_value();
                    }
                    return std::string_view(reinterpret_cast<const char*>(n.b2.p) + a, size_t(b - a));
                }
                case arrow_type::utf8_view: case arrow_type::binary_view: {
                    int32_t len = load<int32_t>(n.b1, i * 4);
                    if (len <= 12) {
                        return std::string_view(reinterpret_cast<const char*>(n.b1.p) + i * 16 + 4, size_t(std::max(len, 0)));
                    }
                    int32_t buf = load<int32_t>(n.b1, i * 4 + 2), off = load<int32_t>(n.b1, i * 4 + 3);
                    if (buf < 0 || size_t(buf) >= n.variadic.size() || off < 0 || uint64_t(off) + uint64_t(len) > n.variadic[size_t(buf)].n) {
                        throw std::out_of_range("sgcl::office::arrow_column: a view past its data");
                    }
                    return std::string_view(reinterpret_cast<const char*>(n.variadic[size_t(buf)].p) + off, size_t(len));
                }
                default: {
                    // fixed_size_binary may be 0 bytes wide (pyarrow's binary(0)): every value the empty one
                    uint32_t w = detail::arrow_width(f);
                    if (f.dictionary || (!w && f.type != arrow_type::fixed_size_binary)) {
                        wrong("bytes", f);
                    }
                    if ((i + 1) * w > n.b1.n) throw std::out_of_range("sgcl::office::arrow_column: a value past its buffer");
                    return std::string_view(reinterpret_cast<const char*>(n.b1.p) + i * w, w);
                }
            }
        }

        // A decimal's two's complement little-endian value as its text at the scale
        std::string decimal_text(std::string_view le, int32_t scale) {
            std::vector<uint8_t> mag(le.rbegin(), le.rend());   // big-endian
            bool negative = !mag.empty() && (mag[0] & 0x80);
            if (negative) {
                for (auto& x : mag) x = uint8_t(~x);
                for (size_t i = mag.size(); i-- > 0;) {
                    if (++mag[i] != 0) break;
                }
            }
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
            for (size_t i = limbs.empty() ? 0 : limbs.size() - 1; i-- > 0;) {
                std::string p = std::to_string(limbs[i]);
                digits += std::string(9 - p.size(), '0') + p;
            }
            bool sign = negative && digits != "0";
            if (scale > 76 || scale < -64) {
                // past what plain text should spell out (more places than a decimal256 has digits, more
                // zeros than 64): the scientific form, as the General Decimal Arithmetic's
                // to-scientific-string (Python's str(Decimal)) writes it, a few bytes whatever the scale
                // (office fix 3: a scale of 2^31 - 1 made a text of 2 GB a value; a scale under -64 lost
                // its zeros past 64)
                int64_t adjusted = -int64_t(scale) + int64_t(digits.size()) - 1;
                std::string out = sign ? "-" : "";
                out += digits[0];
                if (digits.size() > 1) {
                    out += '.';
                    out.append(digits, 1);
                }
                out += adjusted < 0 ? "E-" : "E+";
                out += std::to_string(adjusted < 0 ? -adjusted : adjusted);
                return out;
            }
            if (scale > 0) {
                if (digits.size() <= size_t(scale)) digits = std::string(size_t(scale) - digits.size() + 1, '0') + digits;
                digits.insert(digits.size() - size_t(scale), 1, '.');
            } else if (scale < 0) {
                digits += std::string(size_t(-scale), '0');
            }
            return (sign ? "-" : "") + digits;
        }

        double half_to_double(uint16_t h) noexcept {
            int e = (h >> 10) & 0x1F, m = h & 0x3FF;
            double v = e == 0 ? std::ldexp(m, -24) : e == 31 ? (m ? NAN : INFINITY) : std::ldexp(m + 1024, e - 25);
            return (h & 0x8000) ? -v : v;
        }

        int64_t int_at(const ArrowNode& n, arrow_type t, uint64_t i) {
            switch (t) {
                case arrow_type::int8: return load<int8_t>(n.b1, i);
                case arrow_type::uint8: return load<uint8_t>(n.b1, i);
                case arrow_type::int16: return load<int16_t>(n.b1, i);
                case arrow_type::uint16: return load<uint16_t>(n.b1, i);
                case arrow_type::int32: case arrow_type::date32: case arrow_type::time32: return load<int32_t>(n.b1, i);
                case arrow_type::uint32: return load<uint32_t>(n.b1, i);
                default: return load<int64_t>(n.b1, i);
            }
        }

        // The union's child of row i (SIZE_MAX for none), and the row in
        // it: a scan of a narrow union's ids (UnionScanBranches), the
        // schema's map of a wider one's, as the column's check reads them
        // (K1: a scan of all the ids a row was rows x branches; it also took
        // ids past the children, where the check did not)
        pair<size_t, uint64_t> union_place(const BatchData& d, const ArrowNode& n, uint64_t i) {
            const arrow_field& f = *n.field;
            const int8_t id = int8_t(load<uint8_t>(n.b1, i));
            const uint32_t limit = detail::arrow_union_limit(f);
            const int64_t branch = limit <= detail::UnionScanBranches ? detail::arrow_union_scan(f, limit, id)
                                   : d.schema                         ? d.schema->branch_of(n.branches, id)
                                                                      : -1;
            const size_t k = branch < 0 ? SIZE_MAX : size_t(branch);
            uint64_t row = f.type == arrow_type::dense_union ? uint64_t(load<int32_t>(n.b2, i)) : i;
            return {k, row};
        }
    }

    // ---- arrow_column

    const arrow_field& arrow_column::field() const {
        return *node_of(*io::detail::held(_s, ColumnName)).field;
    }

    uint64_t arrow_column::size() const {
        return node_of(*io::detail::held(_s, ColumnName)).length;
    }

    uint64_t arrow_column::null_count() const {
        return node_of(*io::detail::held(_s, ColumnName)).nulls;
    }

    bool arrow_column::is_null(uint64_t i) const {
        const ArrowNode& n = node_of(*io::detail::held(_s, ColumnName));
        if (i >= n.length) {
            return true;
        }
        const arrow_field& f = *n.field;
        if (f.type == arrow_type::null) {
            return true;
        }
        if (!f.dictionary && (f.type == arrow_type::sparse_union || f.type == arrow_type::dense_union)) {
            return false;   // a union's value is its branch's
        }
        return n.validity.n && !((n.validity.p[i / 8] >> (i % 8)) & 1);
    }

    span<const int8_t> arrow_column::int8s() const { return values<int8_t>(*io::detail::held(_s, ColumnName), {arrow_type::int8}, true, "int8s"); }
    span<const int16_t> arrow_column::int16s() const { return values<int16_t>(*io::detail::held(_s, ColumnName), {arrow_type::int16}, true, "int16s"); }
    span<const int32_t> arrow_column::int32s() const { return values<int32_t>(*io::detail::held(_s, ColumnName), {arrow_type::int32, arrow_type::date32, arrow_type::time32}, true, "int32s"); }
    span<const int64_t> arrow_column::int64s() const {
        return values<int64_t>(*io::detail::held(_s, ColumnName), {arrow_type::int64, arrow_type::date64, arrow_type::time64, arrow_type::timestamp, arrow_type::duration}, true, "int64s");
    }
    span<const uint8_t> arrow_column::uint8s() const { return values<uint8_t>(*io::detail::held(_s, ColumnName), {arrow_type::uint8}, true, "uint8s"); }
    span<const uint16_t> arrow_column::uint16s() const { return values<uint16_t>(*io::detail::held(_s, ColumnName), {arrow_type::uint16, arrow_type::float16}, true, "uint16s"); }
    span<const uint32_t> arrow_column::uint32s() const { return values<uint32_t>(*io::detail::held(_s, ColumnName), {arrow_type::uint32}, true, "uint32s"); }
    span<const uint64_t> arrow_column::uint64s() const { return values<uint64_t>(*io::detail::held(_s, ColumnName), {arrow_type::uint64}, true, "uint64s"); }
    span<const float> arrow_column::float32s() const { return values<float>(*io::detail::held(_s, ColumnName), {arrow_type::float32}, false, "float32s"); }
    span<const double> arrow_column::float64s() const { return values<double>(*io::detail::held(_s, ColumnName), {arrow_type::float64}, false, "float64s"); }

    bool arrow_column::boolean(uint64_t i) const {
        const ArrowNode& n = node_of(*io::detail::held(_s, ColumnName));
        if (n.field->type != arrow_type::boolean || n.field->dictionary) {
            wrong("boolean", *n.field);
        }
        check_row(n, i);
        return (n.b1.p[i / 8] >> (i % 8)) & 1;
    }

    string_view arrow_column::text(uint64_t i) const {
        if (_s) [[likely]] {
            const ArrowNode& n = node_of(*_s);
            arrow_type t = n.field->type;
            if (!n.field->dictionary && (t == arrow_type::utf8 || t == arrow_type::large_utf8 || t == arrow_type::utf8_view)) [[likely]] {
                return raw(n, i);
            }
        }
        refused(_s.get(), "text");
    }

    expected<arrow_texts, error> arrow_column::texts() const {
        const ArrowNode& n = node_of(*io::detail::held(_s, ColumnName));
        arrow_type t = n.field->type;
        if (n.field->dictionary || (t != arrow_type::utf8 && t != arrow_type::large_utf8)) {
            wrong("texts", *n.field);
        }
        return _texts();
    }

    expected<arrow_binaries, error> arrow_column::binaries() const {
        const ArrowNode& n = node_of(*io::detail::held(_s, ColumnName));
        arrow_type t = n.field->type;
        if (n.field->dictionary || (t != arrow_type::binary && t != arrow_type::large_binary)) {
            wrong("binaries", *n.field);
        }
        auto v = _texts();
        if (!v) {
            return unexpected<error>(v.error());
        }
        arrow_binaries b;
        b._texts = *v;
        return b;
    }

    expected<arrow_texts, error> arrow_column::_texts() const {
        const ArrowNode& n = node_of(*io::detail::held(_s, ColumnName));
        // the offsets' sizes, first and last were checked when the batch was read; their order when the
        // column was taken, unless the reader was told not to (then here, whole)
        if (!_s->batch->full_offsets && !detail::arrow_offsets_ordered(n)) [[unlikely]] {
            return unexpected<error>(detail::arrow_error(error::reason::corrupt, "batch", std::string(n.field->name.as_string_view()) + ": a string column's offsets that decrease"));
        }
        arrow_texts v;
        v._batch = _s->batch;
        v._large = n.field->type == arrow_type::large_utf8 || n.field->type == arrow_type::large_binary;
        v._size = n.length;
        static const uint8_t zero[8] = {};
        v._offsets = n.length ? n.b1.p : zero;   // no rows: no offsets read
        v._data = reinterpret_cast<const char*>(n.b2.p);
        return v;
    }

    span<const byte> arrow_column::bytes(uint64_t i) const {
        if (_s) [[likely]] {
            const ArrowNode& n = node_of(*_s);
            if (!n.field->dictionary) [[likely]] {
                auto v = raw(n, i);
                return span<const byte>(reinterpret_cast<const byte*>(v.data()), v.size());
            }
        }
        refused(_s.get(), "bytes");
    }

    size_t arrow_column::child_count() const {
        return node_of(*io::detail::held(_s, ColumnName)).children.size();
    }

    arrow_column arrow_column::child(size_t i) const {
        const ArrowNode& n = node_of(*io::detail::held(_s, ColumnName));
        if (i >= n.children.size()) {
            throw std::out_of_range("sgcl::office::arrow_column::child: no such child");
        }
        return detail::ArrowAccess::column(_s->batch, n.children[i]);
    }

    pair<uint64_t, uint64_t> arrow_column::range(uint64_t i) const {
        const ArrowNode& n = node_of(*io::detail::held(_s, ColumnName));
        const arrow_field& f = *n.field;
        check_row(n, i);
        uint64_t limit = n.children.empty() ? 0 : _s->batch->nodes[n.children[0]].length;
        int64_t a = 0, b = 0;
        switch (f.dictionary ? arrow_type::null : f.type) {
            case arrow_type::list: case arrow_type::map: a = load<int32_t>(n.b1, i); b = load<int32_t>(n.b1, i + 1); break;
            case arrow_type::large_list: a = load<int64_t>(n.b1, i); b = load<int64_t>(n.b1, i + 1); break;
            case arrow_type::list_view: a = load<int32_t>(n.b1, i); b = a + load<int32_t>(n.b2, i); break;
            case arrow_type::large_list_view: {
                // a null slot's offset and size were never checked (the column check reads valid slots
                // alone): any two int64s, added only when the sum fits (else b < a: no items below)
                a = load<int64_t>(n.b1, i);
                int64_t size = load<int64_t>(n.b2, i);
                b = a >= 0 && size >= 0 && size <= INT64_MAX - a ? a + size : -1;
                break;
            }
            case arrow_type::fixed_size_list: a = int64_t(i) * f.list_size; b = a + f.list_size; break;
            default: wrong("range", f);
        }
        if (a < 0 || b < a || uint64_t(b) > limit) [[unlikely]] {
            return {0, 0};   // a batch read without validate_offsets, or a list view's null slot: no items
        }
        return {uint64_t(a), uint64_t(b)};
    }

    arrow_column arrow_column::dictionary() const {
        const ArrowNode& n = node_of(*io::detail::held(_s, ColumnName));
        if (!n.field->dictionary || !_s->batch->dictionary(n.dictionary)) {
            wrong("dictionary", *n.field);
        }
        const auto& d = _s->batch->dictionary_ptr(n.dictionary);
        return detail::ArrowAccess::column(d, d->roots[0]);
    }

    expected<encoding::json, error> arrow_column::to_json(uint64_t i) const {
        using encoding::json;
        check_row(node_of(*io::detail::held(_s, ColumnName)), i);   // the caller's: a row past the column
        // nested values by an explicit stack: (node, row) to make, and the builders open
        struct Step {
            tracked_ptr<const BatchData> batch;
            uint32_t node;
            uint64_t row;
            int kind;          // 0 a value to make; 1 an array's builder to close; 2 an object's
            size_t members;    // an object's: its keys' count, the values taken from the made ones
        };
        vector<Step> stack;
        vector<json> made;
        stack.push_back({_s->batch, _s->node, i, 0, 0});
        // the parts made, charged before a value's children are pushed: at most 64 a byte the batch holds
        // (detail::arrow_held: its message as stored and what decompression added, at most 16 times that;
        // its dictionaries' messages the same, each once), 4096 at least (module review C3: a list of
        // 2^26 - 2 nulls, which take no byte, made 17.7 GB of 546 bytes of a file); 2^26 stays the net
        uint64_t held = _s->batch->held_bytes;
        if (const auto& set = _s->batch->dictionaries) {
            for (const auto& d : set->items) {
                held += d ? d->held_bytes : 0;
            }
        }
        const uint64_t budget = held > (UINT64_MAX - ToJsonFloor) / ToJsonPartsPerByte ? UINT64_MAX : held * ToJsonPartsPerByte + ToJsonFloor;
        uint64_t parts = 1;
        auto charge = [&](uint64_t n) {
            parts += n;
            return parts <= budget;
        };
        auto past_budget = []() {
            return unexpected<error>(detail::arrow_error(error::reason::limit_exceeded, "batch", "to_json: a value past 64 parts a byte its batch holds"));
        };
        // the bytes the leaves make, charged before each is made: a part's own size is no bound (a
        // dictionary's string or a view's long text is copied at every reference)
        const uint64_t byte_budget = held > (UINT64_MAX - ToJsonBytesFloor) / ToJsonBytesPerByte ? UINT64_MAX : held * ToJsonBytesPerByte + ToJsonBytesFloor;
        uint64_t text_bytes = 0;
        auto charge_bytes = [&](uint64_t n) {
            text_bytes += n;   // at most 2^26 leaves of at most 2^63 bytes each: the sum is checked before it can wrap
            return text_bytes <= byte_budget && text_bytes >= n;
        };
        auto past_bytes = []() {
            return unexpected<error>(detail::arrow_error(error::reason::limit_exceeded, "batch", "to_json: a value past 64 bytes of text a byte its batch holds"));
        };
        uint32_t steps = 0;
        while (!stack.empty()) {
            Step st = stack.back();
            stack.pop_back();
            if (++steps > (1u << 26)) {
                return unexpected<error>(detail::arrow_error(error::reason::limit_exceeded, "batch", "to_json: a value past 2^26 parts"));
            }
            const ArrowNode& n = st.batch->nodes[st.node];
            const arrow_field& f = *n.field;
            if (st.kind == 1) {
                json::builder b;
                size_t from = made.size() - st.members;
                for (size_t k = from; k < made.size(); ++k) b.push_back(made[k]);
                made.resize(from);
                made.push_back(st.members ? b.build() : json::array({}));
                continue;
            }
            if (st.kind == 2) {
                json::builder b;
                size_t from = made.size() - st.members;
                if (f.type == arrow_type::map) {
                    for (size_t k = from; k + 1 < made.size(); k += 2) {
                        auto key = made[k].is_string() ? made[k].as_string() : made[k].to_string();
                        b.set(key, made[k + 1]);
                    }
                } else {
                    for (size_t k = from; k < made.size(); ++k) b.set(f.children[k - from].name, made[k]);
                }
                made.resize(from);
                made.push_back(st.members ? b.build() : json::object({}));
                continue;
            }
            check_row(n, st.row);
            uint64_t r = st.row;
            bool valid = !n.validity.n || ((n.validity.p[r / 8] >> (r % 8)) & 1);
            bool is_union = !f.dictionary && (f.type == arrow_type::sparse_union || f.type == arrow_type::dense_union);
            if ((!valid && !is_union && f.type != arrow_type::run_end_encoded) || f.type == arrow_type::null) {
                made.push_back(json());
                continue;
            }
            if (f.dictionary) {
                int64_t k = int_at(n, f.index_type, r);
                const auto& d = st.batch->dictionary_ptr(n.dictionary);
                if (!charge(1)) {
                    return past_budget();
                }
                stack.push_back({d, d->roots[0], uint64_t(k), 0, 0});
                continue;
            }
            switch (f.type) {
                case arrow_type::boolean: made.push_back(json(bool((n.b1.p[r / 8] >> (r % 8)) & 1))); break;
                case arrow_type::int8: case arrow_type::int16: case arrow_type::int32: case arrow_type::int64: case arrow_type::uint8:
                case arrow_type::uint16: case arrow_type::uint32: case arrow_type::date32: case arrow_type::date64: case arrow_type::time32:
                case arrow_type::time64: case arrow_type::timestamp: case arrow_type::duration:
                    made.push_back(json(int_at(n, f.type, r)));
                    break;
                case arrow_type::uint64: made.push_back(json(load<uint64_t>(n.b1, r))); break;
                case arrow_type::float16: {
                    double d = half_to_double(load<uint16_t>(n.b1, r));
                    made.push_back(std::isfinite(d) ? json(d) : json());
                    break;
                }
                case arrow_type::float32: {
                    float d = load<float>(n.b1, r);
                    made.push_back(std::isfinite(d) ? json(d) : json());
                    break;
                }
                case arrow_type::float64: {
                    double d = load<double>(n.b1, r);
                    made.push_back(std::isfinite(d) ? json(d) : json());
                    break;
                }
                case arrow_type::decimal128: case arrow_type::decimal256: {
                    auto text = decimal_text(raw(n, r), f.scale);   // at most 80 characters, the parts' budget bounding their count
                    if (!charge_bytes(text.size())) {
                        return past_bytes();
                    }
                    made.push_back(json(string(text)));
                    break;
                }
                case arrow_type::utf8: case arrow_type::large_utf8: case arrow_type::utf8_view: {
                    auto v = raw(n, r);
                    if (!charge_bytes(v.size())) {
                        return past_bytes();
                    }
                    made.push_back(json(string(v)));
                    break;
                }
                case arrow_type::binary: case arrow_type::large_binary: case arrow_type::binary_view: case arrow_type::fixed_size_binary: {
                    auto v = raw(n, r);
                    if (!charge_bytes((uint64_t(v.size()) + 2) / 3 * 4)) {
                        return past_bytes();
                    }
                    made.push_back(json(encoding::base64::standard.encode(span<const byte>(reinterpret_cast<const byte*>(v.data()), v.size()))));
                    break;
                }
                case arrow_type::interval: {
                    json::builder b;
                    if (f.unit == "year_month") {
                        made.push_back(json(load<int32_t>(n.b1, r)));
                    } else if (f.unit == "day_time") {
                        b.push_back(json(load<int32_t>(n.b1, r * 2)));
                        b.push_back(json(load<int32_t>(n.b1, r * 2 + 1)));
                        made.push_back(b.build());
                    } else {
                        std::string_view v = raw(n, r);
                        int32_t months, days;
                        int64_t nanos;
                        std::memcpy(&months, v.data(), 4);
                        std::memcpy(&days, v.data() + 4, 4);
                        std::memcpy(&nanos, v.data() + 8, 8);
                        b.push_back(json(months));
                        b.push_back(json(days));
                        b.push_back(json(nanos));
                        made.push_back(b.build());
                    }
                    break;
                }
                case arrow_type::list: case arrow_type::large_list: case arrow_type::fixed_size_list: case arrow_type::list_view:
                case arrow_type::large_list_view: case arrow_type::map: {
                    arrow_column self = detail::ArrowAccess::column(st.batch, st.node);
                    auto [a, b] = self.range(r);
                    if (b - a > (uint64_t(1) << 26)) {
                        return unexpected<error>(detail::arrow_error(error::reason::limit_exceeded, "batch", "to_json: a list past 2^26 items"));
                    }
                    if (!charge(f.type == arrow_type::map ? (b - a) * 2 : b - a)) {
                        return past_budget();
                    }
                    if (f.type == arrow_type::map) {
                        // the entries' keys and values, an object
                        const ArrowNode& entries = st.batch->nodes[n.children[0]];
                        stack.push_back({st.batch, st.node, r, 2, size_t(b - a) * 2});
                        for (uint64_t k = b; k-- > a;) {
                            stack.push_back({st.batch, entries.children[1], k, 0, 0});
                            stack.push_back({st.batch, entries.children[0], k, 0, 0});
                        }
                    } else {
                        stack.push_back({st.batch, st.node, r, 1, size_t(b - a)});
                        for (uint64_t k = b; k-- > a;) {
                            stack.push_back({st.batch, n.children[0], k, 0, 0});
                        }
                    }
                    break;
                }
                case arrow_type::struct_: {
                    if (!charge(n.children.size())) {
                        return past_budget();
                    }
                    stack.push_back({st.batch, st.node, r, 2, n.children.size()});
                    for (size_t k = n.children.size(); k-- > 0;) {
                        stack.push_back({st.batch, n.children[k], r, 0, 0});
                    }
                    break;
                }
                case arrow_type::sparse_union: case arrow_type::dense_union: {
                    auto [k, row] = union_place(*st.batch, n, r);
                    if (k >= n.children.size()) [[unlikely]] {   // checked when the column was taken: not reached
                        return unexpected<error>(detail::arrow_error(error::reason::corrupt, "batch", "to_json: a union's type id of no branch"));
                    }
                    if (!charge(1)) {
                        return past_budget();
                    }
                    stack.push_back({st.batch, n.children[k], row, 0, 0});
                    break;
                }
                case arrow_type::run_end_encoded: {
                    const ArrowNode& ends = st.batch->nodes[n.children[0]];
                    // the run holding the row: the first end past it (binary search)
                    uint64_t lo = 0, hi = ends.length;
                    while (lo < hi) {
                        uint64_t mid = (lo + hi) / 2;
                        if (uint64_t(int_at(ends, ends.field->type, mid)) > r) hi = mid; else lo = mid + 1;
                    }
                    if (lo >= ends.length) [[unlikely]] {   // checked when the column was taken: not reached
                        return unexpected<error>(detail::arrow_error(error::reason::corrupt, "batch", "to_json: a row past the runs"));
                    }
                    if (!charge(1)) {
                        return past_budget();
                    }
                    stack.push_back({st.batch, n.children[1], lo, 0, 0});
                    break;
                }
                default:
                    made.push_back(json());
                    break;
            }
        }
        return made.empty() ? json() : made.back();
    }

    // ---- record_batch

    const vector<arrow_field>& record_batch::schema() const {
        return io::detail::held(_s, BatchName)->schema->fields;
    }

    uint64_t record_batch::rows() const {
        return io::detail::held(_s, BatchName)->rows;
    }

    size_t record_batch::column_count() const {
        return io::detail::held(_s, BatchName)->roots.size();
    }

    expected<arrow_column, error> record_batch::column(size_t i) const {
        if (i >= io::detail::held(_s, BatchName)->roots.size()) {
            throw std::out_of_range("sgcl::office::record_batch::column: no such column");
        }
        // its values checked the first time it is taken (the batch's read checked their sizes)
        if (auto e = detail::arrow_check_column(*_s, i)) [[unlikely]] {
            return unexpected<error>(*e);
        }
        return detail::ArrowAccess::column(static_pointer_cast<const BatchData>(_s), _s->roots[i]);
    }

    expected<arrow_column, error> record_batch::column(string_view name) const {
        for (size_t i = 0; i < io::detail::held(_s, BatchName)->roots.size(); ++i) {
            if (_s->nodes[_s->roots[i]].field->name == name) {
                return column(i);
            }
        }
        return unexpected<error>(detail::make_error(error::reason::invalid_argument, {}, {}, "no column named \"" + std::string(name.substr(0, 64)) + "\""));
    }

    bool operator==(const arrow_field& a, const arrow_field& b) noexcept {
        return a.name == b.name && a.type == b.type && a.nullable == b.nullable && a.precision == b.precision && a.scale == b.scale &&
               a.byte_width == b.byte_width && a.list_size == b.list_size && a.unit == b.unit && a.timezone == b.timezone && a.dictionary == b.dictionary &&
               (!a.dictionary || a.index_type == b.index_type) && a.keys_sorted == b.keys_sorted && a.type_ids == b.type_ids && a.children == b.children &&
               a.metadata == b.metadata;
    }
}
