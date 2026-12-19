//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
#pragma once

#include <sgcl/core/detail/api.h>   // SGCL_API

#include <sgcl/codec/error.h>
#include <sgcl/core/aliases.h>
#include <sgcl/core/detail/os.h>

#include <cstddef>
#include <cstdint>
#include <vector>

// What a HEIF file must not hand the system's decoder: an HEVC slice
// segment whose entry points (the starts of its tiles or of its rows of
// wavefront-parallel coding) lie at or past the end of the slice's data, or
// one with entry points, but fewer than the tiles and rows its coding tree
// blocks cover need (7.4.7.1: a subset of the data for each tile, or each
// CTB row of the picture or of a tile, that holds a CTB of the segment; a
// segment's CTBs run from its address to the next segment's, or to the
// picture's end), or an I slice whose slice_qp_delta puts its QP outside
// -QpBdOffsetY..51 (7.4.7.1; the fuzzer's had a 53-bit code of -38168391).
// macOS's VideoToolbox waits for ever on its decoding service on such a
// slice (macOS 26.5, ImageIO through VTTileDecompressionSession: the call
// never returns, the thread blocks in
// xpc_connection_send_message_with_reply_sync; at 0% CPU for points past the
// data, and for the other two with the service spinning a core, logging
// "Calculated substream index 2 for CTB 0x2 is out of bounds (0, 2)"
// without end), so the file is refused before ImageIO sees it. A slice of
// no entry points where its CTBs span rows or tiles, which the
// specification leaves invalid too, ImageIO decodes: it is left to it.
//
// Read from the specifications: the boxes of ISO/IEC 14496-12 and
// 23008-12 (meta, iinf, iloc, iprp, ipco, ipma, idat), the decoder
// configuration of ISO/IEC 14496-15 (hvcC), and of H.265 (ISO/IEC
// 23008-2) the parameter sets and the slice segment header up to its entry
// points (7.3.2.2, 7.3.2.3, 7.3.6.1, 7.3.7). Every hvc1 item of the file is
// read. Every I slice segment it reads with entry points is judged when its
// end is known: the next segment's address when that one is of its picture,
// else the picture's end (a segment of another picture, a header giving no
// address, the item's end, a unit cut short whose header gives none), against
// copies of the SPS, PPS and tile lists taken when the segment was read
// (7.4.2.4.2: an active set keeps its content within a picture). What
// breaks the syntax where the guard must read it is errc::corrupt too: a
// slice header with a value outside its range or running past its unit, a
// slice unit cut short by its item's end. What the guard does not read is
// left to ImageIO, which judges the file as before: a box cut short, an
// extension it does not parse, a slice of a P or B type or of a PPS it does
// not have, an item built from other items' data. Its work is linear in the
// file: items overlapping past four times its size (no encoder writes them)
// are errc::unsupported.
namespace sgcl::inline v1::codec::detail {
    SGCL_API uint32_t heif_be(const uint8_t* p, unsigned n) noexcept;

    SGCL_API uint64_t heif_be64(const uint8_t* p, unsigned n) noexcept;

    SGCL_INLINE_HOT constexpr uint32_t heif_fourcc(const char (&s)[5]) noexcept {
        return uint32_t(uint8_t(s[0])) << 24 | uint32_t(uint8_t(s[1])) << 16 | uint32_t(uint8_t(s[2])) << 8 | uint8_t(s[3]);
    }

    // A box of ISO/IEC 14496-12 4.2: its type, where its body starts and
    // where it ends
    struct HeifBox {
        uint32_t type = 0;
        size_t body = 0;
        size_t end = 0;
    };

    // The boxes one after another in [at, end); stops at the first that
    // does not fit (a size below its header or past the parent)
    class HeifBoxes {
    public:
        SGCL_INLINE_HOT HeifBoxes(const uint8_t* p, size_t at, size_t end) noexcept
        : _p(p), _at(at), _end(end) {
        }

        SGCL_API bool next(HeifBox& b) noexcept;

    private:
        const uint8_t* _p;
        size_t _at;
        size_t _end;
    };

