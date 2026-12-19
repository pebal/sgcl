//------------------------------------------------------------------------------
// SGCL: a C++20 application platform
// Copyright (c) 2022-2026 Sebastian Nibisz
// SPDX-License-Identifier: Apache-2.0
//------------------------------------------------------------------------------
// The HEVC syntax heif_guard reads (src/codec/detail/heif_guard.h), the
// paths no file of the other tests and no fuzz seed reached (quality-1 Q8:
// 45 % of the guard never ran): scaling_list_data (H.265 7.3.4), the
// short-term reference picture sets and their prediction from another set
// (7.3.7 and the derivation of 7.4.8, equations 7-61 and 7-62), the
// sequence and picture parameter sets with those, the long-term pictures,
// the tiles, the range and screen content extensions of the PPS, and a
// slice segment header of a CRA picture that has them all (7.3.6.1) up to
// its entry points. The units are written here bit by bit from the
// syntax tables; every expected value is the table's or the derivation's,
// worked by hand in the comments. The whole files (a HEIF of one hvc1
// item) are the fuzz seeds tests/codec/fuzz/seeds/heif_decode/guard_*:
// SGCL_HEIF_GUARD_SEEDS=<dir> writes them there again.
#include <tests/codec/common.h>
#include <src/codec/detail/heif_guard.h>
#include <tests/source_root.h>

#include <algorithm>
#include <bit>
#include <cstdlib>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

using namespace sgcl;
using namespace sgcl::codec::detail;

namespace {
    // Bits most significant first, as H.265 writes them (7.2), and the
    // codes of 9.2: ue(v), se(v)
    struct Bits {
        std::vector<uint8_t> out;
        size_t n = 0;

        void bit(unsigned b) {
            if (n % 8 == 0) {
                out.push_back(0);
            }
            if (b) {
                out.back() = uint8_t(out.back() | (0x80u >> (n % 8)));
            }
            ++n;
        }

        void bits(uint64_t v, unsigned k) {
            for (unsigned i = k; i-- > 0;) {
                bit(unsigned(v >> i) & 1);
            }
        }

        void ue(uint32_t v) {
            const uint64_t x = uint64_t(v) + 1;
            const unsigned len = unsigned(std::bit_width(x));
            bits(0, len - 1);
            bits(x, len);
        }

        void se(int32_t v) {
            ue(v > 0 ? uint32_t(2 * v - 1) : uint32_t(-2 * int64_t(v)));
        }

        // rbsp_trailing_bits(): a one, zeros to the byte
        void trailing() {
            bit(1);
            while (n % 8) {
                bit(0);
            }
        }
    };

    // A NAL unit: its two-byte header (7.3.1.2: the type, layer 0,
    // TemporalId 0) and the payload with emulation prevention bytes
    // (7.4.2: 0x03 after two zeros before a byte of 0 to 3)
    std::string nal(unsigned type, const Bits& payload) {
        std::string s{char(type << 1), char(0x01)};
        unsigned zeros = 0;
        for (uint8_t b : payload.out) {
            if (zeros >= 2 && b <= 3) {
                s += char(3);
                zeros = 0;
            }
            s += char(b);
            zeros = b == 0 ? zeros + 1 : 0;
        }
        return s;
    }

    HevcBits reader(const std::string& unit) {
        return HevcBits(reinterpret_cast<const uint8_t*>(unit.data()), unit.size());
    }

    // scaling_list_data() of every kind (7.3.4): for each sizeId (0..3) and
    // matrixId (0..5, step 3 for sizeId 3), pred_mode_flag 0 and a delta,
    // or 1 and the coefficients: min(64, 1 << (4 + 2 sizeId)) of them, a
    // DC first for sizeId 2 and 3. Alternating here, each value its own
    void scaling_list(Bits& b) {
        unsigned k = 0;
        for (unsigned size_id = 0; size_id < 4; ++size_id) {
            for (unsigned matrix_id = 0; matrix_id < 6; matrix_id += size_id == 3 ? 3 : 1, ++k) {
                if (k % 2 == 0) {
                    b.bit(0);
                    b.ue(matrix_id % 2);   // scaling_list_pred_matrix_id_delta
                } else {
                    b.bit(1);
                    if (size_id > 1) {
                        b.se(int32_t(k) - 7);   // scaling_list_dc_coef_minus8
                    }
                    const unsigned coefs = std::min(64u, 1u << (4 + 2 * size_id));
                    for (unsigned i = 0; i < coefs; ++i) {
                        b.se(int32_t(i % 7) - 3);   // scaling_list_delta_coef
                    }
                }
            }
        }
    }

    // The three short-term sets of the SPS below (st_ref_pic_set(i), 7.3.7):
    //   set 0, explicit: two before (delta_poc_s0_minus1 0, 1: -1, -3) and
    //     one after (delta_poc_s1_minus1 1: +2), all used
    //   set 1, from set 0 (idx 1 < num: no delta_idx_minus1, RefRpsIdx 0),
    //     delta_rps_sign 1, abs_delta_rps_minus1 0: deltaRps = -1; the
    //     four flags (NumDeltaPocs[0] + 1) all used
    //   set 2, from set 1, delta_rps_sign 0, abs_delta_rps_minus1 1:
    //     deltaRps = +2; flags j = 0..4 used but j = 1 (used 0, use_delta 0)
    void three_sets(Bits& b) {
        b.ue(2);
        b.ue(1);
        b.ue(0), b.bit(1);
        b.ue(1), b.bit(1);
        b.ue(1), b.bit(1);
        b.bit(1);   // inter_ref_pic_set_prediction_flag
        b.bit(1), b.ue(0);
        for (int j = 0; j < 4; ++j) {
            b.bit(1);
        }
        b.bit(1);
        b.bit(0), b.ue(1);
        for (int j = 0; j < 5; ++j) {
            b.bit(j != 1);
            if (j == 1) {
                b.bit(0);   // use_delta_flag
            }
        }
    }

