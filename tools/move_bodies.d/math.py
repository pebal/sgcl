# The math module's tables for tools/move_bodies.py (DESIGN 570/571)
# Moved although code that stays in a header calls them: the general paths
# of the numbers (big_integer, decimal, rational, big_float past a word,
# the limb kernels, multiplication, division, conversion to text), the
# number theory (gcd, Montgomery, primes), the plans of fft, the curves'
# lengths and the forks of random's keys. The value of one word and its
# arithmetic stay inline (the operators' first branch); a call is made
# once a value has limbs, where the loops over them and the allocation of
# the result follow. Kept: random's draws (_below, _normal, _exponential:
# per element), big_integer's bit, _as_wide and _hash (a bit test, the
# comparison with a wide integer, a hash table's key: per element), the
# inverses of algebra's and geometry's small matrices.
FORCE_MOVE = {
    "sgcl/math/bezier.h": ("length", "segments", "_extent"),
    "sgcl/math/big_float.h": ("go_digits", "go_format_e", "go_format_f", "to_string", "big_float", "operator<=>"),
    "sgcl/math/big_integer.h": ("to_bytes", "_add", "_add_in_place", "_mul_in_place", "_mul",
                                "_divide", "_shift_left", "_shift_right", "_append", "big_integer", "pow", "gcd"),
    "sgcl/math/decimal.h": ("pow10", "decimal_digits", "round_div", "round_div_pow10", "_add", "_special_mul", "_compare",
                            "_hash", "decimal", "div_rem", "wide_digits", "to_string", "to_int64"),
    "sgcl/math/detail/chacha8.h": ("chacha8_blocks", "init", "refill"),
    "sgcl/math/detail/convert.h": ("grow_powers", "write_small", "write_small_pair", "write_digits", "append_digits"),
    "sgcl/math/detail/div.h": ("div_knuth_core", "div_knuth", "sub_product", "div_bz_rec", "div_bz"),
    "sgcl/math/detail/mul.h": ("mul_scratch", "abs_diff", "signed_add", "divexact_3", "mul_unbalanced", "mul_karatsuba",
                               "sqr_karatsuba", "toom3_evaluate", "toom3_interpolate", "mul_toom3", "sqr_toom3", "mul", "halve"),
    "sgcl/math/detail/nat.h": ("normalized", "compare", "add", "sub", "mul_1", "mul_add_1", "mul_sub_1",
                               "mul_basecase", "sqr_basecase", "add_1_in", "sub_1_in", "compare_n",
                               "div_1", "mod_1"),
    "sgcl/math/detail/number.h": ("bits_at", "lehmer_simulate", "lehmer_update", "gcd_lehmer", "to", "reduce"),
    "sgcl/math/fft.h": ("inverse", "forward", "_check"),
    "sgcl/math/graph.h": ("find",),
    "sgcl/math/random.h": ("count_forks", "fresh_key"),
    "sgcl/math/rational.h": ("pow", "to_string", "_reduce", "_add", "rational"),
    "sgcl/math/statistics.h": ("summary", "merge", "upper_bound", "count", "_check", "stats_check"),
}
# Kept (DESIGN 811): the limb loops of big_float's and decimal's addition,
# alignment and rounding, inline for the compiler to choose; a call to the
# library cost big_float fadd|256 7 % and decimal ddiv|28 4-7 %
KEEP = {
    "sgcl/math/detail/nat.h": ("add_one", "add_n", "sub_n", "shift_left", "shift_right", "trailing_zeros"),
}
EXTRA_INCLUDES = {}
PARENT = {}
# hidden states (DESIGN 571 point 2): graph and topological_sorter (the
# nodes, the edges, the sorter's progress: nothing per element inline).
# Not hidden: fft's plan (read by the transforms, templates over the
# element type), weighted_index's tables (read by every draw)
HIDDEN = {
    "sgcl/math/graph.h": (("GraphState", "_s"), ("SorterState", "_s")),
    # linalg's factorizations (c1-g16b, DESIGN 627): src/math/linalg_state.h
    "sgcl/math/linalg.h": (("LuState", "_s"), ("CholeskyState", "_s"), ("QrState", "_s"), ("SvdState", "_s"),
                           ("EigenSymmetricState", "_s"), ("EigenState", "_s")),
}
# The frozen layouts (DESIGN 571 point 3), the asserts written by
# tools/layout_asserts.py at the end of each header: LAYOUT_HANDLES (header,
# the type spelled in namespace sgcl[, "fields": its fields' offsets too]),
# the types whose layout the programs see (package C's EXC and value types)
LAYOUT_HANDLES = [
    ("sgcl/math/algebra.h", "math::vec2", "fields"),
    ("sgcl/math/algebra.h", "math::vec3", "fields"),
    ("sgcl/math/algebra.h", "math::vec4", "fields"),
    ("sgcl/math/algebra.h", "math::mat3", "fields"),
    ("sgcl/math/algebra.h", "math::mat4", "fields"),
    ("sgcl/math/algebra.h", "math::quaternion", "fields"),
    ("sgcl/math/bezier.h", "math::quadratic_bezier", "fields"),
    ("sgcl/math/bezier.h", "math::cubic_bezier", "fields"),
    ("sgcl/math/big_float.h", "math::big_float"),
    ("sgcl/math/parse_error.h", "math::parse_error"),   # DESIGN 1015
    ("sgcl/math/error.h", "math::error"),   # DESIGN 1015
    ("sgcl/math/big_integer.h", "math::big_integer"),
    ("sgcl/math/decimal.h", "math::decimal"),
    ("sgcl/math/money.h", "math::money"),
    ("sgcl/math/fft.h", "math::fft"),
    ("sgcl/math/geometry.h", "math::point", "fields"),
    ("sgcl/math/geometry.h", "math::size", "fields"),
    ("sgcl/math/geometry.h", "math::rect", "fields"),
    ("sgcl/math/geometry.h", "math::int_point", "fields"),
    ("sgcl/math/geometry.h", "math::int_size", "fields"),
    ("sgcl/math/geometry.h", "math::int_rect", "fields"),
    ("sgcl/math/geometry.h", "math::affine"),
    ("sgcl/math/graph.h", "math::cycle_error", "fields"),
    ("sgcl/math/graph.h", "math::graph"),
    ("sgcl/math/graph.h", "math::topological_sorter"),
    ("sgcl/math/interpolation.h", "math::easing"),
    ("sgcl/math/random.h", "math::random"),
    ("sgcl/math/random.h", "math::weighted_index"),
    ("sgcl/math/random.h", "math::zipf"),
    ("sgcl/math/random.h", "math::detail::ChaCha8"),
    ("sgcl/math/rational.h", "math::rational"),
    ("sgcl/math/statistics.h", "math::summary"),
    ("sgcl/math/statistics.h", "math::paired_summary"),
    ("sgcl/math/statistics.h", "math::t_digest"),
    ("sgcl/math/statistics.h", "math::histogram"),
    # c1-g16b (DESIGN 627)
    ("sgcl/math/matrix.h", "math::matrix"),   # DESIGN 1015
    ("sgcl/math/linalg.h", "math::lu"),
    ("sgcl/math/linalg.h", "math::cholesky"),
    ("sgcl/math/linalg.h", "math::qr"),
    ("sgcl/math/linalg.h", "math::svd"),
    ("sgcl/math/linalg.h", "math::eigen_symmetric"),
    ("sgcl/math/linalg.h", "math::eigen"),
    ("sgcl/math/distributions.h", "math::normal"),
    ("sgcl/math/distributions.h", "math::lognormal"),
    ("sgcl/math/distributions.h", "math::uniform"),
    ("sgcl/math/distributions.h", "math::exponential"),
    ("sgcl/math/distributions.h", "math::gamma_dist"),
    ("sgcl/math/distributions.h", "math::beta_dist"),
    ("sgcl/math/distributions.h", "math::chi_squared"),
    ("sgcl/math/distributions.h", "math::student_t"),
    ("sgcl/math/distributions.h", "math::fisher_f"),
    ("sgcl/math/distributions.h", "math::binomial"),
    ("sgcl/math/distributions.h", "math::poisson"),
    ("sgcl/math/hypothesis.h", "math::test_result", "fields"),
    ("sgcl/math/optimize.h", "math::solve_options", "fields"),
    ("sgcl/math/optimize.h", "math::minimum", "fields"),
    ("sgcl/math/optimize.h", "math::optimize_options", "fields"),
    ("sgcl/math/optimize.h", "math::optimum", "fields"),
    ("sgcl/math/integrate.h", "math::integral", "fields"),
    ("sgcl/math/integrate.h", "math::quad_options", "fields"),
    ("sgcl/math/integrate.h", "math::ode_options", "fields"),
]