    // The bits of an HEVC NAL unit's payload (after its two-byte header),
    // emulation prevention bytes skipped (H.265 7.3.1.1), with the offset
    // of the next byte in the NAL unit itself, prevention bytes counted
    class HevcBits {
    public:
        SGCL_INLINE_HOT HevcBits(const uint8_t* nal, size_t size) noexcept
        : _p(nal), _n(size), _at(size < 2 ? size : 2) {
        }

        SGCL_API uint32_t bit() noexcept;

        uint32_t bits(unsigned n) noexcept {
            uint32_t v = 0;
            for (unsigned i = 0; i < n; ++i) {
                v = v << 1 | bit();
            }
            return v;
        }

        // ue(v); a code of more than 31 leading zeros is no value of the
        // syntax and stops the reading
        SGCL_API uint32_t ue() noexcept;

        SGCL_INLINE_HOT int32_t se() noexcept {
            const uint32_t k = ue();
            return k & 1 ? int32_t((k >> 1) + 1) : -int32_t(k >> 1);
        }

        // byte_alignment(): the rest of the byte the reading stands in
        SGCL_INLINE_HOT void align() noexcept {
            _left = 0;
        }

        // The reading went past the end of the unit, or met a code no
        // value of the syntax has
        SGCL_INLINE_HOT bool over() const noexcept {
            return _over;
        }

        void fail() noexcept {
            _over = true;
        }

        // The offset in the unit of the next byte not yet read
        SGCL_INLINE_HOT size_t offset() const noexcept {
            return _at;
        }

        SGCL_INLINE_HOT size_t size() const noexcept {
            return _n;
        }

    private:
        const uint8_t* _p;
        size_t _n;
        size_t _at;
        unsigned _zeros = 0;
        unsigned _left = 0;
        uint8_t _byte = 0;
        bool _over = false;
    };

    // Ceil(Log2(n)) of the syntax's u(v) lengths
    SGCL_API unsigned hevc_ceil_log2(uint32_t n) noexcept;

    // What a slice segment header needs of a sequence parameter set
    // (7.3.2.2.1), read up to strong_intra_smoothing_enabled_flag
    struct HevcSps {
        bool valid = false;
        bool separate_colour_plane = false;
        uint32_t chroma_format_idc = 0;
        uint32_t pic_size_in_ctbs = 0;
        uint32_t width_in_ctbs = 0, height_in_ctbs = 0;
        uint32_t bit_depth_luma_minus8 = 0;
        unsigned log2_max_poc_lsb = 0;
        bool sample_adaptive_offset = false;
        uint32_t num_short_term_ref_pic_sets = 0;
        uint8_t num_delta_pocs[64] = {};
        bool long_term_ref_pics_present = false;
        uint32_t num_long_term_ref_pics_sps = 0;
        bool temporal_mvp = false;
    };

    // What a slice segment header needs of a picture parameter set
    // (7.3.2.3.1, with its range and screen content extensions); valid
    // only when it was read to the end of what the header needs
    struct HevcPps {
        bool valid = false;
        uint32_t sps_id = 0;
        bool dependent_slice_segments = false;
        bool output_flag_present = false;
        unsigned num_extra_slice_header_bits = 0;
        int32_t init_qp_minus26 = 0;
        bool slice_chroma_qp_offsets_present = false;
        bool tiles = false;
        bool entropy_coding_sync = false;
        // the tiles (7.3.2.3.1): their counts and spacing (an explicit
        // one's lists in a HevcTileSpacing beside)
        uint32_t tile_columns = 1, tile_rows = 1;
        bool uniform_spacing = true;
        bool loop_filter_across_slices = false;
        bool deblocking_override = false;
        bool deblocking_disabled = false;
        bool slice_header_extension = false;
        bool chroma_qp_offset_list = false;
        bool slice_act_qp_offsets = false;
    };

    // profile_tier_level(1, max_sub_layers_minus1) (7.3.3): skipped
    SGCL_API void hevc_skip_ptl(HevcBits& r, unsigned max_sub_layers_minus1) noexcept;