    std::string sps_unit() {
        Bits b;
        b.bits(0, 4);   // sps_video_parameter_set_id
        b.bits(0, 3);   // sps_max_sub_layers_minus1
        b.bit(1);       // sps_temporal_id_nesting_flag
        b.bits(0x01, 8), b.bits(0x60000000u, 32), b.bits(0, 32), b.bits(0, 16), b.bits(90, 8);   // profile_tier_level(1, 0)
        b.ue(0);        // sps_seq_parameter_set_id
        b.ue(1);        // chroma_format_idc 4:2:0
        b.ue(64), b.ue(64);
        b.bit(0);       // conformance_window_flag
        b.ue(0), b.ue(0);   // bit depths
        b.ue(4);        // log2_max_pic_order_cnt_lsb_minus4: 8 bits
        b.bit(1);       // sps_sub_layer_ordering_info_present_flag
        b.ue(1), b.ue(0), b.ue(0);
        b.ue(0), b.ue(1);   // log2_min_luma_coding_block_size_minus3, the difference: CTBs of 16, 4 × 4 of them
        b.ue(0), b.ue(2), b.ue(1), b.ue(1);
        b.bit(1), b.bit(1);   // scaling_list_enabled_flag, sps_scaling_list_data_present_flag
        scaling_list(b);
        b.bit(0);       // amp_enabled_flag
        b.bit(1);       // sample_adaptive_offset_enabled_flag
        b.bit(1);       // pcm_enabled_flag
        b.bits(0x77, 8), b.ue(0), b.ue(0), b.bit(0);
        b.ue(3);        // num_short_term_ref_pic_sets
        three_sets(b);
        b.bit(1);       // long_term_ref_pics_present_flag
        b.ue(2);        // num_long_term_ref_pics_sps
        b.bits(5, 8), b.bit(1);
        b.bits(6, 8), b.bit(0);
        b.bit(1);       // sps_temporal_mvp_enabled_flag
        b.bit(0);       // strong_intra_smoothing_enabled_flag
        b.bit(0);       // vui_parameters_present_flag
        b.bit(0);       // sps_extension_present_flag
        b.trailing();
        return nal(33, b);
    }

    std::string pps_unit() {
        Bits b;
        b.ue(0), b.ue(0);   // pps_pic_parameter_set_id, pps_seq_parameter_set_id
        b.bit(1);           // dependent_slice_segments_enabled_flag
        b.bit(1);           // output_flag_present_flag
        b.bits(2, 3);       // num_extra_slice_header_bits
        b.bit(0), b.bit(0);
        b.ue(0), b.ue(0);
        b.se(0);
        b.bit(0);           // constrained_intra_pred_flag
        b.bit(1);           // transform_skip_enabled_flag
        b.bit(1), b.ue(0);  // cu_qp_delta_enabled_flag, diff_cu_qp_delta_depth
        b.se(0), b.se(0);
        b.bit(1);           // pps_slice_chroma_qp_offsets_present_flag
        b.bit(0), b.bit(0), b.bit(0);
        b.bit(1);           // tiles_enabled_flag
        b.bit(1);           // entropy_coding_sync_enabled_flag
        b.ue(1), b.ue(1);   // num_tile_columns_minus1, num_tile_rows_minus1
        b.bit(0);           // uniform_spacing_flag
        b.ue(0), b.ue(0);   // column_width_minus1[0], row_height_minus1[0]
        b.bit(1);           // loop_filter_across_tiles_enabled_flag
        b.bit(1);           // pps_loop_filter_across_slices_enabled_flag
        b.bit(1);           // deblocking_filter_control_present_flag
        b.bit(1), b.bit(0); // deblocking_filter_override_enabled_flag, pps_deblocking_filter_disabled_flag
        b.se(1), b.se(-1);
        b.bit(1);           // pps_scaling_list_data_present_flag
        scaling_list(b);
        b.bit(0);           // lists_modification_present_flag
        b.ue(0);
        b.bit(1);           // slice_segment_header_extension_present_flag
        b.bit(1);           // pps_extension_present_flag
        b.bit(1), b.bit(0), b.bit(0), b.bit(1), b.bits(0, 4);   // range, multilayer, 3d, scc, 4 bits
        b.ue(0);            // log2_max_transform_skip_block_size_minus2
        b.bit(0);           // cross_component_prediction_enabled_flag
        b.bit(1);           // chroma_qp_offset_list_enabled_flag
        b.ue(0), b.ue(1);   // diff_cu_chroma_qp_offset_depth, chroma_qp_offset_list_len_minus1
        b.se(1), b.se(-1), b.se(2), b.se(-2);
        b.ue(0), b.ue(0);   // log2_sao_offset_scale_luma, chroma
        b.bit(0);           // pps_curr_pic_ref_enabled_flag
        b.bit(1);           // residual_adaptive_colour_transform_enabled_flag
        b.bit(1);           // pps_slice_act_qp_offsets_present_flag
        b.se(0), b.se(0), b.se(0);
        b.bit(0);           // pps_palette_predictor_initializers_present_flag
        b.trailing();
        return nal(34, b);
    }

