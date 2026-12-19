# The compress module's tables for tools/move_bodies.py (DESIGN 570/571)
# Moved although code that stays in a header calls them: every function the
# fixpoint keeps whose callers are all in its own header (they move to the
# same source and inline there) or in the public headers (one call per
# operation of the API: an archive's entry, a stream's read or write, a
# one-shot compress). Kept (called per symbol from another header's code,
# which the library compiles in another source): the range coder, the LZMA
# kernel, lz4_block's match copy, zstd's entropy tables and match finders,
# the BCJ filters' run, the bzip2 tables, inflate/deflate's resets, and
# what stays inline above them. Worked out by a call-graph pass over the
# module's headers (names, the include closure), cm-c 2026-10-12.
# Also moved: the function-local statics of short functions (the error
# category, the thread's kept compressors, the default tables of zstd and
# brotli's words): one per process, in the library. range_coder's prices()
# stays inline (a price per symbol), SGCL_VISIBLE.
FORCE_MOVE = {
    "sgcl/compress/brotli.h": ("_compress", "compress", "decompress"),
    "sgcl/compress/bzip2.h": ("compress", "decompress", "read", "async_read", "reset", "_step", "_async_fill"),
    "sgcl/compress/detail/bcj.h": ("init", "_arm", "_arm64", "_armt", "_delta", "_ia64", "_powerpc", "_riscv_decode", "_riscv_encode", "_sparc", "_x86", "room", "run", "apply"),
    "sgcl/compress/detail/bcj2.h": ("_normalize", "_starve", "init", "_fail"),
    "sgcl/compress/detail/brotli_decode.h": ("_commands", "_make_window", "_meta_header", "_next_map", "_read_blocks", "_run", "_table_part", "_tables", "_var8", "brotli_build_table", "brotli_read_code", "brotli_transform", "decode", "start", "reset", "_fail"),
    "sgcl/compress/detail/brotli_encode.h": ("bytes", "compress", "cost", "find", "flush", "reset", "room", "shift", "get", "reserve", "align", "restore", "start", "finish"),
    "sgcl/compress/detail/bzip2.h": ("_fail", "_grow_tt", "_have", "_inverse", "_output", "_symbols", "bzip2_crc_update", "reset"),
    "sgcl/compress/detail/bzip2_encode.h": ("align", "reset"),
    "sgcl/compress/detail/deflate.h": ("Deflater", "reset", "_make_tables", "_seed", "_reset"),
    "sgcl/compress/detail/files.h": ("_fail", "_hold", "_keep", "_key_of", "_make_child", "_parent", "_sticky", "_too_long", "archive_error", "clean", "create", "directory", "escaping", "finish", "list_tree", "name", "named_through", "open_source", "passes", "set_modified", "start", "symlink", "take", "through_link", "_child"),
    "sgcl/compress/detail/inflate.h": ("reset",),
    "sgcl/compress/detail/lz4_block.h": ("_ahead", "_optimal", "_wider", "shift", "load", "compress", "Lz4Mid", "reset", "copy_from", "Lz4Hc"),
    "sgcl/compress/detail/lz4_frame.h": ("_after_block", "_decode_block", "_gather_room", "_grow", "_make_room", "_make_window", "clear", "copy_from", "decode", "load", "lz4_compress_raw", "lz4_decompress_all", "read", "reset", "room", "scratch", "_kept", "_fail"),
    "sgcl/compress/detail/lzma2.h": ("_end_chunk", "reset", "run", "restart"),
    "sgcl/compress/detail/lzma_decoder.h": ("reset", "lzma2_init"),
    "sgcl/compress/detail/lzma_encoder.h": ("_encode_dist", "_encode_len", "_grow_window", "_parser_for", "_update_align_prices", "_update_dist_prices", "_update_len_prices", "of", "init", "restart", "attach", "append", "finish", "_start_finder", "_update_prices"),
    "sgcl/compress/detail/ppmd7.h": ("_alloc_rare", "_alloc_units", "_create_successors", "_esc_freq", "_fail", "_glue", "_rescale", "_shrink_units", "_split", "_update1", "_update_model", "bit", "next", "_restart", "reset"),
    "sgcl/compress/detail/range_coder.h": ("finish",),
    "sgcl/compress/detail/sevenzip_aes.h": ("_find", "derive", "get"),
    "sgcl/compress/detail/sevenzip_folder.h": ("fail", "read", "skip", "to_error"),
    "sgcl/compress/detail/sevenzip_header.h": ("_assign_packs", "_default_substreams", "_folder", "_names", "_pack_info", "_substreams", "_unpack_info", "bits", "digests", "encrypted", "files", "streams", "utf16_to_utf8", "fail", "number"),
    "sgcl/compress/detail/sevenzip_writer.h": ("_code", "_ppmd_start", "_seal", "coders", "detect", "filter_method", "finish", "header", "packed_header", "put_bits", "put_coder", "put_folder", "put_number", "round_dictionary", "signature", "start", "utf8_to_utf16", "write", "ppmd_of_level"),
    "sgcl/compress/detail/snappy.h": ("_fragment", "compress", "decode", "reset", "snappy_chunk", "snappy_decode", "_kept", "_fail"),
    "sgcl/compress/detail/source.h": ("async_read_at", "read_at"),
    "sgcl/compress/detail/stream.h": ("latin1_to_utf8", "utf8_to_latin1", "_kept", "moved_from_error", "header"),
    "sgcl/compress/detail/xz_format.h": ("block_header", "decoding_chain", "index_and_footer", "parse_block_header", "parse_footer", "parse_stream_header", "put_vli", "read_vli", "simple_kind", "start", "step", "update", "value", "check_size"),
    "sgcl/compress/detail/zip_crypt.h": ("zip_aes_info", "zip_ctr", "zip_ctr_portable"),
    "sgcl/compress/detail/zstd_block_encode.h": ("get", "reset"),
    "sgcl/compress/detail/zstd_decode.h": ("_decode_block", "_start_frame", "decode", "read", "zstd_build_seq", "zstd_build_seq_from_counts", "zstd_decode_block", "zstd_decompress_all", "zstd_fill_values", "zstd_huf_decode", "zstd_literals", "zstd_seq_table", "get", "ZstdDefaults", "reset", "_fail"),
    "sgcl/compress/detail/zstd_encode.h": ("room", "_grow", "reset", "_params_for", "_use"),
    "sgcl/compress/detail/zstd_entropy.h": ("huf_build_decoder", "close"),
    "sgcl/compress/detail/zstd_match.h": ("reset", "restore"),
    "sgcl/compress/detail/zstd_opt.h": ("_insert", "_sums", "prices", "start", "reset", "load"),
    "sgcl/compress/detail/zstd_train.h": ("_done", "zstd_random_dictionary_id"),
    "sgcl/compress/error.h": ("compress_category", "no_place"),
    "sgcl/compress/gzip.h": ("finish", "gzip_compress_file", "gzip_decompress_file", "gzip_io_error", "header", "open", "async_header", "~GzipOutput"),
    "sgcl/compress/lz4.h": ("_compress", "compress", "compress_block", "decompress", "decompress_block"),
    "sgcl/compress/lzma.h": ("_parse_header", "_settings", "compress", "decompress", "write", "async_write", "close", "async_close", "reset", "_check", "_drain", "_async_drain", "reader", "read", "async_read", "_advance", "_grow_window", "_async_fill"),
    "sgcl/compress/lzw.h": ("_emit", "_fail", "compress", "decode", "decompress", "finish", "put", "reset", "write", "async_write", "close", "async_close", "_invalid", "_drain", "_async_drain", "reader", "read", "async_read", "_step", "_async_fill"),
    "sgcl/compress/sevenzip.h": ("_async_open_file", "_async_open_path", "_async_walk", "_decide", "_end_folder", "_fail", "_finish", "_header", "_open", "_open_file", "_open_path", "_walk", "add_file", "advance", "async_close", "async_extract", "async_flush", "async_read", "async_write", "begin", "close", "decode", "end", "entries", "extract_into", "find", "finish", "flush", "from_reader", "make", "make_write_key", "password_error", "read", "sevenzip_create", "signature", "start", "write", "write_start"),
    "sgcl/compress/snappy.h": ("compress", "compress_block"),
    "sgcl/compress/tar.h": ("_check_close", "_check_write", "_checksum", "_entry", "_header", "_make_room", "_octal", "_plain", "_special", "_split", "_step", "_stream_error", "_took_data", "add_file", "async_close", "async_read", "async_write", "is_local", "merge", "next", "read", "tar_append_record", "tar_create", "tar_decimal", "tar_extract", "tar_format_pax_time", "tar_is_ascii", "tar_numeric", "tar_octal", "tar_parse_records", "tar_pax_time", "tar_wrap_by_name", "tar_wrap_of", "reader", "writer", "_fail", "_async_fill", "_async_drain"),
    "sgcl/compress/xz.h": ("_filter_id", "_setup", "compress", "decompress", "writer", "async_write", "close", "async_close", "reset", "_start", "_check_state", "_take", "_feed", "_finish", "_drain", "_async_drain", "reader", "read", "async_read", "_hand_out", "_parsed", "_decode", "_async_fill", "_grow_window", "_start_block"),
    "sgcl/compress/zip.h": ("_agrees", "_async_end_current", "_async_finish", "_async_head", "_async_open_file", "_async_open_path", "_async_put", "_async_raw_read", "_begin", "_central", "_check_code", "_chunk", "_directory", "_end", "_extras", "_finish", "_header", "_io_error", "_name", "_open", "_record", "_release", "_setup", "_tail", "_take", "_took", "add_file", "async_close", "async_finish", "async_read", "async_write", "async_write_made", "create", "feed", "find", "finish", "from", "from_dos", "name_of", "next", "open", "read", "to_dos", "write", "zip_create", "zip_extract", "_fail", "_io_fail", "async_create"),
    "sgcl/compress/zstd.h": ("_compress", "bytes", "compress", "content_size", "decompress"),
}
# the range coders' and LZMA's per-symbol functions, SGCL_LZMA_INLINE
# (always_inline where the compiler has it: detail/range_coder.h), which
# the mover's list of hot words does not name
KEEP = {
    "sgcl/compress/detail/bcj2.h": ("is_branch", "prob_index"),
    "sgcl/compress/detail/lzma_decoder.h": ("_back", "_copy_match", "_distance", "_length", "bit", "direct", "literal_bit",
                                            "normalize"),
    "sgcl/compress/detail/lzma_encoder.h": ("_extend", "_literal_price", "_literal_prob", "_match_price", "_move",
                                            "_rep_index_price", "_rep_len", "_set", "_short_rep_price", "_slot", "_two", "price0"),
    "sgcl/compress/detail/ppmd7.h": ("bit", "decode", "next", "normalize", "threshold"),
    "sgcl/compress/detail/range_coder.h": ("_shift", "bit", "price", "price0", "price1", "tree_price", "reverse_tree_price"),
}
EXTRA_INCLUDES = {}
PARENT = {}
# hidden states (DESIGN 571 point 2): the archives and writers of zip and
# 7z (the source, the directory, the entries, the writer's progress: one
# call per entry or per write)
HIDDEN = {
    "sgcl/compress/zip.h": (("Archive", "_impl"), ("WriterState", "_s")),
    "sgcl/compress/sevenzip.h": (("Archive", "_impl"), ("WriterState", "_state")),
}
# The frozen layouts (DESIGN 571 point 3), the asserts written by
# tools/layout_asserts.py at the end of each header: LAYOUT_HANDLES (header,
# the type spelled in namespace sgcl[, "fields": its fields' offsets too]),
# the types whose layout the programs see (package C's EXC and value types)
LAYOUT_HANDLES = [
    ("sgcl/compress/brotli.h", "compress::brotli::writer"),
    ("sgcl/compress/brotli.h", "compress::brotli::reader"),
    ("sgcl/compress/bzip2.h", "compress::bzip2::reader"),
    ("sgcl/compress/bzip2.h", "compress::bzip2::writer"),
    ("sgcl/compress/error.h", "compress::error"),
    ("sgcl/compress/flate.h", "compress::flate::writer"),
    ("sgcl/compress/flate.h", "compress::flate::reader"),
    ("sgcl/compress/gzip.h", "compress::gzip_header"),
    ("sgcl/compress/gzip.h", "compress::gzip::writer"),
    ("sgcl/compress/gzip.h", "compress::gzip::reader"),
    ("sgcl/compress/level.h", "compress::level"),
    ("sgcl/compress/limits.h", "compress::limits"),
    ("sgcl/compress/lz4.h", "compress::lz4::writer"),
    ("sgcl/compress/lz4.h", "compress::lz4::reader"),
    ("sgcl/compress/lzma.h", "compress::lzma::writer"),
    ("sgcl/compress/lzma.h", "compress::lzma::reader"),
    ("sgcl/compress/lzw.h", "compress::lzw::writer"),
    ("sgcl/compress/lzw.h", "compress::lzw::reader"),
    ("sgcl/compress/sevenzip.h", "compress::sevenzip::entry"),
    ("sgcl/compress/sevenzip.h", "compress::sevenzip::options"),
    ("sgcl/compress/sevenzip.h", "compress::sevenzip::entry_info"),
    ("sgcl/compress/sevenzip.h", "compress::sevenzip::archive"),
    ("sgcl/compress/sevenzip.h", "compress::sevenzip::writer"),
    ("sgcl/compress/snappy.h", "compress::snappy::writer"),
    ("sgcl/compress/snappy.h", "compress::snappy::reader"),
    ("sgcl/compress/tar.h", "compress::tar::entry"),
    ("sgcl/compress/tar.h", "compress::tar::reader"),
    ("sgcl/compress/tar.h", "compress::tar::writer"),
    ("sgcl/compress/tar.h", "compress::tar::options"),
    ("sgcl/compress/xz.h", "compress::xz::writer"),
    ("sgcl/compress/xz.h", "compress::xz::reader"),
    ("sgcl/compress/zip.h", "compress::zip::entry"),
    ("sgcl/compress/zip.h", "compress::zip::options"),
    ("sgcl/compress/zip.h", "compress::zip::archive"),
    ("sgcl/compress/zip.h", "compress::zip::writer"),
    ("sgcl/compress/zlib.h", "compress::zlib::writer"),
    ("sgcl/compress/zlib.h", "compress::zlib::reader"),
    ("sgcl/compress/zstd.h", "compress::zstd::writer"),
    ("sgcl/compress/zstd.h", "compress::zstd::reader"),
]