    // scaling_list_data() (7.3.4): skipped
    SGCL_API void hevc_skip_scaling_list(HevcBits& r) noexcept;

    // The delta POCs of the short-term sets of an SPS, as 7.4.8 derives
    // them: what a later set predicted from one needs
    struct HevcRps {
        uint8_t negative = 0;
        uint8_t positive = 0;
        int32_t s0[16] = {};
        int32_t s1[16] = {};
    };

    // st_ref_pic_set(idx) (7.3.7) and its derivation (7.4.8); sets holds
    // the sets 0..num-1 of the SPS. False when it breaks a range of the
    // syntax (more than 16 pictures on a side)
    SGCL_API bool hevc_st_ref_pic_set(HevcBits& r, uint32_t idx, uint32_t num, const HevcRps* sets, HevcRps& out) noexcept;

    // st_ref_pic_set(num_short_term_ref_pic_sets) of a slice header read
    // past: a set predicted from one of the SPS needs only that set's count
    SGCL_API bool hevc_skip_st_ref_pic_set(HevcBits& r, const HevcSps& s) noexcept;

    // seq_parameter_set_rbsp() of the base layer up to what a slice header
    // needs; the id it has, or -1 when it cannot be read
    SGCL_API int hevc_read_sps(const uint8_t* nal, size_t size, HevcSps& s);

    // Explicit tile spacing (7.3.2.3.1): where each column and row starts,
    // in CTBs (the last ends at the picture's edge, which the SPS gives)
    struct HevcTileSpacing {
        std::vector<uint64_t> column_starts, row_starts;
    };

    // pic_parameter_set_rbsp() up to what a slice header needs; the id it
    // has, or -1 when it cannot be read (a multilayer or 3D extension,
    // which may change what the screen content one holds, among them).
    // An explicit spacing's lists go to `spacing` when it is given
    SGCL_API int hevc_read_pps(const uint8_t* nal, size_t size, HevcPps& p, HevcTileSpacing* spacing = nullptr);

    // The parameter sets an item's slices refer to: its hvcC's, then the
    // ones among its own NAL units. One for
    // all the items of a file, cleared for each; `spacing` made (one for
    // each PPS id) when a PPS of explicit tile spacing comes
    struct HevcSets {
        std::vector<HevcSps> sps = std::vector<HevcSps>(16);
        std::vector<HevcPps> pps = std::vector<HevcPps>(64);
        std::vector<HevcTileSpacing> spacing;

        SGCL_API void add(const uint8_t* nal, size_t size);

        void clear() noexcept {
            for (HevcSps& s : sps) {
                s.valid = false;
            }
            for (HevcPps& p : pps) {
                p.valid = false;
            }
        }
    };

    // The tiles of a picture (6.5.1) as a PPS divides its SPS's CTBs: the
    // tile scan's address of a CTB and the substream of its data that holds
    // it (7.4.7.1), in O(1) for uniform spacing and O(log) for explicit
    class HevcTiles {
    public:
        // False when the PPS's tiles do not fit the picture (more columns
        // or rows than CTBs, explicit sizes past its edge, or no lists for
        // an explicit spacing)
        SGCL_API bool set(const HevcSps& s, const HevcPps& p, const HevcTileSpacing* spacing) noexcept;

        // CtbAddrRsToTs (6-5) of a CTB of the picture
        SGCL_API uint64_t ts_of(uint64_t rs) const noexcept;

        // The substream of the CTB at a tile-scan address, numbered in the
        // order of the scan: a CTB row of the picture (wavefronts alone), a
        // tile (tiles alone), a CTB row of a tile (both)
        SGCL_API uint64_t substream(uint64_t ts) const noexcept;

    private:
        uint64_t column_start(uint64_t i) const noexcept;
        uint64_t row_start(uint64_t i) const noexcept;
        uint64_t column_of(uint64_t x) const noexcept;
        uint64_t row_of(uint64_t y) const noexcept;

        const HevcTileSpacing* _spacing = nullptr;   // explicit spacing, or null
        uint64_t _w = 0, _h = 0, _columns = 1, _rows = 1;
        bool _tiles = false, _wavefronts = false;
    };