    // A slice segment of a CRA picture (type 21), an I slice, not the
    // first of its picture, with what the sets above make it carry: its own
    // short-term set predicted from set 1 of the SPS (idx 3 = num: inter
    // flag, delta_idx_minus1 1: RefRpsIdx 3 - 2 = 1, whose NumDeltaPocs is 4,
    // so five flags), two long-term pictures (one of the SPS's, one of its
    // own), SAO, its chroma, ACT and list offsets, an override of the
    // deblocking, the loop filter flag, one entry point of `offset` + 1
    // bytes into its data (none when `point` is false), a header extension
    // of two bytes, then `data` bytes of slice data. At CTB `address` (5:
    // the first of the last tile, x 1 and y 1 of the 4 × 4) and of
    // slice_qp_delta `qp`; or the first of a picture
    std::string slice_unit(uint32_t offset, size_t data, uint32_t address = 5, bool point = true, int32_t qp = -3, bool first = false) {
        Bits b;
        b.bit(first);       // first_slice_segment_in_pic_flag
        b.bit(0);           // no_output_of_prior_pics_flag (types 16..23)
        b.ue(0);            // slice_pic_parameter_set_id
        if (!first) {
            b.bit(0);           // dependent_slice_segment_flag
            b.bits(address, 4); // slice_segment_address: Ceil(Log2(16)) bits
        }
        b.bits(0, 2);       // slice_reserved_flag × num_extra_slice_header_bits
        b.ue(2);            // slice_type I
        b.bit(1);           // pic_output_flag
        b.bits(7, 8);       // slice_pic_order_cnt_lsb
        b.bit(0);           // short_term_ref_pic_set_sps_flag
        b.bit(1);           // inter_ref_pic_set_prediction_flag
        b.ue(1);            // delta_idx_minus1
        b.bit(0), b.ue(0);  // delta_rps_sign, abs_delta_rps_minus1
        for (int j = 0; j < 5; ++j) {
            b.bit(j != 2);
            if (j == 2) {
                b.bit(1);   // use_delta_flag
            }
        }
        b.ue(1), b.ue(1);   // num_long_term_sps, num_long_term_pics
        b.bits(1, 1);       // lt_idx_sps[0]: Ceil(Log2(2)) bits
        b.bit(1), b.ue(3);  // delta_poc_msb_present_flag, delta_poc_msb_cycle_lt
        b.bits(9, 8), b.bit(1);   // poc_lsb_lt[1], used_by_curr_pic_lt_flag[1]
        b.bit(0);           // delta_poc_msb_present_flag
        b.bit(1);           // slice_temporal_mvp_enabled_flag
        b.bit(1), b.bit(0); // slice_sao_luma_flag, slice_sao_chroma_flag
        b.se(qp);           // slice_qp_delta
        b.se(1), b.se(-1);  // slice_cb_qp_offset, slice_cr_qp_offset
        b.se(0), b.se(0), b.se(0);   // slice_act_y/cb/cr_qp_offset
        b.bit(1);           // cu_chroma_qp_offset_enabled_flag
        b.bit(1), b.bit(0); // deblocking_filter_override_flag, slice_deblocking_filter_disabled_flag
        b.se(0), b.se(0);
        b.bit(1);           // slice_loop_filter_across_slices_enabled_flag
        b.ue(point ? 1 : 0);   // num_entry_point_offsets
        if (point) {
            b.ue(7);            // offset_len_minus1: 8 bits
            b.bits(offset, 8);  // entry_point_offset_minus1[0]
        }
        b.ue(2), b.bits(0xAB, 8), b.bits(0xCD, 8);   // slice_segment_header_extension_length and its bytes
        b.bit(1);           // byte_alignment(): a one, zeros
        while (b.n % 8) {
            b.bit(0);
        }
        for (size_t i = 0; i < data; ++i) {
            b.bits(0x80 | (i & 0x7F), 8);   // slice data: no zero bytes, no prevention bytes among them
        }
        return nal(21, b);
    }

    HevcSets sets_of(const std::string& sps, const std::string& pps) {
        HevcSets s;
        s.add(reinterpret_cast<const uint8_t*>(sps.data()), sps.size());
        s.add(reinterpret_cast<const uint8_t*>(pps.data()), pps.size());
        return s;
    }

    std::string be(uint64_t v, unsigned n) {
        std::string s;
        for (unsigned i = n; i-- > 0;) {
            s += char(v >> (8 * i));
        }
        return s;
    }

    std::string box(const char* type, const std::string& body) {
        return be(8 + body.size(), 4) + type + body;
    }

    // A HEIF of one hvc1 item (ISO/IEC 23008-12): ftyp; meta with iinf
    // (infe version 2, item 1 of type hvc1), iloc (version 0, offsets and
    // lengths of 4 bytes, one extent), iprp with ipco (the hvcC: ISO/IEC
    // 14496-15 8.3.3.1, NAL lengths of 4 bytes, an array of the SPS and
    // one of the PPS) and ipma; mdat with the slices, each after its length
    std::string heif_of(const std::vector<std::string>& slices) {
        const std::string sps = sps_unit(), pps = pps_unit();
        std::string hvcc(21, '\0');
        hvcc[0] = 1;   // configurationVersion
        hvcc += char(0xFC | 3);   // lengthSizeMinusOne
        hvcc += char(2);          // numOfArrays
        for (const std::string* u : {&sps, &pps}) {
            hvcc += char(0x80 | (u == &sps ? 33 : 34)) + be(1, 2) + be(u->size(), 2) + *u;
        }
        const std::string ftyp = box("ftyp", std::string("heic") + be(0, 4) + "mif1heic");
        const std::string iinf = box("iinf", be(0, 4) + be(1, 2) + box("infe", std::string("\x02\0\0\0", 4) + be(1, 2) + be(0, 2) + "hvc1" + std::string(1, '\0')));
        const std::string iprp = box("iprp", box("ipco", box("hvcC", hvcc)) + box("ipma", be(0, 4) + be(1, 4) + be(1, 2) + char(1) + char(0x81)));
        std::string payload;
        for (const std::string& slice : slices) {
            payload += be(slice.size(), 4) + slice;
        }
        auto meta_with = [&](uint32_t offset) {
            const std::string iloc = box("iloc", be(0, 4) + char(0x44) + char(0x00) + be(1, 2) + be(1, 2) + be(0, 2) + be(1, 2) + be(offset, 4) + be(payload.size(), 4));
            return box("meta", be(0, 4) + iinf + iloc + iprp);
        };
        const uint32_t offset = uint32_t(ftyp.size() + meta_with(0).size() + 8);
        return ftyp + meta_with(offset) + box("mdat", payload);
    }

    void save_seed(const std::string& name, const std::string& file) {
        if (const char* dir = std::getenv("SGCL_HEIF_GUARD_SEEDS")) {
            std::ofstream(std::string(dir) + "/" + name, std::ios::binary).write(file.data(), std::streamsize(file.size()));
        }
    }
}

// The scaling lists of every size and matrix, each of either kind, read
// past to the byte after them: a marker of 8 bits written after the data
// reads back, and nothing was read past the unit
TEST(CodecHeifGuard_Tests, ScalingListDataIsReadPastWhole) {
    Bits b;
    scaling_list(b);
    b.bits(0xA5, 8);
    b.trailing();
    const std::string unit = nal(33, b);
    HevcBits r = reader(unit);
    hevc_skip_scaling_list(r);
    EXPECT_EQ(r.bits(8), 0xA5u);
    EXPECT_FALSE(r.over());
}

