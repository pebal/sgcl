# The codec module's tables for tools/move_bodies.py (DESIGN 570/571)
#
# FORCE_MOVE: the per-image entry points of the formats (decode, encode:
# their SGCL_INLINE_HOT taken off, a call per image), which instantiated a
# decoder or an encoder template in every program that called them; and the
# functions the keep-called rule would keep, of 8 lines or more, that are a
# whole operation (a header, a chunk, a table, a frame) or whose callers
# move to the same source. Kept inline instead (no entry here): the per
# block and per row leaves called from the decoder and encoder templates of
# other headers (jpeg_idct, jpeg_fdct, jpeg_color, the VP8 leaves and its
# BoolDecoder, the VP8 encoder's, vp8l_encoder's log2_of), the inputs of the
# decoders (input.h), hdr's float_to_rgbe_slow (per pixel).
FORCE_MOVE = {
    "sgcl/codec/bmp.h": ('decode', 'encode',),
    "sgcl/codec/decode.h": ('decode',),
    "sgcl/codec/detail/apng.h": ('_chunk', '_decode', '_dispose_last', '_next', '_put_chunk', 'apng_frames', 'blend_row16', 'blend_row8', 'next', 'start',),
    "sgcl/codec/detail/exif.h": ('exif_orientation_at', 'set_exif_orientation',),
    "sgcl/codec/detail/exr_codecs.h": ('_build_pairs', 'b44_decode', 'b44_unpack14', 'build', 'decode', 'huf_uncompress', 'piz_decode', 'predict_and_split_portable', 'rle_decode', 'unpredict_and_join', 'unpredict_and_join_portable', 'zlib_into',),
    "sgcl/codec/detail/exr_dwa.h": ('dwa_dct_decode', 'dwa_decode', 'dwa_idct', 'dwa_idct_portable', 'dwa_rules', 'dwa_schemes', 'dwa_sets',),
    "sgcl/codec/detail/heif_apple.h": ('heif_encode', 'put',),
    "sgcl/codec/detail/heif_guard.h": ('bit', 'next', 'ue',),
    "sgcl/codec/detail/imageio_decode.h": ('imageio_decode_memory', 'imageio_draw', 'imageio_status_error', 'imageio_vimage',),
    "sgcl/codec/detail/jpeg_encoder.h": ('build',),
    "sgcl/codec/detail/jpeg_huffman.h": ('build',),
    "sgcl/codec/detail/jpeg_thumbnail.h": ('exif_thumbnail', 'jpeg_head',),
    "sgcl/codec/detail/metadata_reader.h": ('_box', '_complete', '_degrees', '_gps', '_iinf', '_iloc', '_meta', '_number', '_uint', 'meta_exif_stamp', 'meta_fill', 'meta_fraction', 'meta_jpeg', 'meta_jxl', 'meta_number', 'meta_offset', 'meta_plausible', 'meta_png', 'meta_scan', 'meta_text', 'meta_webp', 'meta_xmp_stamp', 'run', 'xmp_coordinate', 'xmp_field', 'xmp_fired', 'xmp_read', 'xmp_real', 'xmp_value', 'xmp_walk',),
    "sgcl/codec/detail/pdf417.h": ('bytes', 'mixed_value', 'text',),
    "sgcl/codec/detail/qr_encoder.h": ('_alignment_positions', '_finder', '_format', '_function_patterns', '_interleaved', '_place', '_version', 'build', 'penalty', 'qr_bits_of', 'qr_rs_generator', 'qr_rs_remainder', 'qr_segments',),
    "sgcl/codec/detail/quantize.h": ('_candidates', '_search',),
    "sgcl/codec/detail/tiff_codecs.h": ('unlzw', 'unpackbits', 'write',),
    "sgcl/codec/detail/vp8_decoder.h": ('_block', '_filter_vector', '_frame', '_header', '_loop_filter', '_modes', '_predict_sub', '_reconstruct', '_residue', 'size_of',),
    "sgcl/codec/detail/vp8l_decoder.h": ('build',),
    "sgcl/codec/error.h": ('message',),
    "sgcl/codec/exr.h": ('_channels', '_choose', '_header', '_line', '_place', '_place_words', '_text', 'encode', 'exr_read_all', 'interleave_lut', 'run',),
    "sgcl/codec/files.h": ('done', 'save', 'save_format',),
    "sgcl/codec/format.h": ('isobmff_brand', 'sniff',),
    "sgcl/codec/gif.h": ('encode',),
    "sgcl/codec/hdr.h": ('decode', 'encode',),
    "sgcl/codec/heif.h": ('decode', 'encode',),
    "sgcl/codec/ico.h": ('_read_all', 'decode', 'ico_directory',),
    "sgcl/codec/image.h": ('convert',),
    "sgcl/codec/jpeg.h": ('_encode', '_settings', '_thumbnail', 'decode', 'encode',),
    "sgcl/codec/jxl.h": ('decode',),
    "sgcl/codec/metadata.h": ('read',),
    "sgcl/codec/png.h": ('decode',),
    "sgcl/codec/pnm.h": ('decode', 'encode',),
    "sgcl/codec/qoi.h": ('decode', 'encode',),
    "sgcl/codec/qr.h": ('encode', 'qr_chars', 'qr_check', 'qr_make',),
    "sgcl/codec/tiff.h": ('_bytes', '_chunk', '_holdable', '_ifd', '_jpeg_page', '_layout', '_most_decoded', '_page', '_read_all', '_unpredict', '_values', 'build', 'decode', 'next', 'start',),
    "sgcl/codec/webp.h": ('encode',),
}
# hidden states (DESIGN 571 point 2): the state struct, the handle's member
HIDDEN = {
    "sgcl/codec/qr.h": (("QrState", "_s"),),
    "sgcl/codec/barcode.h": (("BarcodeState", "_s"),),
    # moved here from detail/metadata_reader.h, which declares it
    "sgcl/codec/metadata.h": (("MetadataState", "_s"),),
}
# the library's private headers (src/) a source includes after its header
EXTRA_INCLUDES = {
    "sgcl/codec/detail/metadata_reader.h": ("src/codec/metadata_state.h",),
}
# never moved: called per 8x8 block from the JPEG decoder's template (another
# source): a call per block was not there before (the scaled decode, the
# blocks of a DC alone)
KEEP = {
    "sgcl/codec/detail/jpeg_idct_scaled.h": ("idct_scaled", "idct_scaled_dc", "idct_scaled_plain", "idct_scaled_neon"),
    "sgcl/codec/detail/jpeg_idct.h": ("idct_dc_only_fill",),
}
# The frozen layouts (DESIGN 571 point 3), the asserts written by
# tools/layout_asserts.py at the end of each header: LAYOUT_HANDLES (header,
# the type spelled in namespace sgcl), sizeof and alignof of every public
# non-template class of the module with fields (the hidden states' handles of
# one word, the values and keys kept visible; a class of static functions alone
# has no layout)
LAYOUT_HANDLES = [
    ("sgcl/codec/barcode.h", "codec::barcode"),
    ("sgcl/codec/error.h", "codec::error"),
    ("sgcl/codec/files.h", "codec::save_options"),
    ("sgcl/codec/frames.h", "codec::frame"),
    ("sgcl/codec/frames.h", "codec::frames"),
    ("sgcl/codec/image.h", "codec::image"),
    ("sgcl/codec/metadata.h", "codec::metadata"),
    ("sgcl/codec/options.h", "codec::limits"),
    ("sgcl/codec/options.h", "codec::decode_options"),
    ("sgcl/codec/qr.h", "codec::qr"),
    ("sgcl/codec/structured_append.h", "codec::structured_append"),
]