    // A slice segment header as the guard reads it (7.3.6.1)
    struct HevcSlice {
        bool addressed = false;   // its PPS and SPS known, its address read
        bool first = false;       // first_slice_segment_in_pic_flag
        uint32_t pps_id = 0;
        uint64_t address = 0;     // slice_segment_address, in raster scan
        bool counted = false;     // read to its entry points (tiles or wavefronts on)
        uint32_t points = 0;      // num_entry_point_offsets
        bool past_end = false;    // an entry point at or past the end of its data
        bool qp_outside = false;  // SliceQpY outside -QpBdOffsetY..51 (7.4.7.1)
        // the header breaks its syntax where the guard reads it: a value
        // outside its range (a PPS id past 63, an address past the
        // picture, a slice type past 2, an offset length past 32 bits), or
        // the reading runs past the unit before the entry points
        bool damaged = false;
    };

    // A slice segment's header to its entry points, against its data
    // (7.4.7.1: the subsets of the data lie one after another in it, each
    // of at least a byte: past_end when one starts at or past its end). A
    // header that cannot be read, or one of a P or B slice, is not counted
    SGCL_API HevcSlice hevc_read_slice(const uint8_t* nal, size_t size, const HevcSets& sets) noexcept;

    inline bool hevc_entry_points_past_end(const uint8_t* nal, size_t size, const HevcSets& sets) noexcept {
        return hevc_read_slice(nal, size, sets).past_end;
    }

    // The substreams a slice segment's CTBs need, from its address to the
    // raster address `end` (the next segment's, or the picture's size):
    // 0 when the tiles do not fit the picture or the segment ends before it
    // starts (no judgement)
    SGCL_API uint64_t hevc_substreams(const HevcSps& s, const HevcPps& p, const HevcTileSpacing* spacing, uint64_t address,
                                      uint64_t end) noexcept;

    // Where an item's data lies (iloc, ISO/IEC 14496-12 8.11.3): its
    // construction method and its extents, an index into the list of all
    struct HeifLocation {
        uint32_t id = 0;
        unsigned method = 0;
        uint64_t base = 0;
        size_t first = 0;
        size_t count = 0;
        bool same = false;   // its extents are one extent, count times (iloc's index, offset and length of 0 bytes)
    };

    struct HeifExtent {
        uint64_t offset = 0;
        uint64_t length = 0;
    };

    struct HeifAssociation {
        uint32_t item = 0;
        uint32_t property = 0;   // 1-based, into ipco
    };

    // The boxes of a file's meta the guard reads
    struct HeifMeta {
        std::vector<uint32_t> hevc_items;   // infe: hvc1 or hev1
        std::vector<HeifLocation> locations;
        std::vector<HeifExtent> extents;
        std::vector<HeifBox> properties;
        std::vector<HeifAssociation> associations;
        size_t idat = 0;
        size_t idat_end = 0;
        bool has_idat = false;
    };

    SGCL_API void heif_read_iinf(const uint8_t* p, const HeifBox& box, HeifMeta& m);

    SGCL_API void heif_read_iloc(const uint8_t* p, const HeifBox& box, HeifMeta& m);

    SGCL_API void heif_read_ipma(const uint8_t* p, const HeifBox& box, HeifMeta& m);

    // An item's data as the guard reads it: in place when it is one
    // extent, else its extents one after another, never more bytes than
    // the file has; false when it lies elsewhere (construction method 2)
    // or outside the file
    SGCL_API bool heif_item_data(const uint8_t* p, size_t size, const HeifMeta& m, const HeifLocation& l, std::vector<uint8_t>& joined,
                               const uint8_t*& data, size_t& length, size_t& at);

    // The guard: errc::corrupt for a file with an HEVC slice whose entry
    // points lie past its data or are fewer than its CTBs need, whose QP
    // lies outside its range, whose header cannot be read or which its
    // item's end cuts short, at the offset of its NAL unit (0 when its item
    // lies in pieces); nullopt for everything else
    SGCL_API optional<error> heif_guard(const uint8_t* p, size_t size) noexcept;
}