// The three sets of the SPS through st_ref_pic_set and 7.4.8:
//   set 0: S0 = {-1, -3}, S1 = {+2}
//   set 1 (deltaRps -1 from set 0, every flag used): equation 7-61, S0:
//     from S1 of the reference, last first: 2 - 1 = 1, not below 0; then
//     deltaRps itself, -1; then S0 + deltaRps in order: -2, -4. 7-62, S1:
//     S0 + deltaRps from the last: -4, -2, none above 0; deltaRps not above
//     0; S1 + deltaRps: 1. S0 = {-1, -2, -4}, S1 = {1}
//   set 2 (deltaRps +2 from set 1, flag j = 1 off): S0: from S1 last first:
//     1 + 2 = 3, no; deltaRps not below 0; S0 + 2 in order: 1 no, 0 no (and
//     j = 1 off), -2 yes (j = 2). S1: S0 + 2 from the last: -2 no, 0 no,
//     1 yes (j = 0); deltaRps 2 (j = NumDeltaPocs = 4 on); S1 + 2: 3 (j = 3).
//     S0 = {-2}, S1 = {1, 2, 3}
TEST(CodecHeifGuard_Tests, ShortTermSetsAndTheirPrediction) {
    Bits b;
    three_sets(b);
    b.trailing();
    const std::string unit = nal(33, b);
    HevcBits r = reader(unit);
    HevcRps sets[3];
    for (uint32_t i = 0; i < 3; ++i) {
        ASSERT_TRUE(hevc_st_ref_pic_set(r, i, 3, sets, sets[i])) << i;
    }
    EXPECT_EQ(sets[0].negative, 2u);
    EXPECT_EQ(sets[0].positive, 1u);
    EXPECT_EQ(sets[0].s0[0], -1);
    EXPECT_EQ(sets[0].s0[1], -3);
    EXPECT_EQ(sets[0].s1[0], 2);
    ASSERT_EQ(sets[1].negative, 3u);
    ASSERT_EQ(sets[1].positive, 1u);
    EXPECT_EQ(sets[1].s0[0], -1);
    EXPECT_EQ(sets[1].s0[1], -2);
    EXPECT_EQ(sets[1].s0[2], -4);
    EXPECT_EQ(sets[1].s1[0], 1);
    ASSERT_EQ(sets[2].negative, 1u);
    ASSERT_EQ(sets[2].positive, 3u);
    EXPECT_EQ(sets[2].s0[0], -2);
    EXPECT_EQ(sets[2].s1[0], 1);
    EXPECT_EQ(sets[2].s1[1], 2);
    EXPECT_EQ(sets[2].s1[2], 3);
    // a set predicted from one past the first (delta_idx past idx, as a
    // slice header may say) is no set; more than 16 pictures a side neither
    Bits far;
    far.bit(1), far.ue(3), far.bit(0), far.ue(0);
    far.trailing();
    const std::string far_unit = nal(33, far);
    HevcBits fr = reader(far_unit);
    HevcRps out;
    EXPECT_FALSE(hevc_st_ref_pic_set(fr, 3, 3, sets, out));
    Bits many;
    many.ue(17), many.ue(0);
    many.trailing();
    const std::string many_unit = nal(33, many);
    HevcBits mr = reader(many_unit);
    EXPECT_FALSE(hevc_st_ref_pic_set(mr, 0, 1, sets, out));
}

// The SPS and the PPS above, read as far as a slice header needs them:
// the fields the syntax gives (64 × 64 in CTBs of 16: 16 of them, 4 × 4;
// the POC in 8 bits; the sets' NumDeltaPocs 3, 4 and 4; luma of 8 bits;
// init_qp_minus26 0; two columns and two rows of tiles, the first of each
// a CTB: columns and rows start at 0 and 1)
TEST(CodecHeifGuard_Tests, ParameterSetsWithTheirLists) {
    const std::string sps = sps_unit(), pps = pps_unit();
    HevcSps s;
    ASSERT_EQ(hevc_read_sps(reinterpret_cast<const uint8_t*>(sps.data()), sps.size(), s), 0);
    EXPECT_TRUE(s.valid);
    EXPECT_EQ(s.chroma_format_idc, 1u);
    EXPECT_EQ(s.pic_size_in_ctbs, 16u);
    EXPECT_EQ(s.width_in_ctbs, 4u);
    EXPECT_EQ(s.height_in_ctbs, 4u);
    EXPECT_EQ(s.bit_depth_luma_minus8, 0u);
    EXPECT_EQ(s.log2_max_poc_lsb, 8u);
    EXPECT_TRUE(s.sample_adaptive_offset);
    EXPECT_EQ(s.num_short_term_ref_pic_sets, 3u);
    EXPECT_EQ(s.num_delta_pocs[0], 3u);
    EXPECT_EQ(s.num_delta_pocs[1], 4u);
    EXPECT_EQ(s.num_delta_pocs[2], 4u);
    EXPECT_TRUE(s.long_term_ref_pics_present);
    EXPECT_EQ(s.num_long_term_ref_pics_sps, 2u);
    EXPECT_TRUE(s.temporal_mvp);
    HevcPps p;
    HevcTileSpacing lists;
    ASSERT_EQ(hevc_read_pps(reinterpret_cast<const uint8_t*>(pps.data()), pps.size(), p, &lists), 0);
    EXPECT_TRUE(p.valid);
    EXPECT_EQ(p.init_qp_minus26, 0);
    EXPECT_EQ(p.tile_columns, 2u);
    EXPECT_EQ(p.tile_rows, 2u);
    EXPECT_FALSE(p.uniform_spacing);
    EXPECT_EQ(lists.column_starts, (std::vector<uint64_t>{0, 1}));
    EXPECT_EQ(lists.row_starts, (std::vector<uint64_t>{0, 1}));
    EXPECT_TRUE(p.dependent_slice_segments);
    EXPECT_TRUE(p.output_flag_present);
    EXPECT_EQ(p.num_extra_slice_header_bits, 2u);
    EXPECT_TRUE(p.slice_chroma_qp_offsets_present);
    EXPECT_TRUE(p.tiles);
    EXPECT_TRUE(p.entropy_coding_sync);
    EXPECT_TRUE(p.loop_filter_across_slices);
    EXPECT_TRUE(p.deblocking_override);
    EXPECT_FALSE(p.deblocking_disabled);
    EXPECT_TRUE(p.slice_header_extension);
    EXPECT_TRUE(p.chroma_qp_offset_list);
    EXPECT_TRUE(p.slice_act_qp_offsets);
    // a PPS of the multilayer extension is not read (what it changes is not
    // parsed): -1
    Bits m;
    m.ue(1), m.ue(0);
    m.bit(0), m.bit(0), m.bits(0, 3), m.bit(0), m.bit(0);
    m.ue(0), m.ue(0), m.se(0);
    m.bit(0), m.bit(0), m.bit(0);   // constrained intra, transform skip, cu_qp_delta
    m.se(0), m.se(0);
    m.bit(0), m.bit(0), m.bit(0), m.bit(0);
    m.bit(0), m.bit(0);             // tiles, entropy coding sync
    m.bit(0), m.bit(0), m.bit(0), m.bit(0);   // loop filter, deblocking control, scaling list, lists modification
    m.ue(0);
    m.bit(0);                       // slice_segment_header_extension_present_flag
    m.bit(1);                       // pps_extension_present_flag
    m.bit(0), m.bit(1), m.bit(0), m.bit(0), m.bits(0, 4);   // the multilayer extension
    m.trailing();
    std::string cut = nal(34, m);
    HevcPps q;
    EXPECT_EQ(hevc_read_pps(reinterpret_cast<const uint8_t*>(cut.data()), cut.size(), q), -1);
}

