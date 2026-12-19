# The txt module's tables for tools/move_bodies.py (DESIGN 570/571)
# a header that compiles only after another: its source includes that one first
PARENT = {
    # the header compiles alone (its enum declared opaque), but the source of
    # its split table names the enumerators of txt::encoding, which
    # sgcl/txt/encoding.h declares (DESIGN 916; tools/table_split.py writes the include)
    "sgcl/txt/detail/encoding_tables.h": "sgcl/txt/encoding.h",
}
# moved whatever their size: the Debug-only notice of a locale without its
# names header (#ifndef NDEBUG: the library's build decides, DESIGN 571 point 4)
FORCE_MOVE = {
    "sgcl/txt/names/detail/lookup.h": ("missing",
                                       # and the include diet's (DESIGN 572: no body over 3 lines in a public header)
                                       "follow", "region_name", "currency_name", "zone_name", "meta_name"),
    # The include diet (DESIGN 571 addendum, 572): the bodies over 3 lines the
    # first pass kept because a hot or template caller calls them. Whole
    # operations (a label, a text, a number, a parse), a call each, the
    # per-element loops inside them; the hot per-element paths stay
    # (tools/header_budget.d/txt.txt names each with its reason)
    "sgcl/txt/bidi.h": ("mirror_text",),
    "sgcl/txt/case.h": ("fold_case",),
    # (the readers of .po and .mo and diff's detail::diff lie in src/txt/detail/
    # since DESIGN 1028: what stays named here is what the public headers still hold)
    "sgcl/txt/catalog.h": ("translate",),
    "sgcl/txt/currency.h": ("code", "_text", "_info", "currency_name"),
    "sgcl/txt/diff.h": ("diff_lines", "diff_words", "diff_chars"),
    "sgcl/txt/distance.h": ("units_of", "run", "jaro_run"),
    "sgcl/txt/encoding.h": ("encoding_from_name", "decode", "first_undecodable", "encode"),
    "sgcl/txt/format.h": ("_grow", "put_in_wide_field", "write_debug_text", "close"),
    "sgcl/txt/fuzzy.h": ("fuzzy_trim",),
    "sgcl/txt/html_stencil.h": ("html_text_room", "same_ci", "text", "srcdoc_lost", "settle_js",
                                "html_builtin_functions", "parse", "render_to"),
    "sgcl/txt/identifier.h": ("nfkc_casefold_points", "nfkc_casefold_quick", "scripts_of_text", "one_writing_system",
                              "covered_by_a_writing_system", "nfkc_casefold", "skeleton", "restriction_level_of"),
    "sgcl/txt/idna.h": ("puny_emit", "puny_encode_long", "puny_encode", "puny_decode", "encode", "idna_mapped",
                        "idna_map", "idna_quick_nfc", "idna_nfc", "idna_is_nfc", "idna_joiners_ok", "idna_bidi_ok",
                        "idna_validate", "fail", "fail_name", "idna_plain", "idna_plain_check", "idna_locate",
                        "idna_process", "unicode_form", "ascii_form"),
    "sgcl/txt/list_format.h": ("hebrew_start", "put", "list_language_kind", "format_list"),
    "sgcl/txt/locale.h": ("code", "script", "region", "to_string", "_script_text", "_region_text", "parse",
                          "normalized_key", "pack15", "likely_language", "likely_pair", "parent", "maximize",
                          "in_variable", "chain_of"),
    "sgcl/txt/message_format.h": ("message_dates", "mf_white"),
    "sgcl/txt/multi_search.h": ("all", "count", "replace"),
    "sgcl/txt/names/detail/registry.h": ("head", "table_of", "find_key"),
    "sgcl/txt/normalize.h": ("compose_buffer", "encoded"),
    "sgcl/txt/number.h": ("trim", "decimal_of_double", "round_digits", "round_increment", "_is_currency",
                          "_is_compact", "_fraction_digits", "_round", "_compact", "_fraction_shown", "_write_digits",
                          "_write_affix", "_write", "_write_named", "_write_number", "append"),
    "sgcl/txt/number_parse.h": ("parse_percent",),
    "sgcl/txt/percent.h": ("encode", "decode"),
    "sgcl/txt/regex.h": ("group", "count"),
    "sgcl/txt/regex_set.h": ("matches", "contains"),
    "sgcl/txt/segment.h": ("_scan", "count", "wrap", "truncate", "grapheme_start", "grapheme_prev"),
    "sgcl/txt/spell.h": ("find", "rules_store", "Speller"),
    "sgcl/txt/spell/detail/registry.h": ("head", "table_of"),
    "sgcl/txt/stencil.h": ("ValueObject", "write", "to_string", "builtin"),
    "sgcl/txt/tab_writer.h": ("write", "flush", "append", "update_width", "end_escape", "terminate_cell", "pad",
                              "format"),
    "sgcl/txt/detail/regex_vm.h": ("_clear_gen", "_grow"),
    "sgcl/core/detail/lent.h": ("lent_kept_bytes",),
    # the prepared searches of a collator (collated_searcher, collated_text,
    # collated_matches): their matching reads the collator's hidden state
    # (_by._s->), so they walk in the library too; templates are not moved
    "sgcl/txt/collate.h": ("collated_searcher", "collated_text", "find", "contains", "starts_with", "ends_with", "count",
                           "_nothing_after", "next"),
}
# hidden states (DESIGN 571 point 2): the state struct, the handle's member.
# Kept in the headers, frozen (layout static_asserts): html_node's
# HtmlNodeData and markdown_node's MarkdownNodeData, the nodes a tree walk
# reads per element (name, attributes, children)
HIDDEN = {
    "sgcl/txt/regex.h": (("RegexState", "_state"),),
    "sgcl/txt/regex_set.h": (("RegexSetState", "_state"),),
    "sgcl/txt/html.h": (("HtmlDocData", "_d"),),
    "sgcl/txt/markdown.h": (("MarkdownDocData", "_d"),),
    "sgcl/txt/message_format.h": (("MessageData", "_data"),),
    "sgcl/txt/tab_writer.h": (("TabState", "_state"),),
    "sgcl/txt/fuzzy.h": (("FuzzyPatternData", "_data"),),
    "sgcl/txt/css.h": (("CssSelectorData", "_d"),),
    # value types before (stencil: eleven fields; searcher: the pattern and
# 512 bytes of skips), handles since the conversion
    "sgcl/txt/stencil.h": (("StencilState", "_s"),),
    "sgcl/txt/search.h": (("SearcherState", "_s"),),
    # a value of five fields before, the comparator copied into a sort; its
    # walks (compare, key, the prepared searches' matching) the library's
    "sgcl/txt/collate.h": (("CollatorState", "_s"),),
    # the state of a decoder of a text in pieces (the multi byte state, a
    # UTF character cut short, the offset)
    "sgcl/txt/encoding.h": (("DecoderState", "_s"),),
    # the tests that read them include the state headers (tests/txt/multi_search.cpp
    # the automaton's table, tests/txt/fuzz/messages_fuzz.cpp a catalog's messages)
    "sgcl/txt/multi_search.h": (("MultiSearchData", "_data"),),
    "sgcl/txt/catalog.h": (("CatalogData", "_data"),),
}
# the generated headers whose data tables split (tools/table_split.py, called by
# tools/unicode_tables.py, cldr_tables.py, html_entities.py): an array of 512 B of
# source or more declared SGCL_API extern const here, defined in src/txt/<path>.cpp
TABLE_HEADERS = (
    "sgcl/txt/detail/bidi_tables.h",
    "sgcl/txt/detail/case_tables.h",
    "src/txt/detail/cldr_autonyms.h",
    "src/txt/detail/cldr_currencies.h",
    "src/txt/detail/cldr_likely.h",
    "src/txt/detail/cldr_lists.h",
    "src/txt/detail/cldr_locales.h",
    "sgcl/txt/detail/cldr_numbers.h",
    "src/txt/detail/cldr_relative.h",
    "src/txt/detail/cldr_units.h",
    "sgcl/txt/detail/collate_tables.h",
    "sgcl/txt/detail/encoding_tables.h",
    "src/txt/detail/html_entities.h",
    "sgcl/txt/detail/identifier_tables.h",
    "sgcl/txt/detail/idna_tables.h",
    "sgcl/txt/detail/normalize_tables.h",
    "sgcl/txt/detail/property_tables.h",
    "sgcl/txt/detail/regex_tables.h",
    "sgcl/txt/detail/segment_tables.h",
    "src/txt/names/detail/zones.h",
    # the optional headers of the Asian languages (DESIGN 538 [23] [25] [27]):
    # each header's arrays in an object of their own, src/txt/<dir>/<name>.cpp,
    # which a static link takes only into a program that includes the header
    "sgcl/txt/collation/ja.h",
    "sgcl/txt/collation/ko.h",
    "sgcl/txt/collation/unihan.h",
    "sgcl/txt/collation/zh-stroke.h",
    "sgcl/txt/collation/zh-zhuyin.h",
    "sgcl/txt/collation/zh.h",
    "sgcl/txt/dictionaries/burmese.h",
    "sgcl/txt/dictionaries/chinese_japanese.h",
    "sgcl/txt/dictionaries/khmer.h",
    "sgcl/txt/dictionaries/lao.h",
    "sgcl/txt/dictionaries/thai.h",
    "sgcl/txt/encodings/japanese.h",
    "sgcl/txt/encodings/korean.h",
    "sgcl/txt/encodings/simplified_chinese.h",
    "sgcl/txt/encodings/traditional_chinese.h",
)
# the tables constant evaluation reads (constexpr and consteval code: regex patterns
# checked at compile time, properties, bidi, normalization, identifiers, segmentation,
# IDNA, scripts, currencies; static_asserts of tests_txt): whole in the header
TABLE_KEEP = {
    "sgcl/txt/detail/bidi_tables.h": (
        "BidiClassIndex", "BidiClassBlocks", "BidiClassHigh", "Brackets", "MirroredBmp", "Mirroring",
    ),
    "sgcl/txt/detail/case_tables.h": (
        "CasedIndex", "CasedBlocks", "CasedHigh", "CaseIgnorableIndex", "CaseIgnorableBlocks", "CaseIgnorableHigh",
        "SoftDottedIndex", "SoftDottedBlocks", "SoftDottedHigh", "FullFoldPool", "FullFoldBmp",
    ),
    "src/txt/detail/cldr_currencies.h": (
        "CurrencyCodes", "CurrencyInfo",
    ),
    "sgcl/txt/detail/collate_tables.h": (
        "Runs", "Contractions", "ContractionStarterIndex", "ContractionStarterBlocks", "ContractionStarterHigh",
    ),
    "sgcl/txt/detail/encoding_tables.h": (
        "EncodingNames", "SingleBytes",
    ),
    "sgcl/txt/detail/identifier_tables.h": (
        "XidStartIndex", "XidStartBlocks", "XidStartHigh", "XidContinueIndex", "XidContinueBlocks", "XidContinueHigh",
        "DefaultIgnorableIndex", "DefaultIgnorableBlocks", "ChangesWhenNfkcCasefoldedIndex",
        "ChangesWhenNfkcCasefoldedBlocks", "ChangesWhenNfkcCasefoldedHigh", "JoiningTypeBmp", "JoiningTypeHigh",
        "IdentifierAllowedIndex", "IdentifierAllowedBlocks", "IdentifierAllowedHigh", "IdentifierTypeBmp",
        "IdentifierTypeHigh",
    ),
    "sgcl/txt/detail/idna_tables.h": (
        "IdnaStatusIndex", "IdnaStatusBlocks", "IdnaStatusHigh", "JoiningTypeBmp", "JoiningTypeHigh",
    ),
    "sgcl/txt/detail/normalize_tables.h": (
        "CombiningClassIndex", "CombiningClassBlocks", "CombiningClassHigh", "QuickCheckIndex", "QuickCheckBlocks",
        "QuickCheckHigh", "HasCanonicalIndex", "HasCanonicalBlocks", "HasCanonicalHigh", "HasCompatIndex",
        "HasCompatBlocks", "HasCompatHigh", "CanonicalDecompositionPool", "CanonicalDecompositionBmp",
        "CanonicalDecompositionHigh", "CompatDecompositionPool", "CompatDecompositionBmp", "CompatDecompositionHigh",
        "CompositionBmp", "CompositionHigh",
    ),
    "sgcl/txt/detail/property_tables.h": (
        "CategoryIndex", "CategoryBlocks", "CategoryHigh", "ScriptIndex", "ScriptBlocks", "ScriptHigh",
        "ExtendedPictographicIndex", "ExtendedPictographicBlocks", "ExtendedPictographicHigh", "DecimalDigitBmp",
        "DecimalDigitHigh", "WideIndex", "WideBlocks", "WideHigh",
    ),
    "sgcl/txt/detail/regex_tables.h": (
        "CategoryNames", "CategoryLongNames", "ScriptNames", "ScriptCodes",
    ),
    "sgcl/txt/detail/segment_tables.h": (
        "GraphemeBreakIndex", "GraphemeBreakBlocks", "GraphemeBreakHigh", "IndicConjunctBreakIndex",
        "IndicConjunctBreakBlocks", "IndicConjunctBreakHigh", "WordBreakIndex", "WordBreakBlocks", "WordBreakHigh",
        "SentenceBreakIndex", "SentenceBreakBlocks", "SentenceBreakHigh", "LineBreakIndex", "LineBreakBlocks",
        "LineBreakHigh", "EastAsianIndex", "EastAsianBlocks", "EastAsianHigh",
    ),
    "src/txt/names/detail/zones.h": (
        "ZoneRegions",
    ),
}
# The frozen layouts (DESIGN 571 point 3), the asserts written by
# tools/layout_asserts.py at the end of each header: LAYOUT_HANDLES (header,
# the type spelled in namespace sgcl), sizeof and alignof of every public
# non-template class (the handles of one word, the values kept visible:
# locale, region, script_code, currency, match, value/list/object, the sinks);
# LAYOUT_STRUCTS, the offsets too: the nodes a tree walk reads per element
# (name, attributes, children), inline
LAYOUT_HANDLES = [
    ("sgcl/txt/catalog.h", "txt::catalog_error"),
    ("sgcl/txt/catalog.h", "txt::catalog"),
    ("sgcl/txt/collate.h", "txt::collator"),
    ("sgcl/txt/collate.h", "txt::collated_searcher"),
    ("sgcl/txt/collate.h", "txt::collated_text"),
    ("sgcl/txt/css.h", "txt::selector_error"),
    ("sgcl/txt/css.h", "txt::css_selector"),
    ("sgcl/txt/css.h", "txt::css_parse_error"),
    ("sgcl/txt/css.h", "txt::css_token_error"),
    ("sgcl/txt/currency.h", "txt::currency"),
    ("sgcl/txt/diff.h", "txt::diff_edit"),
    ("sgcl/txt/diff.h", "txt::diff_options"),
    ("sgcl/txt/diff.h", "txt::unified_options"),
    ("sgcl/txt/diff.h", "txt::patch_options"),
    ("sgcl/txt/diff.h", "txt::patch_error"),
    ("sgcl/txt/diff.h", "txt::merge_options"),
    ("sgcl/txt/diff.h", "txt::merge_result"),
    ("sgcl/txt/distance.h", "txt::distance_options"),
    ("sgcl/txt/distance.h", "txt::jaro_options"),
    ("sgcl/txt/encoding.h", "txt::byte_order_mark"),
    ("sgcl/txt/encoding.h", "txt::decode_error"),
    ("sgcl/txt/encoding.h", "txt::decoder"),
    ("sgcl/txt/format.h", "txt::format_spec"),
    ("sgcl/txt/format.h", "txt::format_sink"),
    ("sgcl/txt/format.h", "txt::growing_sink"),
    ("sgcl/txt/format.h", "txt::format_part"),
    ("sgcl/txt/format.h", "txt::runtime_pattern"),
    ("sgcl/txt/fuzzy.h", "txt::fuzzy_options"),
    ("sgcl/txt/fuzzy.h", "txt::fuzzy_match"),
    ("sgcl/txt/fuzzy.h", "txt::fuzzy_pattern"),
    ("sgcl/txt/html.h", "txt::html_attribute"),
    ("sgcl/txt/html.h", "txt::html_parse_error"),
    ("sgcl/txt/html.h", "txt::html_options"),
    ("sgcl/txt/html.h", "txt::html_node"),
    ("sgcl/txt/html.h", "txt::html_document"),
    ("sgcl/txt/html.h", "txt::html_sanitizer_options"),
    ("sgcl/txt/html_stencil.h", "txt::html_stencil"),
    ("sgcl/txt/locale.h", "txt::code_error"),
    ("sgcl/txt/locale.h", "txt::region"),
    ("sgcl/txt/locale.h", "txt::script_code"),
    ("sgcl/txt/locale.h", "txt::locale"),
    ("sgcl/txt/markdown.h", "txt::markdown_options"),
    ("sgcl/txt/markdown.h", "txt::markdown_node"),
    ("sgcl/txt/markdown.h", "txt::markdown_document"),
    ("sgcl/txt/message_format.h", "txt::message_error"),
    ("sgcl/txt/message_format.h", "txt::message_format"),
    ("sgcl/txt/multi_search.h", "txt::literal_match"),
    ("sgcl/txt/multi_search.h", "txt::multi_searcher"),
    ("sgcl/txt/multi_search.h", "txt::replacer"),
    ("sgcl/txt/number.h", "txt::number_options"),
    ("sgcl/txt/number.h", "txt::number_format"),
    ("sgcl/txt/number_parse.h", "txt::number_parse_error"),
    ("sgcl/txt/number_parse.h", "txt::parsed_amount"),
    ("sgcl/txt/percent.h", "txt::percent_set"),
    ("sgcl/txt/regex.h", "txt::regex_error"),
    ("sgcl/txt/regex.h", "txt::match"),
    ("sgcl/txt/regex.h", "txt::regex"),
    ("sgcl/txt/regex_set.h", "txt::regex_set"),
    ("sgcl/txt/relative_time.h", "txt::relative_options"),
    ("sgcl/txt/search.h", "txt::mapped_text"),
    ("sgcl/txt/search.h", "txt::searcher"),
    ("sgcl/txt/search.h", "txt::occurrence"),
    ("sgcl/txt/spell.h", "txt::spell_options"),
    ("sgcl/txt/stencil.h", "txt::value"),
    ("sgcl/txt/stencil.h", "txt::list"),
    ("sgcl/txt/stencil.h", "txt::object"),
    ("sgcl/txt/stencil.h", "txt::stencil_error"),
    ("sgcl/txt/stencil.h", "txt::stencil_functions"),
    ("sgcl/txt/stencil.h", "txt::stencil_options"),
    ("sgcl/txt/stencil.h", "txt::stencil"),
    ("sgcl/txt/tab_writer.h", "txt::tab_options"),
    ("sgcl/txt/tab_writer.h", "txt::tab_writer"),
    ("sgcl/txt/transliterate.h", "txt::transform_error"),
    ("sgcl/txt/transliterate.h", "txt::transliterator"),
    ("sgcl/txt/units.h", "txt::unit_options"),
    ("sgcl/txt/units.h", "txt::duration_options"),
    ("sgcl/txt/units.h", "txt::duration_fields"),
]
LAYOUT_STRUCTS = [
    ("sgcl/txt/html.h", "txt::detail::HtmlNodeData"),
    ("sgcl/txt/markdown.h", "txt::detail::MarkdownNodeData"),
]
