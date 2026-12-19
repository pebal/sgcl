//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The DWARF reader of stacktrace (dwarf.h), from the DWARF 5 standard
// (sections 6.2 "Line Number Information", 7.5 "Format of Debugging
// Information", 7.22 "Line Number Information", 7.25 "Range List Table"),
// for versions 2 to 5.
#include <src/core/stacktrace/dwarf.h>


#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace sgcl::inline v1::detail::dwarf {
    namespace {
        // Table 7.6: the forms
        enum Form : uint64_t {
            FormAddr = 0x01, FormBlock2 = 0x03, FormBlock4 = 0x04, FormData2 = 0x05, FormData4 = 0x06, FormData8 = 0x07,
            FormString = 0x08, FormBlock = 0x09, FormBlock1 = 0x0a, FormData1 = 0x0b, FormFlag = 0x0c, FormSdata = 0x0d,
            FormStrp = 0x0e, FormUdata = 0x0f, FormRefAddr = 0x10, FormRef1 = 0x11, FormRef2 = 0x12, FormRef4 = 0x13,
            FormRef8 = 0x14, FormRefUdata = 0x15, FormIndirect = 0x16, FormSecOffset = 0x17, FormExprloc = 0x18,
            FormFlagPresent = 0x19, FormStrx = 0x1a, FormAddrx = 0x1b, FormRefSup4 = 0x1c, FormStrpSup = 0x1d,
            FormData16 = 0x1e, FormLineStrp = 0x1f, FormRefSig8 = 0x20, FormImplicitConst = 0x21, FormLoclistx = 0x22,
            FormRnglistx = 0x23, FormRefSup8 = 0x24, FormStrx1 = 0x25, FormStrx2 = 0x26, FormStrx3 = 0x27, FormStrx4 = 0x28,
            FormAddrx1 = 0x29, FormAddrx2 = 0x2a, FormAddrx3 = 0x2b, FormAddrx4 = 0x2c,
            // the GNU extensions of split DWARF and alternate files
            FormGnuAddrIndex = 0x1f01, FormGnuStrIndex = 0x1f02, FormGnuRefAlt = 0x1f20, FormGnuStrpAlt = 0x1f21,
        };

        // Table 7.5: the attributes read
        enum Attribute : uint64_t {
            AtName = 0x03, AtStmtList = 0x10, AtLowPc = 0x11, AtHighPc = 0x12, AtCompDir = 0x1b, AtRanges = 0x55,
            AtStrOffsetsBase = 0x72, AtAddrBase = 0x73, AtRnglistsBase = 0x74,
        };

        // Table 7.2: the unit types of DWARF 5
        enum UnitType : uint8_t {
            UtCompile = 0x01, UtType = 0x02, UtPartial = 0x03, UtSkeleton = 0x04, UtSplitCompile = 0x05, UtSplitType = 0x06,
        };

        // Tables 7.25, 7.26, 7.27: the line program
        enum : uint8_t {
            LnsCopy = 1, LnsAdvancePc, LnsAdvanceLine, LnsSetFile, LnsSetColumn, LnsNegateStmt, LnsSetBasicBlock,
            LnsConstAddPc, LnsFixedAdvancePc, LnsSetPrologueEnd, LnsSetEpilogueBegin, LnsSetIsa,
        };
        enum : uint8_t { LneEndSequence = 1, LneSetAddress = 2, LneDefineFile = 3, LneSetDiscriminator = 4 };
        enum : uint64_t { LnctPath = 1, LnctDirectoryIndex = 2 };

        // Table 7.30: the range list entries
        enum : uint8_t {
            RleEndOfList = 0, RleBaseAddressx, RleStartxEndx, RleStartxLength, RleOffsetPair, RleBaseAddress, RleStartEnd, RleStartLength,
        };

        constexpr uint64_t MaxAbbrevCode = 65535;
        constexpr int MaxIndirect = 4;   // DW_FORM_indirect naming DW_FORM_indirect: refused after a few

        bool is_address_form(uint64_t form) noexcept {
            return form == FormAddr || form == FormAddrx || form == FormAddrx1 || form == FormAddrx2 || form == FormAddrx3
                || form == FormAddrx4 || form == FormGnuAddrIndex;
        }

        // The fewest bytes a value of the form takes (DWARF 5 7.5.6): what
        // bounds a count of entries by the bytes there are for them
        uint64_t min_form_size(uint64_t form, const Unit& u) noexcept {
            const uint64_t offset_size = u.dwarf64 ? 8 : 4;
            switch (form) {
                case FormFlagPresent: case FormImplicitConst: return 0;
                case FormAddr: return u.address_size;
                case FormData2: case FormRef2: case FormStrx2: case FormAddrx2: return 2;
                case FormStrx3: case FormAddrx3: return 3;
                case FormData4: case FormRef4: case FormRefSup4: case FormStrx4: case FormAddrx4: return 4;
                case FormData8: case FormRef8: case FormRefSig8: case FormRefSup8: return 8;
                case FormData16: return 16;
                case FormStrp: case FormLineStrp: case FormSecOffset: case FormStrpSup: case FormGnuRefAlt: case FormGnuStrpAlt: return offset_size;
                case FormBlock2: return 2;
                case FormBlock4: return 4;
                default: return 1;   // a byte at least: the one-byte fixed forms, a LEB128, a string's NUL, a block's length
            }
        }

        // An attribute's value as read: a number, a string, or an index of
        // .debug_addr or .debug_str_offsets to resolve once the bases are known
        struct Value {
            enum Kind : uint8_t { None, Number, String, AddrIndex, StrIndex } kind = None;
            uint64_t number = 0;
            std::string_view text;
        };

        // One abbreviation: its tag, and its attribute specifications as a
        // run of (attribute, form, implicit constant) in a shared vector
        struct Spec {
            uint64_t attribute;
            uint64_t form;
            int64_t implicit;
        };

        // The abbreviation of `code` in the table at `offset`: its specs into
        // `specs`; false when the table has no such code or is malformed
        bool find_abbrev(const Section& abbrev, uint64_t offset, uint64_t code, std::vector<Spec>& specs, Budget& budget) {
            Cursor c(abbrev, offset);
            while (c.ok() && !c.at_end()) {
                if (!budget.spend()) {
                    return false;
                }
                const uint64_t have = c.uleb();
                if (have == 0 || have > MaxAbbrevCode) {
                    return false;
                }
                c.uleb();   // the tag
                c.u8();     // children
                specs.clear();
                for (;;) {
                    if (!budget.spend()) {
                        return false;
                    }
                    const uint64_t attribute = c.uleb();
                    const uint64_t form = c.uleb();
                    int64_t implicit = 0;
                    if (form == FormImplicitConst) {
                        implicit = c.sleb();
                    }
                    if (!c.ok()) {
                        return false;
                    }
                    if (attribute == 0 && form == 0) {
                        break;
                    }
                    specs.push_back({attribute, form, implicit});
                }
                if (have == code) {
                    return true;
                }
            }
            return false;
        }

        // One attribute's value by its form (DWARF 5 7.5.5); the forms not
        // read are skipped by their sizes
        Value read_form(Cursor& c, uint64_t form, int64_t implicit, const Unit& u, const Sections& s) {
            Value v;
            for (int depth = 0; form == FormIndirect; ++depth) {
                if (depth == MaxIndirect) {
                    c.fail();
                    return v;
                }
                form = c.uleb();
            }
            const unsigned offset_size = u.dwarf64 ? 8 : 4;
            switch (form) {
                case FormAddr: v.kind = Value::Number; v.number = c.address(u.address_size); break;
                case FormAddrx: case FormGnuAddrIndex: v.kind = Value::AddrIndex; v.number = c.uleb(); break;
                case FormAddrx1: v.kind = Value::AddrIndex; v.number = c.u8(); break;
                case FormAddrx2: v.kind = Value::AddrIndex; v.number = c.u16(); break;
                case FormAddrx3: v.kind = Value::AddrIndex; v.number = c.u24(); break;
                case FormAddrx4: v.kind = Value::AddrIndex; v.number = c.u32(); break;
                case FormData1: case FormRef1: case FormFlag: v.kind = Value::Number; v.number = c.u8(); break;
                case FormData2: case FormRef2: v.kind = Value::Number; v.number = c.u16(); break;
                case FormData4: case FormRef4: case FormRefSup4: v.kind = Value::Number; v.number = c.u32(); break;
                case FormData8: case FormRef8: case FormRefSig8: case FormRefSup8: v.kind = Value::Number; v.number = c.u64(); break;
                case FormData16: c.skip(16); break;
                case FormSdata: v.kind = Value::Number; v.number = uint64_t(c.sleb()); break;
                case FormUdata: case FormRefUdata: case FormLoclistx: case FormRnglistx: v.kind = Value::Number; v.number = c.uleb(); break;
                case FormImplicitConst: v.kind = Value::Number; v.number = uint64_t(implicit); break;
                case FormFlagPresent: v.kind = Value::Number; v.number = 1; break;
                case FormString: v.kind = Value::String; v.text = c.cstr(); break;
                case FormStrp: v.kind = Value::String; v.text = string_at(s.str, c.offset_field(u.dwarf64)); break;
                case FormLineStrp: v.kind = Value::String; v.text = string_at(s.line_str, c.offset_field(u.dwarf64)); break;
                case FormStrx: case FormGnuStrIndex: v.kind = Value::StrIndex; v.number = c.uleb(); break;
                case FormStrx1: v.kind = Value::StrIndex; v.number = c.u8(); break;
                case FormStrx2: v.kind = Value::StrIndex; v.number = c.u16(); break;
                case FormStrx3: v.kind = Value::StrIndex; v.number = c.u24(); break;
                case FormStrx4: v.kind = Value::StrIndex; v.number = c.u32(); break;
                case FormSecOffset: case FormStrpSup: case FormGnuRefAlt: case FormGnuStrpAlt:
                    v.kind = Value::Number;
                    v.number = c.offset_field(u.dwarf64);
                    break;
                case FormRefAddr: v.kind = Value::Number; v.number = u.version <= 2 ? c.sized(u.address_size) : c.sized(offset_size); break;
                case FormBlock1: c.skip(c.u8()); break;
                case FormBlock2: c.skip(c.u16()); break;
                case FormBlock4: c.skip(c.u32()); break;
                case FormBlock: case FormExprloc: c.skip(c.uleb()); break;
                default: c.fail(); break;   // a form this reader does not know: its size is unknown
            }
            return v;
        }

        // An entry of .debug_addr: the address at base + index * size
        bool addr_at(const Sections& s, const Unit& u, uint64_t index, uint64_t& out) {
            uint64_t at;
            if (__builtin_mul_overflow(index, uint64_t(u.address_size), &at) || __builtin_add_overflow(at, u.addr_base, &at)) {
                return false;
            }
            Cursor c(s.addr, at);
            out = c.address(u.address_size);
            return c.ok();
        }

        std::string_view str_at_index(const Sections& s, const Unit& u, uint64_t index) {
            const uint64_t size = u.dwarf64 ? 8 : 4;
            uint64_t at;
            if (__builtin_mul_overflow(index, size, &at) || __builtin_add_overflow(at, u.str_offsets_base, &at)) {
                return {};
            }
            Cursor c(s.str_offsets, at);
            const uint64_t offset = c.offset_field(u.dwarf64);
            return c.ok() ? string_at(s.str, offset) : std::string_view();
        }

        void add_range(std::vector<Range>& ranges, uint64_t low, uint64_t high, uint32_t unit) {
            if (low < high) {
                ranges.push_back({low, high, unit});
            }
        }

        // A unit's ranges from .debug_rnglists (DWARF 5 2.17.3, 7.25)
        bool read_rnglist(const Sections& s, const Unit& u, uint64_t offset, uint64_t base, uint32_t index, std::vector<Range>& ranges, Budget& budget) {
            Cursor c(s.rnglists, offset);
            for (;;) {
                if (!budget.spend() || !c.ok() || c.at_end()) {
                    return false;
                }
                const uint8_t kind = c.u8();
                uint64_t a = 0;
                uint64_t b = 0;
                switch (kind) {
                    case RleEndOfList:
                        return c.ok();
                    case RleBaseAddressx:
                        if (!addr_at(s, u, c.uleb(), base)) {
                            return false;
                        }
                        break;
                    case RleStartxEndx:
                        if (!addr_at(s, u, c.uleb(), a) || !addr_at(s, u, c.uleb(), b)) {
                            return false;
                        }
                        add_range(ranges, a, b, index);
                        break;
                    case RleStartxLength:
                        if (!addr_at(s, u, c.uleb(), a)) {
                            return false;
                        }
                        b = c.uleb();
                        add_range(ranges, a, a + b < a ? UINT64_MAX : a + b, index);
                        break;
                    case RleOffsetPair:
                        a = c.uleb();
                        b = c.uleb();
                        add_range(ranges, base + a, base + b, index);
                        break;
                    case RleBaseAddress:
                        base = c.address(u.address_size);
                        break;
                    case RleStartEnd:
                        a = c.address(u.address_size);
                        b = c.address(u.address_size);
                        add_range(ranges, a, b, index);
                        break;
                    case RleStartLength:
                        a = c.address(u.address_size);
                        b = c.uleb();
                        add_range(ranges, a, a + b < a ? UINT64_MAX : a + b, index);
                        break;
                    default:
                        return false;
                }
            }
        }

        // A unit's ranges from .debug_ranges (DWARF 4 2.17.3): pairs of
        // offsets from the base, a base selection entry of the largest
        // address, a pair of zeros at the end
        bool read_ranges(const Sections& s, const Unit& u, uint64_t offset, uint64_t base, uint32_t index, std::vector<Range>& ranges, Budget& budget) {
            Cursor c(s.ranges, offset);
            const uint64_t largest = u.address_size == 4 ? 0xffffffffull : ~0ull;
            for (;;) {
                if (!budget.spend() || !c.ok() || c.at_end()) {
                    return false;
                }
                const uint64_t a = c.address(u.address_size);
                const uint64_t b = c.address(u.address_size);
                if (!c.ok()) {
                    return false;
                }
                if (a == 0 && b == 0) {
                    return true;
                }
                if (a == largest) {
                    base = b;
                } else {
                    add_range(ranges, base + a, base + b, index);
                }
            }
        }
    }

    Cursor::Cursor(const Section& s, uint64_t offset) noexcept
    : _section(s)
    , _at(offset)
    , _ok(offset <= s.size) {
    }

    // A value of 1 to 8 bytes; where a relocation sets the field (an
    // address, or an offset into another section of a relocatable object),
    // the relocation's value
    uint64_t Cursor::sized(unsigned bytes) noexcept {
        if (!_ok || bytes > 8 || _section.size - _at < bytes) {
            _ok = false;
            return 0;
        }
        const uint64_t at = _at;
        uint64_t v = 0;
        for (unsigned i = 0; i < bytes; ++i) {
            v |= uint64_t(_section.data[_at + i]) << (8 * i);
        }
        _at += bytes;
        if (_section.relocation_count && bytes >= 4) {
            const Relocation* first = _section.relocations;
            const Relocation* last = first + _section.relocation_count;
            const Relocation* r = std::lower_bound(first, last, at, [](const Relocation& x, uint64_t o) { return x.offset < o; });
            if (r != last && r->offset == at) {
                return r->value;
            }
        }
        return v;
    }

    uint8_t Cursor::u8() noexcept {
        return uint8_t(sized(1));
    }

    uint16_t Cursor::u16() noexcept {
        return uint16_t(sized(2));
    }

    uint32_t Cursor::u24() noexcept {
        return uint32_t(sized(3));
    }

    uint32_t Cursor::u32() noexcept {
        return uint32_t(sized(4));
    }

    uint64_t Cursor::u64() noexcept {
        return sized(8);
    }

    uint64_t Cursor::address(unsigned bytes) noexcept {
        return sized(bytes);
    }

    uint64_t Cursor::uleb() noexcept {
        uint64_t v = 0;
        for (unsigned i = 0; i < 10; ++i) {
            if (!_ok || _at >= _section.size) {
                _ok = false;
                return 0;
            }
            const uint8_t b = _section.data[_at++];
            if (i == 9 && b > 1) {   // past 64 bits
                _ok = false;
                return 0;
            }
            v |= uint64_t(b & 0x7f) << (7 * i);
            if (!(b & 0x80)) {
                return v;
            }
        }
        _ok = false;
        return 0;
    }

    int64_t Cursor::sleb() noexcept {
        uint64_t v = 0;
        for (unsigned i = 0; i < 10; ++i) {
            if (!_ok || _at >= _section.size) {
                _ok = false;
                return 0;
            }
            const uint8_t b = _section.data[_at++];
            v |= uint64_t(b & 0x7f) << (7 * i);
            if (!(b & 0x80)) {
                const unsigned shift = 7 * (i + 1);
                if (shift < 64 && (b & 0x40)) {
                    v |= ~uint64_t(0) << shift;   // the sign extended
                }
                return int64_t(v);
            }
        }
        _ok = false;
        return 0;
    }

    std::string_view Cursor::cstr() noexcept {
        if (!_ok || _at >= _section.size) {
            _ok = false;
            return {};
        }
        const auto* start = reinterpret_cast<const char*>(_section.data + _at);
        const size_t room = size_t(_section.size - _at);
        const auto* nul = static_cast<const char*>(std::char_traits<char>::find(start, room, '\0'));
        if (!nul) {
            _ok = false;
            return {};
        }
        const size_t n = size_t(nul - start);
        _at += n + 1;
        return std::string_view(start, n);
    }

    void Cursor::skip(uint64_t n) noexcept {
        if (!_ok || _section.size - _at < n) {
            _ok = false;
            return;
        }
        _at += n;
    }

    void Cursor::seek(uint64_t offset) noexcept {
        if (offset > _section.size) {
            _ok = false;
            return;
        }
        _at = offset;
    }

    uint64_t Cursor::initial_length(bool& dwarf64) noexcept {
        const uint32_t first = u32();
        dwarf64 = first == 0xffffffffu;
        if (dwarf64) {
            return u64();
        }
        if (first >= 0xfffffff0u) {   // reserved values
            _ok = false;
            return 0;
        }
        return first;
    }

    std::string_view string_at(const Section& s, uint64_t offset) noexcept {
        Cursor c(s, offset);
        const auto text = c.cstr();
        return c.ok() ? text : std::string_view();
    }

    bool read_units(const Sections& s, std::vector<Unit>& units, std::vector<Range>& ranges, Budget& budget) {
        Cursor c(s.info);
        std::vector<Spec> specs;
        bool whole = true;
        // the range lists the units name, read once the units are: each
        // once, for the first unit that names it, however many name it
        // (compilers give each unit a list of its own; a list read again for
        // every unit would make the ranges grow with units x entries, and a
        // list shared by units of different bases gives the first unit's
        // addresses); found by sorting, the file's offsets never hashed
        struct Named {
            bool rnglists;   // .debug_rnglists (DWARF 5) or .debug_ranges
            uint64_t offset;
            uint32_t unit;
            uint64_t base;
        };
        std::vector<Named> named;
        while (c.ok() && !c.at_end()) {
            if (!budget.spend() || units.size() >= 0xffffffffu) {
                whole = false;
                break;
            }
            Unit u;
            u.info_offset = c.offset();
            const uint64_t length = c.initial_length(u.dwarf64);
            const uint64_t start = c.offset();
            if (!c.ok() || length > c.size() - start) {
                whole = false;
                break;
            }
            const uint64_t end = start + length;
            u.version = c.u16();
            uint8_t type = UtCompile;
            uint64_t abbrev_offset = 0;
            if (u.version >= 5) {
                type = c.u8();
                u.address_size = c.u8();
                abbrev_offset = c.offset_field(u.dwarf64);
                if (type == UtSkeleton || type == UtSplitCompile) {
                    c.skip(8);   // the dwo id
                }
            } else {
                abbrev_offset = c.offset_field(u.dwarf64);
                u.address_size = c.u8();
            }
            const bool compile = type == UtCompile || type == UtPartial || type == UtSkeleton;
            if (!c.ok() || u.version < 2 || u.version > 5 || !compile || (u.address_size != 4 && u.address_size != 8) || c.offset() > end) {
                c.seek(end);   // a unit this reader does not read: the next
                continue;
            }
            // the unit's first entry, read within the unit's bytes
            Section unit_bytes = s.info;
            unit_bytes.size = size_t(end);
            Cursor e(unit_bytes, c.offset());
            const uint64_t code = e.uleb();
            if (!e.ok() || code == 0 || !find_abbrev(s.abbrev, abbrev_offset, code, specs, budget)) {
                c.seek(end);
                continue;
            }
            Value low, high, ranges_value, name, comp_dir;
            uint64_t high_form = 0;
            uint64_t ranges_form = 0;
            for (const Spec& spec : specs) {
                if (!budget.spend()) {
                    break;
                }
                Value v = read_form(e, spec.form, spec.implicit, u, s);
                if (!e.ok()) {
                    break;
                }
                switch (spec.attribute) {
                    case AtName: name = v; break;
                    case AtCompDir: comp_dir = v; break;
                    case AtStmtList: u.has_line = v.kind == Value::Number; u.line_offset = v.number; break;
                    case AtLowPc: low = v; break;
                    case AtHighPc: high = v; high_form = spec.form; break;
                    case AtRanges: ranges_value = v; ranges_form = spec.form; break;
                    case AtStrOffsetsBase: u.str_offsets_base = v.number; break;
                    case AtAddrBase: u.addr_base = v.number; break;
                    case AtRnglistsBase: u.rnglists_base = v.number; break;
                    default: break;
                }
            }
            if (u.version >= 5 && u.str_offsets_base == 0) {
                u.str_offsets_base = u.dwarf64 ? 16 : 8;   // the first contribution's entries, past its header
            }
            const auto text = [&](const Value& v) {
                return v.kind == Value::String ? v.text : v.kind == Value::StrIndex ? str_at_index(s, u, v.number) : std::string_view();
            };
            u.name = text(name);
            u.comp_dir = text(comp_dir);
            const auto address = [&](const Value& v, uint64_t& out) {
                if (v.kind == Value::Number) {
                    out = v.number;
                    return true;
                }
                return v.kind == Value::AddrIndex && addr_at(s, u, v.number, out);
            };
            const auto index = uint32_t(units.size());
            uint64_t base = 0;
            const bool has_low = address(low, base);
            if (ranges_value.kind == Value::Number) {
                if (u.version >= 5) {
                    uint64_t offset = ranges_value.number;
                    if (ranges_form == FormRnglistx) {   // an index of the offsets after rnglists_base
                        const uint64_t size = u.dwarf64 ? 8 : 4;
                        uint64_t at = 0;
                        offset = UINT64_MAX;
                        if (!__builtin_mul_overflow(ranges_value.number, size, &at) && !__builtin_add_overflow(at, u.rnglists_base, &at)) {
                            Cursor t(s.rnglists, at);
                            const uint64_t relative = t.offset_field(u.dwarf64);
                            if (t.ok() && !__builtin_add_overflow(relative, u.rnglists_base, &at)) {
                                offset = at;
                            }
                        }
                    }
                    if (offset != UINT64_MAX) {
                        named.push_back({true, offset, index, base});
                    }
                } else {
                    named.push_back({false, ranges_value.number, index, base});
                }
            } else if (has_low && high.kind != Value::None) {
                uint64_t top = 0;
                if (is_address_form(high_form)) {
                    if (address(high, top)) {
                        add_range(ranges, base, top, index);
                    }
                } else if (high.kind == Value::Number) {
                    add_range(ranges, base, base + high.number < base ? UINT64_MAX : base + high.number, index);
                }
            }
            units.push_back(u);
            c.seek(end);
        }
        std::sort(named.begin(), named.end(), [](const Named& a, const Named& b) {
            return a.rnglists != b.rnglists ? a.rnglists < b.rnglists : a.offset != b.offset ? a.offset < b.offset : a.unit < b.unit;
        });
        for (size_t i = 0; i < named.size(); ++i) {
            const Named& x = named[i];
            if (i && x.rnglists == named[i - 1].rnglists && x.offset == named[i - 1].offset) {
                continue;   // read for an earlier unit
            }
            if (x.rnglists) {
                read_rnglist(s, units[x.unit], x.offset, x.base, x.unit, ranges, budget);
            } else {
                read_ranges(s, units[x.unit], x.offset, x.base, x.unit, ranges, budget);
            }
        }
        // sorted by address, each cut to what lies past the one before it
        std::sort(ranges.begin(), ranges.end(), [](const Range& a, const Range& b) { return a.low != b.low ? a.low < b.low : a.high > b.high; });
        size_t kept = 0;
        uint64_t reached = 0;
        for (size_t i = 0; i < ranges.size(); ++i) {
            Range r = ranges[i];
            if (kept && r.low < reached) {
                r.low = reached;
            }
            if (r.low < r.high) {
                ranges[kept++] = r;
                reached = r.high;
            }
        }
        ranges.resize(kept);
        return whole && c.ok();
    }

    bool read_line_table(const Sections& s, uint64_t offset, const Unit* unit, LineTable& out, Budget& budget, size_t max_bytes) {
        // the table's bytes held at most max_bytes, at the peak too: a
        // vector's growth is checked before it happens (its capacity
        // doubles, the old block held while the new one is filled)
        bool over = false;
        const auto held = [&] {
            return out.rows.capacity() * sizeof(LineRow) + out.files.capacity() * sizeof(LineFile)
                 + out.directories.capacity() * sizeof(std::string_view) + out.sequences.capacity() * sizeof(Sequence);
        };
        const auto room = [&](const auto& v) {
            if (v.size() < v.capacity()) {
                return true;
            }
            const size_t grown = 2 * (v.capacity() ? v.capacity() : 1) * sizeof(v[0]);
            if (held() + grown > max_bytes) {
                over = true;
                return false;
            }
            return true;
        };
        Cursor c(s.line, offset);
        bool dwarf64 = false;
        const uint64_t length = c.initial_length(dwarf64);
        const uint64_t start = c.offset();
        if (!c.ok() || length > c.size() - start) {
            return false;
        }
        const uint64_t end = start + length;
        Section own = s.line;
        own.size = size_t(end);   // the program's bytes only
        c = Cursor(own, start);
        out.version = c.u16();
        if (!c.ok() || out.version < 2 || out.version > 5) {
            return false;
        }
        uint8_t address_size = unit ? unit->address_size : 8;
        if (out.version >= 5) {
            address_size = c.u8();
            c.u8();   // segment selector size
        }
        const uint64_t header_length = c.offset_field(dwarf64);
        const uint64_t program = c.offset() + header_length;
        if (!c.ok() || header_length > end - c.offset()) {
            return false;
        }
        const uint8_t min_length = c.u8();
        const uint8_t max_ops = out.version >= 4 ? c.u8() : 1;
        const bool default_is_stmt = c.u8() != 0;
        (void)default_is_stmt;
        const auto line_base = int8_t(c.u8());
        const uint8_t line_range = c.u8();
        const uint8_t opcode_base = c.u8();
        if (!c.ok() || line_range == 0 || max_ops == 0 || opcode_base == 0) {
            return false;
        }
        uint8_t lengths[256] = {};
        for (unsigned i = 1; i < opcode_base; ++i) {
            lengths[i] = c.u8();
        }
        Unit fallback;
        fallback.address_size = address_size;
        fallback.dwarf64 = dwarf64;
        fallback.version = out.version;
        const Unit& u = unit ? *unit : fallback;
        if (out.version < 5) {
            for (;;) {   // the include directories, then the file names
                if (!budget.spend()) {
                    return false;
                }
                const auto dir = c.cstr();
                if (!c.ok()) {
                    return false;
                }
                if (dir.empty()) {
                    break;
                }
                if (!room(out.directories)) {
                    return false;
                }
                out.directories.push_back(dir);
            }
            for (;;) {
                if (!budget.spend()) {
                    return false;
                }
                const auto name = c.cstr();
                if (!c.ok()) {
                    return false;
                }
                if (name.empty()) {
                    break;
                }
                const uint64_t dir = c.uleb();
                c.uleb();   // the modification time
                c.uleb();   // the length
                if (!room(out.files)) {
                    return false;
                }
                out.files.push_back({name, dir});
            }
        } else {
            // DWARF 5 6.2.4: the entry formats, then the entries
            const auto read_entries = [&](bool files) {
                const uint8_t format_count = c.u8();
                uint64_t formats[256][2] = {};
                for (unsigned i = 0; i < format_count; ++i) {
                    formats[i][0] = c.uleb();
                    formats[i][1] = c.uleb();
                }
                const uint64_t count = c.uleb();
                // the entries must have the bytes their formats take: a count
                // of entries of no bytes (no formats, or only 0-byte forms)
                // is refused, any other bounded by what is there
                uint64_t entry_min = 0;
                for (unsigned i = 0; i < format_count; ++i) {
                    entry_min += min_form_size(formats[i][1], u);
                }
                if (!c.ok() || (count != 0 && entry_min == 0) || (count != 0 && count > (end - c.offset()) / entry_min)) {
                    return false;
                }
                for (uint64_t n = 0; n < count; ++n) {
                    LineFile entry;
                    for (unsigned i = 0; i < format_count; ++i) {
                        if (!budget.spend()) {
                            return false;
                        }
                        const Value v = read_form(c, formats[i][1], 0, u, s);
                        if (!c.ok()) {
                            return false;
                        }
                        if (formats[i][0] == LnctPath) {
                            entry.name = v.kind == Value::String ? v.text : v.kind == Value::StrIndex ? str_at_index(s, u, v.number) : std::string_view();
                        } else if (formats[i][0] == LnctDirectoryIndex && v.kind == Value::Number) {
                            entry.directory = v.number;
                        }
                    }
                    if (files ? !room(out.files) : !room(out.directories)) {
                        return false;
                    }
                    if (files) {
                        out.files.push_back(entry);
                    } else {
                        out.directories.push_back(entry.name);
                    }
                }
                return true;
            };
            if (!read_entries(false) || !read_entries(true)) {
                return false;
            }
        }
        c.seek(program);
        if (!c.ok()) {
            return false;
        }
        // the program: at most 4 operations per byte
        Budget ops{4 * (end - program) + 4};
        uint64_t address = 0;
        uint64_t op_index = 0;
        uint64_t file = 1;
        int64_t line = 1;
        size_t sequence_start = out.rows.size();
        bool sequence_bad = false;
        const auto emit = [&] {
            if (out.rows.size() > sequence_start && address < out.rows.back().address) {
                sequence_bad = true;   // backwards: the whole sequence is dropped
            }
            const auto l = line < 0 ? 0u : line > 0xfffffffe ? 0xfffffffeu : uint32_t(line);
            if (room(out.rows)) {
                out.rows.push_back({address, file >= EndFile ? EndFile - 1 : uint32_t(file), l});
            }
        };
        const auto advance = [&](uint64_t operation) {
            if (max_ops == 1) {
                address += min_length * operation;
            } else {
                address += min_length * ((op_index + operation) / max_ops);
                op_index = (op_index + operation) % max_ops;
            }
        };
        const auto end_sequence = [&] {
            if (out.rows.size() > sequence_start && address < out.rows.back().address) {
                sequence_bad = true;
            }
            if (sequence_bad || out.rows.size() == sequence_start || out.rows.size() >= EndFile) {
                out.rows.resize(sequence_start);
            } else {
                if (room(out.sequences) && room(out.rows)) {
                    out.sequences.push_back({out.rows[sequence_start].address, uint32_t(sequence_start), uint32_t(out.rows.size())});
                    out.rows.push_back({address, EndFile, 0});
                }
            }
            sequence_start = out.rows.size();
            sequence_bad = false;
            address = 0;
            op_index = 0;
            file = 1;
            line = 1;
        };
        // the end, whatever ends the program: a sequence never ended is no
        // sequence, 16 bytes a row kept (not the doubling's spare), the
        // sequences sorted by address
        const auto finish = [&](bool ok) {
            out.rows.resize(sequence_start);
            out.rows.shrink_to_fit();
            std::sort(out.sequences.begin(), out.sequences.end(), [](const Sequence& a, const Sequence& b) { return a.low < b.low; });
            return ok;
        };
        while (c.ok() && !c.at_end()) {
            if (over || !ops.spend() || !budget.spend()) {
                out.over = over;
                return finish(false);
            }
            const uint8_t op = c.u8();
            if (op >= opcode_base) {   // a special opcode
                const uint8_t adjusted = uint8_t(op - opcode_base);
                advance(adjusted / line_range);
                line += line_base + adjusted % line_range;
                emit();
                continue;
            }
            switch (op) {
                case 0: {   // extended
                    const uint64_t length = c.uleb();
                    const uint64_t at = c.offset();
                    if (!c.ok() || length == 0 || length > c.size() - at) {
                        return finish(false);
                    }
                    const uint8_t sub = c.u8();
                    if (sub == LneEndSequence) {
                        end_sequence();
                    } else if (sub == LneSetAddress) {
                        const uint64_t n = length - 1;
                        if (n == 0 || n > 8) {
                            c.fail();
                            break;
                        }
                        address = c.address(unsigned(n));
                        op_index = 0;
                    } else if (sub == LneDefineFile) {
                        const auto name = c.cstr();
                        const uint64_t dir = c.uleb();
                        if (c.ok()) {
                            if (room(out.files)) {
                                out.files.push_back({name, dir});
                            }
                        }
                    }
                    c.seek(at + length);
                    break;
                }
                case LnsCopy: emit(); break;
                case LnsAdvancePc: advance(c.uleb()); break;
                case LnsAdvanceLine: line += c.sleb(); break;
                case LnsSetFile: file = c.uleb(); break;
                case LnsSetColumn: c.uleb(); break;
                case LnsNegateStmt: case LnsSetBasicBlock: case LnsSetPrologueEnd: case LnsSetEpilogueBegin: break;
                case LnsConstAddPc: advance((255 - opcode_base) / line_range); break;
                case LnsFixedAdvancePc: address += c.u16(); op_index = 0; break;
                case LnsSetIsa: c.uleb(); break;
                default:   // an opcode of a later version: its arguments skipped
                    for (unsigned i = 0; i < lengths[op]; ++i) {
                        c.uleb();
                    }
                    break;
            }
        }
        out.over = over;
        return finish(c.ok() && !over);
    }

    const LineRow* find_row(const LineTable& t, uint64_t address) noexcept {
        auto s = std::upper_bound(t.sequences.begin(), t.sequences.end(), address, [](uint64_t a, const Sequence& q) { return a < q.low; });
        // the sequence starting at or before the address; earlier ones may
        // reach past it too when sequences overlap: the nearest few are tried
        for (int tries = 0; s != t.sequences.begin() && tries < 4; ++tries) {
            --s;
            const LineRow* first = t.rows.data() + s->first;
            const LineRow* end = t.rows.data() + s->end;
            if (address >= end->address) {
                continue;
            }
            const LineRow* after = std::upper_bound(first, end, address, [](uint64_t a, const LineRow& r) { return a < r.address; });
            if (after != first) {
                return after - 1;
            }
        }
        return nullptr;
    }

    std::string file_path(const LineTable& t, uint32_t file, std::string_view comp_dir) {
        const bool v5 = t.version >= 5;
        if (!v5 && file == 0) {
            return {};
        }
        const size_t index = v5 ? file : file - 1;
        if (index >= t.files.size()) {
            return {};
        }
        const LineFile& f = t.files[index];
        if (!f.name.empty() && f.name.front() == '/') {
            return std::string(f.name);
        }
        std::string_view dir;
        if (v5) {
            dir = f.directory < t.directories.size() ? t.directories[size_t(f.directory)] : std::string_view();
        } else {
            dir = f.directory == 0 ? comp_dir : f.directory - 1 < t.directories.size() ? t.directories[size_t(f.directory - 1)] : std::string_view();
        }
        std::string path;
        if (!dir.empty() && dir.front() != '/' && !comp_dir.empty()) {
            path.append(comp_dir);
            path.push_back('/');
        }
        path.append(dir);
        if (!path.empty() && path.back() != '/') {
            path.push_back('/');
        }
        path.append(f.name);
        return path;
    }
}