// The slice header of a CRA picture read to its entry point (7.3.6.1): the
// one point at offset + 1 bytes into the slice's data (7.4.7.1: the
// subsets lie one after another, the last after the points): within the
// 20 bytes of data it is not past; at 20 bytes and beyond it is. Its set
// predicted from set 1 of the SPS reads five flags (NumDeltaPocs[1] + 1): a
// reading that took four would misplace every field after it
TEST(CodecHeifGuard_Tests, SliceHeaderOfACraPictureToItsEntryPoints) {
    const HevcSets sets = sets_of(sps_unit(), pps_unit());
    auto past = [&](uint32_t offset) {
        const std::string unit = slice_unit(offset, 20);
        return hevc_entry_points_past_end(reinterpret_cast<const uint8_t*>(unit.data()), unit.size(), sets);
    };
    EXPECT_FALSE(past(0));
    EXPECT_FALSE(past(18));   // the second subset: 1 byte, the last of the data
    EXPECT_TRUE(past(19));    // it would start at the data's end
    EXPECT_TRUE(past(200));
    // the same header cut before its points: not judged (ImageIO's)
    const std::string whole = slice_unit(19, 20);
    EXPECT_FALSE(hevc_entry_points_past_end(reinterpret_cast<const uint8_t*>(whole.data()), 6, sets));
}

// The guard over a whole file of that slice: refused at its NAL unit when
// the entry point lies at the data's end, nothing to say when within; the
// two files are the fuzz seeds of heif_decode (guard_*.heic). The slice
// starts at CTB 5 (x 1, y 1), the first of the last tile (columns 1..3,
// rows 1..3: tile-scan addresses 7..15) and wavefronts are on: a substream
// for each of that tile's rows its CTBs reach (7.4.7.1). Its one entry
// point gives two; within the file a second segment at CTB 13 (x 1, y 3,
// tile scan 13: the tile's last row) ends it after two rows. Alone, its
// CTBs run to the picture's end, three rows: refused (a list of entry
// points that stops short made VideoToolbox spin for ever); with no entry
// points at all it is left to ImageIO, which decodes such a slice
TEST(CodecHeifGuard_Tests, AFileOfSuchASlice) {
    const std::string within = heif_of({slice_unit(18, 20), slice_unit(0, 3, 13, false)});
    const std::string past = heif_of({slice_unit(19, 20)});
    save_seed("guard_cra_sets_lists_within.heic", within);
    save_seed("guard_cra_sets_lists_past.heic", past);
    EXPECT_FALSE(heif_guard(reinterpret_cast<const uint8_t*>(within.data()), within.size()).has_value());
    auto e = heif_guard(reinterpret_cast<const uint8_t*>(past.data()), past.size());
    ASSERT_TRUE(e.has_value());
    EXPECT_EQ(e->code(), codec::errc::corrupt);
    EXPECT_EQ(e->offset(), past.size() - slice_unit(19, 20).size());
    const std::string short_of_rows = heif_of({slice_unit(18, 20)});
    auto f = heif_guard(reinterpret_cast<const uint8_t*>(short_of_rows.data()), short_of_rows.size());
    ASSERT_TRUE(f.has_value());
    EXPECT_EQ(f->code(), codec::errc::corrupt);
    EXPECT_EQ(f->offset(), short_of_rows.size() - slice_unit(18, 20).size());
    // the next segment the first of another picture: it ends at the
    // picture's end too
    const std::string next_picture = heif_of({slice_unit(18, 20), slice_unit(0, 3, 0, false, -3, true)});
    auto g = heif_guard(reinterpret_cast<const uint8_t*>(next_picture.data()), next_picture.size());
    ASSERT_TRUE(g.has_value());
    EXPECT_EQ(g->offset(), f->offset());
    const std::string none = heif_of({slice_unit(0, 20, 5, false)});
    EXPECT_FALSE(heif_guard(reinterpret_cast<const uint8_t*>(none.data()), none.size()).has_value());
}

// slice_qp_delta (7.4.7.1): SliceQpY = 26 + init_qp_minus26 + the delta
// within -QpBdOffsetY..51; the PPS's init_qp_minus26 is 0 and the SPS's
// depth 8 bits (QpBdOffsetY 0): -26..25 taken, -27 and 26 and the
// fuzzer's -38168391 (a code of 53 bits, which made VideoToolbox spin for
// ever) refused, at the slice's NAL unit
TEST(CodecHeifGuard_Tests, SliceQpOutsideItsRange) {
    const HevcSets sets = sets_of(sps_unit(), pps_unit());
    for (int32_t qp : {-26, -3, 0, 25, -27, 26, -38168391}) {
        const std::string unit = slice_unit(18, 20, 5, true, qp);
        const HevcSlice slice = hevc_read_slice(reinterpret_cast<const uint8_t*>(unit.data()), unit.size(), sets);
        const bool outside = qp < -26 || qp > 25;
        EXPECT_EQ(slice.qp_outside, outside) << qp;
        EXPECT_EQ(slice.counted, !outside) << qp;
        const std::string file = heif_of({unit, slice_unit(0, 3, 13, false)});
        auto e = heif_guard(reinterpret_cast<const uint8_t*>(file.data()), file.size());
        ASSERT_EQ(e.has_value(), outside) << qp;
        if (e) {
            EXPECT_EQ(e->code(), codec::errc::corrupt);
            EXPECT_EQ(e->offset(), file.size() - unit.size() - 4 - slice_unit(0, 3, 13, false).size());
        }
    }
}

namespace {
    // The tile scan and the substreams by the specification's own loops,
    // over a picture of w × h CTBs: column and row boundaries (6-3, 6-4 for
    // uniform spacing), CtbAddrRsToTs (6-5), TileId (6-7); a CTB's
    // substream is its tile (tiles alone), its CTB row (wavefronts alone),
    // or its CTB row in its tile (both), numbered in the order the scan
    // meets them (7.4.7.1)
    struct Scan {
        std::vector<uint64_t> ts;          // by raster address
        std::vector<uint64_t> substream;   // by tile-scan address
    };

    Scan scan_of(uint32_t w, uint32_t h, const HevcPps& p, const HevcTileSpacing& x) {
        const uint32_t columns = p.tiles ? p.tile_columns : 1, rows = p.tiles ? p.tile_rows : 1;
        std::vector<uint32_t> col_bd(columns + 1, 0), row_bd(rows + 1, 0);
        for (uint32_t i = 0; i < columns; ++i) {
            const uint32_t width = !p.tiles || p.uniform_spacing ? ((i + 1) * w) / columns - (i * w) / columns
                                   : i + 1 < columns              ? uint32_t(x.column_starts[i + 1] - x.column_starts[i])
                                                                  : w - uint32_t(x.column_starts[i]);
            col_bd[i + 1] = col_bd[i] + width;
        }
        for (uint32_t j = 0; j < rows; ++j) {
            const uint32_t height = !p.tiles || p.uniform_spacing ? ((j + 1) * h) / rows - (j * h) / rows
                                    : j + 1 < rows                ? uint32_t(x.row_starts[j + 1] - x.row_starts[j])
                                                                  : h - uint32_t(x.row_starts[j]);
            row_bd[j + 1] = row_bd[j] + height;
        }
        Scan out;
        out.ts.resize(size_t(w) * h);
        std::vector<uint64_t> key(size_t(w) * h);   // by tile scan: tile and row
        for (uint32_t rs = 0; rs < w * h; ++rs) {
            const uint32_t x = rs % w, y = rs / w;
            uint32_t tx = 0, ty = 0;
            for (uint32_t i = 0; i < columns; ++i) {
                if (x >= col_bd[i]) {
                    tx = i;
                }
            }
            for (uint32_t j = 0; j < rows; ++j) {
                if (y >= row_bd[j]) {
                    ty = j;
                }
            }
            uint64_t v = 0;
            for (uint32_t i = 0; i < tx; ++i) {
                v += uint64_t(row_bd[ty + 1] - row_bd[ty]) * (col_bd[i + 1] - col_bd[i]);
            }
            for (uint32_t j = 0; j < ty; ++j) {
                v += uint64_t(w) * (row_bd[j + 1] - row_bd[j]);
            }
            v += uint64_t(y - row_bd[ty]) * (col_bd[tx + 1] - col_bd[tx]) + x - col_bd[tx];
            out.ts[rs] = v;
            const uint64_t tile = uint64_t(ty) * columns + tx;
            key[v] = !p.tiles ? y : !p.entropy_coding_sync ? tile << 32 : tile << 32 | y;
        }
        out.substream.resize(key.size());
        for (size_t t = 0; t < key.size(); ++t) {
            out.substream[t] = t == 0 ? 0 : out.substream[t - 1] + (key[t] != key[t - 1]);
        }
        return out;
    }
}

// HevcTiles and hevc_substreams against those loops, over every raster
// address and every segment (from each address to each later one in the
// tile scan, and to the picture's end) of pictures of 1 × 1 to 7 × 6 CTBs:
// wavefronts alone, uniform tiles, explicit tiles, tiles with wavefronts;
// layouts that do not fit the picture (more columns than CTBs across, an
// explicit column past its edge) give 0, no judgement
TEST(CodecHeifGuard_Tests, TilesAndSubstreamsAgainstTheSpecsLoops) {
    size_t checked = 0;
    for (uint32_t w = 1; w <= 7; ++w) {
        for (uint32_t h = 1; h <= 6; ++h) {
            HevcSps s;
            s.valid = true;
            s.width_in_ctbs = w;
            s.height_in_ctbs = h;
            s.pic_size_in_ctbs = w * h;
            std::vector<std::pair<HevcPps, HevcTileSpacing>> layouts;
            HevcPps wpp;
            wpp.entropy_coding_sync = true;
            layouts.push_back({wpp, {}});
            for (uint32_t c = 1; c <= std::min(w, 3u); ++c) {
                for (uint32_t r = 1; r <= std::min(h, 3u); ++r) {
                    for (bool sync : {false, true}) {
                        HevcPps u;
                        u.tiles = true;
                        u.entropy_coding_sync = sync;
                        u.tile_columns = c;
                        u.tile_rows = r;
                        layouts.push_back({u, {}});
                        // explicit: every column but the last one wide, every row but the last one high
                        HevcPps x = u;
                        x.uniform_spacing = false;
                        HevcTileSpacing lists;
                        for (uint32_t i = 0; i < c; ++i) {
                            lists.column_starts.push_back(i);
                        }
                        for (uint32_t j = 0; j < r; ++j) {
                            lists.row_starts.push_back(j);
                        }
                        layouts.push_back({x, lists});
                    }
                }
            }
            for (const auto& [p, lists] : layouts) {
                const Scan want = scan_of(w, h, p, lists);
                HevcTiles t;
                ASSERT_TRUE(t.set(s, p, &lists));
                for (uint32_t rs = 0; rs < w * h; ++rs) {
                    ASSERT_EQ(t.ts_of(rs), want.ts[rs]) << w << "x" << h << " rs " << rs;
                    for (uint32_t end = 0; end <= w * h; ++end) {
                        const uint64_t from = want.ts[rs], to = end == w * h ? w * h : want.ts[end];
                        const uint64_t expected = to > from ? want.substream[to - 1] - want.substream[from] + 1 : 0;
                        ASSERT_EQ(hevc_substreams(s, p, &lists, rs, end), expected) << w << "x" << h << " " << rs << ".." << end;
                        ++checked;
                    }
                }
            }
        }
    }
    EXPECT_GT(checked, size_t(100000));
    HevcSps s;
    s.valid = true;
    s.width_in_ctbs = 2;
    s.height_in_ctbs = 2;
    s.pic_size_in_ctbs = 4;
    HevcPps wide;
    wide.tiles = true;
    wide.tile_columns = 3;
    EXPECT_EQ(hevc_substreams(s, wide, nullptr, 0, 4), 0u);
    HevcPps past;
    past.tiles = true;
    past.uniform_spacing = false;
    past.tile_columns = 2;
    const HevcTileSpacing beyond{{0, 2}, {0}}, within{{0, 1}, {0}};
    EXPECT_EQ(hevc_substreams(s, past, &beyond, 0, 4), 0u);
    EXPECT_EQ(hevc_substreams(s, past, nullptr, 0, 4), 0u);   // no lists: not judged
    EXPECT_EQ(hevc_substreams(s, past, &within, 0, 4), 2u);    // two tiles of a column each
}

// The fuzzer's file (heif_decode, 2026-11-01: libFuzzer's timeout, the
// decoder's service spinning without end) and the one made from it with a
// valid QP and one entry point for its three rows of wavefronts (160 × 96,
// CTBs of 32: 5 × 3; spinning too), both seeds of heif_decode: refused at
// the slice's NAL unit, 542 bytes in, before ImageIO sees them. With them
// the seeds of round 1 (DESIGN 953), the files the tests below build: the
// segment before its PPS sent again and before an SEI cut short (both spin
// in ImageIO, sips stopped after 12 s), before a slice of a PPS not sent, a
// later slice of its picture cut short (refused at its own unit, 849), the
// slice of PPS id 64 (these three ImageIO refuses at once)
TEST(CodecHeifGuard_Tests, TheFuzzersSpinningFiles) {
    const auto dir = source_root() / "tests" / "codec" / "fuzz" / "seeds" / "heif_decode";
    const struct {
        const char* name;
        uint64_t offset;
    } files[] = {{"regress_slice_qp_outside_range.heic", 542},
                 {"regress_entry_points_short_of_rows.heic", 542},
                 {"regress_spinning_segment_before_its_pps.heic", 542},
                 {"regress_spinning_segment_before_a_cut_sei.heic", 542},
                 {"regress_spinning_segment_before_a_slice_without_address.heic", 542},
                 {"regress_cut_slice_of_its_picture.heic", 849},
                 {"regress_slice_pps_id_past_63.heic", 542}};
    for (const auto& f : files) {
        std::ifstream in(dir / f.name, std::ios::binary);
        const std::string file((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        ASSERT_FALSE(file.empty()) << f.name;
        auto e = heif_guard(reinterpret_cast<const uint8_t*>(file.data()), file.size());
        ASSERT_TRUE(e.has_value()) << f.name;
        EXPECT_EQ(e->code(), codec::errc::corrupt) << f.name;
        EXPECT_EQ(e->offset(), f.offset) << f.name;
    }
}

namespace {
    // The spinning seed: one IDR slice (type 20, PPS 0 of wavefronts, no
    // dependent segments) of 1 entry point for the 3 CTB rows of its 5 × 3
    // CTBs, the item's only unit, at 542; the item's data from 538, its
    // length in iloc's 4 bytes at 0x1d4. Nothing after the item is referred
    // to, so units put there and the length grown by them make a file whose
    // slice is followed by them
    std::string spinning_seed() {
        const auto path = source_root() / "tests" / "codec" / "fuzz" / "seeds" / "heif_decode" / "regress_entry_points_short_of_rows.heic";
        std::ifstream in(path, std::ios::binary);
        return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    }

    uint32_t be32(const std::string& s, size_t at) {
        return uint32_t(uint8_t(s[at])) << 24 | uint32_t(uint8_t(s[at + 1])) << 16 | uint32_t(uint8_t(s[at + 2])) << 8 | uint8_t(s[at + 3]);
    }

    std::string be32_of(uint32_t v) {
        return {char(v >> 24), char(v >> 16), char(v >> 8), char(v)};
    }

    std::string spinning_with(const std::string& units) {
        std::string file = spinning_seed();
        const uint32_t length = be32(file, 0x1d4);
        file.insert(0x21a + length, units);
        file.replace(0x1d4, 4, be32_of(length + uint32_t(units.size())));
        return file;
    }

    // a NAL unit after its four-byte length, or a length claiming more
    std::string unit(const std::string& nal, size_t claimed = 0) {
        return be32_of(uint32_t(claimed ? claimed : nal.size())) + nal;
    }

    // the PPS of the seed's hvcC (ISO/IEC 14496-15 8.3.3.1), as it stands
    std::string seed_pps(const std::string& file) {
        const size_t body = file.find("hvcC") + 4;
        const auto at_ = [&](size_t i) { return uint8_t(file[body + i]); };
        size_t at = 23;
        for (unsigned a = 0; a < at_(22); ++a) {
            const unsigned type = at_(at) & 63, nalus = unsigned(at_(at + 1)) << 8 | at_(at + 2);
            at += 3;
            for (unsigned k = 0; k < nalus; ++k) {
                const size_t len = size_t(at_(at)) << 8 | at_(at + 1);
                if (type == 34) {
                    return file.substr(body + at + 2, len);
                }
                at += 2 + len;
            }
        }
        return {};
    }

    void expect_refused_at(const std::string& file, uint64_t offset, const char* what) {
        auto e = heif_guard(reinterpret_cast<const uint8_t*>(file.data()), file.size());
        ASSERT_TRUE(e.has_value()) << what;
        EXPECT_EQ(e->code(), codec::errc::corrupt) << what;
        EXPECT_EQ(e->offset(), offset) << what << ": " << e->message();
    }
}

// Round 1 of DESIGN 953 (the review): three ways the first version let the
// spinning segment pass to ImageIO unjudged, each made from the seed by
// units after its slice and each refused at the slice. Its PPS sent again
// after it: the segment is judged against the copies of the sets it was read
// with, not given up because sets were read since
TEST(CodecHeifGuard_Tests, ASpinningSegmentBeforeAParameterSet) {
    const std::string seed = spinning_seed();
    ASSERT_FALSE(seed.empty());
    const std::string pps = seed_pps(seed);
    ASSERT_EQ(pps.size(), 9u);   // 44 01 c0 61 72 c8 44 53 64
    ASSERT_EQ(uint8_t(pps[0]) >> 1, 34u);
    expect_refused_at(spinning_with(unit(pps)), 542, "its PPS again");
    expect_refused_at(spinning_with(unit(pps) + unit(pps)), 542, "its PPS twice");
}

// The item's end inside a unit after it: the segment ends at the address the
// cut unit's header gives, else at the picture's end. An SEI cut short
// gives none: the segment's CTBs run to the picture's end and need its 3
// rows. A slice cut short of the same picture at CTB 5 (first 0, PPS 0,
// slice_segment_address u(4) 5, slice_type 2) leaves the segment CTBs 0..4,
// one row, enough for its 1 point; the cut slice itself has no data the guard
// could judge: refused at its own unit, 845 + 4 bytes in
TEST(CodecHeifGuard_Tests, ASpinningSegmentBeforeAUnitCutShort) {
    expect_refused_at(spinning_with(unit(std::string("\x4e\x01", 2), 100)), 542, "an SEI cut short");
    Bits later;
    later.bit(0);        // first_slice_segment_in_pic_flag
    later.bit(0);        // no_output_of_prior_pics_flag
    later.ue(0);         // slice_pic_parameter_set_id
    later.bits(5, 4);    // slice_segment_address, Ceil(Log2(15)) bits
    later.ue(2);         // slice_type: I
    later.trailing();
    const std::string cut = nal(20, later);
    expect_refused_at(spinning_with(unit(cut, 100)), 849, "a later slice of its picture cut short");
}

// A slice after it whose header gives no address (its PPS, id 5, not in the
// item) cannot tell where the segment ends: judged against its picture's end
TEST(CodecHeifGuard_Tests, ASpinningSegmentBeforeASliceWithoutAnAddress) {
    Bits other;
    other.bit(0);   // first_slice_segment_in_pic_flag
    other.bit(0);   // no_output_of_prior_pics_flag
    other.ue(5);    // slice_pic_parameter_set_id: none such
    other.trailing();
    expect_refused_at(spinning_with(unit(nal(20, other))), 542, "a slice of a PPS not sent");
    Bits next;      // and one of the next picture
    next.bit(1);
    next.bit(0);
    next.ue(0);
    next.ue(2);
    next.trailing();
    expect_refused_at(spinning_with(unit(nal(20, next))), 542, "the next picture's slice");
}

// A slice header that breaks its syntax where the guard reads it is refused
// at its unit: the seed's slice with slice_pic_parameter_set_id 64 (63 the
// most, 7.4.7.1); then the reader's verdicts on headers against the seed's
// sets: an address past its 15 CTBs, a slice_type of 3, a header that ends
// before its entry points are damaged; one of a PPS not sent is not, and has
// no address
TEST(CodecHeifGuard_Tests, ASliceHeaderThatCannotBeRead) {
    std::string file = spinning_seed();
    ASSERT_EQ(uint8_t(file[544]), 0xafu);   // first 1, no_output 0, pps ue 0, slice_type ue 2, ...
    file[544] = char(0x80);                 // 1 0, then ue(64): 000000 1000001
    file[545] = char(0x83);
    expect_refused_at(file, 542, "PPS id 64");

    const std::string seed = spinning_seed();
    HevcSets sets;
    const size_t body = seed.find("hvcC") + 4;
    size_t at = 23;
    for (unsigned a = 0; a < uint8_t(seed[body + 22]); ++a) {
        const unsigned nalus = unsigned(uint8_t(seed[body + at + 1])) << 8 | uint8_t(seed[body + at + 2]);
        at += 3;
        for (unsigned k = 0; k < nalus; ++k) {
            const size_t len = size_t(uint8_t(seed[body + at])) << 8 | uint8_t(seed[body + at + 1]);
            sets.add(reinterpret_cast<const uint8_t*>(seed.data()) + body + at + 2, len);
            at += 2 + len;
        }
    }
    ASSERT_TRUE(sets.pps[0].valid);
    auto read = [&](const Bits& b) {
        const std::string u = nal(20, b);
        return hevc_read_slice(reinterpret_cast<const uint8_t*>(u.data()), u.size(), sets);
    };
    Bits past;
    past.bit(0), past.bit(0), past.ue(0), past.bits(15, 4), past.trailing();
    EXPECT_TRUE(read(past).damaged);
    Bits type3;
    type3.bit(1), type3.bit(0), type3.ue(0), type3.ue(3), type3.trailing();
    EXPECT_TRUE(read(type3).damaged);
    Bits short_;
    short_.bit(1), short_.bit(0), short_.ue(0), short_.ue(2), short_.trailing();   // no SAO flags, QP or entry points
    const HevcSlice s = read(short_);
    EXPECT_TRUE(s.damaged);
    EXPECT_FALSE(s.counted);
    Bits unknown;
    unknown.bit(0), unknown.bit(0), unknown.ue(5), unknown.trailing();
    const HevcSlice u = read(unknown);
    EXPECT_FALSE(u.damaged);
    EXPECT_FALSE(u.addressed);
    // the seed's own header, read whole: not damaged
    const std::string own = seed.substr(542, be32(seed, 538));
    const HevcSlice o = hevc_read_slice(reinterpret_cast<const uint8_t*>(own.data()), own.size(), sets);
    EXPECT_FALSE(o.damaged);
    EXPECT_TRUE(o.counted);
    EXPECT_EQ(o.points, 1u);
}
