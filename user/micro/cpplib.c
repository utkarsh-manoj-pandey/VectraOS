// SPDX-License-Identifier: GPL-3.0-or-later
// Micro C++, part 4: the library. The names it knows, the types of its objects, strings, streams, and the functions
// that come from C.
#include "cpp.h"
#include <fcntl.h>

#define TRIED(x) ((x) && sampling)

enum {
    NNAMES = 1
#define X(n) +1
    NAMES(X)
#undef X
};

// ---- names --------------------------------------------------------------------------------------
static u8 kinds[SP_OTHER + 1][NNAMES];
static const int std_types[] = { N_string, N_string_view, N_basic_string, N_basic_string_view, N_vector, N_array,
    N_deque, N_list, N_forward_list, N_stack, N_queue, N_priority_queue, N_map, N_multimap, N_set, N_multiset,
    N_unordered_map, N_unordered_multimap, N_unordered_set, N_unordered_multiset, N_flat_map, N_flat_set, N_pair,
    N_tuple, N_optional, N_variant, N_monostate, N_any, N_expected, N_unexpected, N_unique_ptr, N_shared_ptr,
    N_weak_ptr, N_function, N_move_only_function, N_initializer_list, N_bitset, N_span, N_ostream, N_istream,
    N_iostream, N_ios, N_ios_base, N_ifstream, N_ofstream, N_fstream, N_stringstream, N_istringstream, N_ostringstream,
    N_thread, N_jthread, N_mutex, N_recursive_mutex, N_timed_mutex, N_recursive_timed_mutex, N_shared_mutex,
    N_shared_timed_mutex, N_lock_guard, N_unique_lock, N_scoped_lock, N_shared_lock, N_condition_variable,
    N_condition_variable_any, N_atomic, N_atomic_flag, N_atomic_ref, N_future, N_shared_future, N_promise,
    N_packaged_task, N_once_flag, N_latch, N_barrier, N_counting_semaphore, N_binary_semaphore, N_stop_token,
    N_stop_source, N_mt19937, N_mt19937_64, N_random_device, N_default_random_engine, N_minstd_rand, N_minstd_rand0,
    N_uniform_int_distribution, N_uniform_real_distribution, N_normal_distribution, N_bernoulli_distribution,
    N_discrete_distribution, N_poisson_distribution, N_exponential_distribution, N_binomial_distribution,
    N_geometric_distribution, N_regex, N_smatch, N_cmatch, N_sregex_iterator, N_cregex_iterator,
    N_sregex_token_iterator, N_ssub_match, N_type_info, N_type_index, N_exception_ptr, N_hash, N_less, N_greater,
    N_less_equal, N_greater_equal, N_equal_to, N_not_equal_to, N_plus, N_minus, N_multiplies, N_divides, N_modulus,
    N_negate, N_logical_and, N_logical_or, N_logical_not, N_bit_and, N_bit_or, N_bit_xor, N_bit_not, N_identity,
    N_reference_wrapper, N_nullopt_t, N_nullptr_t, N_in_place_t, N_in_place_type_t, N_in_place_index_t, N_allocator,
    N_default_delete, N_char_traits, N_numeric_limits, N_istream_iterator, N_ostream_iterator, N_back_insert_iterator,
    N_front_insert_iterator, N_insert_iterator, N_reverse_iterator, N_move_iterator, N_istreambuf_iterator,
    N_ostreambuf_iterator, N_iterator_traits, N_pointer_traits, N_allocator_traits, N_ratio, N_streambuf,
    N_index_sequence, N_integer_sequence, N_locale, N_formatter, N_uses_allocator, N_format_context,
    N_format_parse_context, N_defer_lock_t, N_adopt_lock_t, N_try_to_lock_t, N_input_iterator_tag,
    N_output_iterator_tag, N_forward_iterator_tag, N_bidirectional_iterator_tag, N_random_access_iterator_tag,
    N_contiguous_iterator_tag, N_stop_callback, N_memory_order, N_filebuf, N_stringbuf, N_iterator,
    N_default_sentinel_t, N_unreachable_sentinel_t, N_format_string, N_basic_ostream, N_basic_istream, N_generator,
    // with a member "type" or "value"
    N_remove_reference, N_remove_const, N_remove_volatile, N_remove_cv, N_remove_cvref, N_decay, N_add_const,
    N_add_pointer, N_remove_pointer, N_add_lvalue_reference, N_add_rvalue_reference, N_conditional, N_enable_if,
    N_common_type, N_make_signed, N_make_unsigned, N_underlying_type, N_invoke_result, N_result_of, N_tuple_element,
    N_type_identity, N_remove_extent, N_remove_all_extents, N_variant_alternative, N_tuple_size, N_variant_size,
    N_extent, N_rank, N_is_same, N_is_integral, N_is_floating_point, N_is_arithmetic, N_is_signed, N_is_unsigned,
    N_is_pointer, N_is_reference, N_is_lvalue_reference, N_is_rvalue_reference, N_is_const, N_is_void, N_is_array,
    N_is_enum, N_is_scoped_enum, N_is_class, N_is_union, N_is_function, N_is_object, N_is_null_pointer,
    N_is_fundamental, N_is_scalar, N_is_compound, N_is_member_pointer, N_is_abstract, N_is_polymorphic, N_is_final,
    N_is_empty, N_is_trivially_copyable, N_is_trivial, N_is_standard_layout, N_is_aggregate, N_is_default_constructible,
    N_is_copy_constructible, N_is_move_constructible, N_is_constructible, N_is_copy_assignable, N_is_move_assignable,
    N_is_assignable, N_is_destructible, N_is_convertible, N_is_invocable, N_is_invocable_r, N_is_base_of,
    N_is_nothrow_move_constructible, N_is_nothrow_copy_constructible, N_is_nothrow_default_constructible,
    N_is_nothrow_move_assignable, N_is_nothrow_constructible, N_is_trivially_copy_constructible,
    N_is_trivially_destructible, N_is_trivially_default_constructible, N_conjunction, N_disjunction, N_negation,
    N_has_virtual_destructor, N_alignment_of, N_is_swappable, N_is_pod, 0 };
static const int type_fns[] = { N_remove_reference_t, N_remove_const_t, N_remove_volatile_t, N_remove_cv_t,
    N_remove_cvref_t, N_decay_t, N_add_const_t, N_add_pointer_t, N_remove_pointer_t, N_add_lvalue_reference_t,
    N_add_rvalue_reference_t, N_conditional_t, N_enable_if_t, N_common_type_t, N_make_signed_t, N_make_unsigned_t,
    N_underlying_type_t, N_invoke_result_t, N_result_of_t, N_tuple_element_t, N_type_identity_t, N_remove_extent_t,
    N_remove_all_extents_t, N_variant_alternative_t, N_void_t, N_make_index_sequence, N_make_integer_sequence,
    N_index_sequence_for, N_iter_value_t, N_iter_reference_t, N_iter_difference_t, N_unwrap_ref_decay_t,
    N_common_reference_t, 0 };
static const int traits[] = { N_is_same_v, N_is_integral_v, N_is_floating_point_v, N_is_arithmetic_v, N_is_signed_v,
    N_is_unsigned_v, N_is_pointer_v, N_is_reference_v, N_is_lvalue_reference_v, N_is_rvalue_reference_v, N_is_const_v,
    N_is_void_v, N_is_array_v, N_is_enum_v, N_is_scoped_enum_v, N_is_class_v, N_is_union_v, N_is_function_v,
    N_is_object_v, N_is_null_pointer_v, N_is_fundamental_v, N_is_scalar_v, N_is_compound_v, N_is_member_pointer_v,
    N_is_abstract_v, N_is_polymorphic_v, N_is_final_v, N_is_empty_v, N_is_trivially_copyable_v, N_is_trivial_v,
    N_is_standard_layout_v, N_is_aggregate_v, N_is_default_constructible_v, N_is_copy_constructible_v,
    N_is_move_constructible_v, N_is_constructible_v, N_is_copy_assignable_v, N_is_move_assignable_v, N_is_assignable_v,
    N_is_destructible_v, N_is_convertible_v, N_is_invocable_v, N_is_invocable_r_v, N_is_base_of_v,
    N_is_nothrow_move_constructible_v, N_is_nothrow_copy_constructible_v, N_is_nothrow_default_constructible_v,
    N_is_nothrow_move_assignable_v, N_is_nothrow_constructible_v, N_is_trivially_copy_constructible_v,
    N_is_trivially_destructible_v, N_is_trivially_default_constructible_v, N_conjunction_v, N_disjunction_v,
    N_negation_v, N_has_virtual_destructor_v, N_alignment_of_v, N_is_swappable_v, N_is_pod_v, N_tuple_size_v,
    N_variant_size_v, N_extent_v, N_rank_v, N_same_as, N_integral, N_signed_integral, N_unsigned_integral,
    N_floating_point, N_derived_from, N_convertible_to, N_invocable, N_regular_invocable, N_predicate, N_relation,
    N_strict_weak_order, N_default_initializable, N_constructible_from, N_copy_constructible, N_move_constructible,
    N_copyable, N_movable, N_regular, N_semiregular, N_equality_comparable, N_equality_comparable_with,
    N_totally_ordered, N_totally_ordered_with, N_three_way_comparable, N_swappable, N_destructible, N_assignable_from,
    N_common_with, N_common_reference_with, N_input_iterator, N_output_iterator, N_forward_iterator,
    N_bidirectional_iterator, N_random_access_iterator, N_contiguous_iterator, N_input_or_output_iterator,
    N_sentinel_for, N_sized_sentinel_for, N_formattable, N_indirectly_readable, N_indirectly_writable, N_incrementable,
    N_weakly_incrementable, N_sortable, N_permutable, N_mergeable, 0 };
static const int range_traits[] = { N_range, N_sized_range, N_input_range, N_output_range, N_forward_range,
    N_bidirectional_range, N_random_access_range, N_contiguous_range, N_common_range, N_view, N_viewable_range,
    N_borrowed_range, 0 };
static const int range_types[] = { N_range_value_t, N_range_reference_t, N_range_difference_t, N_range_size_t,
    N_iterator_t, N_sentinel_t, 0 };
static const int std_funcs[] = { N_move, N_forward, N_swap, N_exchange, N_make_pair, N_make_tuple, N_tie,
    N_forward_as_tuple, N_get, N_get_if, N_tuple_cat, N_apply, N_make_from_tuple, N_visit, N_holds_alternative,
    N_make_optional, N_make_any, N_any_cast, N_make_unique, N_make_shared, N_make_unique_for_overwrite,
    N_allocate_shared, N_static_pointer_cast, N_dynamic_pointer_cast, N_const_pointer_cast, N_ref, N_cref, N_as_const,
    N_declval, N_addressof, N_to_address, N_invoke, N_invoke_r, N_bind, N_bind_front, N_bind_back, N_not_fn, N_mem_fn,
    N_begin, N_end, N_cbegin, N_cend, N_rbegin, N_rend, N_crbegin, N_crend, N_size, N_ssize, N_empty, N_data,
    N_distance, N_advance, N_next, N_prev, N_back_inserter, N_front_inserter, N_inserter, N_make_move_iterator,
    N_make_reverse_iterator, N_sort, N_stable_sort, N_partial_sort, N_partial_sort_copy, N_nth_element, N_is_sorted,
    N_is_sorted_until, N_find, N_find_if, N_find_if_not, N_find_first_of, N_find_end, N_adjacent_find, N_search,
    N_search_n, N_count, N_count_if, N_all_of, N_any_of, N_none_of, N_for_each, N_for_each_n, N_copy, N_copy_if,
    N_copy_n, N_copy_backward, N_move_backward, N_transform, N_generate, N_generate_n, N_fill, N_fill_n, N_replace,
    N_replace_if, N_replace_copy, N_replace_copy_if, N_remove, N_remove_if, N_remove_copy, N_remove_copy_if, N_unique,
    N_unique_copy, N_reverse, N_reverse_copy, N_rotate, N_rotate_copy, N_shuffle, N_sample, N_shift_left, N_shift_right,
    N_swap_ranges, N_iter_swap, N_partition, N_stable_partition, N_partition_point, N_is_partitioned, N_partition_copy,
    N_lower_bound, N_upper_bound, N_binary_search, N_equal_range, N_merge, N_inplace_merge, N_includes, N_set_union,
    N_set_intersection, N_set_difference, N_set_symmetric_difference, N_min_element, N_max_element, N_minmax_element,
    N_min, N_max, N_minmax, N_clamp, N_equal, N_mismatch, N_lexicographical_compare,
    N_lexicographical_compare_three_way, N_next_permutation, N_prev_permutation, N_is_permutation, N_accumulate,
    N_reduce, N_transform_reduce, N_inner_product, N_partial_sum, N_inclusive_scan, N_exclusive_scan,
    N_adjacent_difference, N_iota, N_gcd, N_lcm, N_midpoint, N_lerp, N_make_heap, N_push_heap, N_pop_heap, N_sort_heap,
    N_is_heap, N_erase, N_erase_if, N_to_string, N_stoi, N_stol, N_stoll, N_stoul, N_stoull, N_stof, N_stod, N_stold,
    N_from_chars, N_to_chars, N_getline, N_setw, N_setprecision, N_setfill, N_setbase, N_put_time, N_get_time, N_quoted,
    N_resetiosflags, N_setiosflags, N_format, N_format_to, N_format_to_n, N_formatted_size, N_vformat, N_vformat_to,
    N_throw_with_nested, N_rethrow_if_nested, N_rethrow_nested, N_make_format_args, N_print, N_println, N_async,
    N_call_once, N_lock, N_try_lock, N_atomic_load, N_atomic_store, N_atomic_fetch_add, N_atomic_thread_fence,
    N_current_exception, N_rethrow_exception, N_make_exception_ptr, N_uncaught_exceptions, N_set_terminate,
    N_get_terminate, N_terminate, N_regex_match, N_regex_search, N_regex_replace, N_make_error_code,
    N_generate_canonical, N_unreachable, N_assume, N_popcount, N_has_single_bit, N_bit_ceil, N_bit_floor, N_bit_width,
    N_countl_zero, N_countl_one, N_countr_zero, N_countr_one, N_rotl, N_rotr, N_bit_cast, N_byteswap, N_to_underlying,
    N_cmp_less, N_cmp_equal, N_cmp_greater, N_cmp_less_equal, N_cmp_greater_equal, N_cmp_not_equal, N_in_range,
    N_construct_at, N_destroy_at, N_make_heap, N_isgreater, N_isless, N_move_if_noexcept, N_starts_with, N_ends_with,
    N_contains, N_getpid, N_reinterpret_pointer_cast, N_dextents, N_is_constant_evaluated, N_to_array,
    N_make_ready_future, N_is_eq, N_is_neq, N_is_lt, N_is_gt, N_is_lteq, N_is_gteq, N_find_last, N_find_last_if,
    N_fold_left, N_fold_right, N_fold_left_first, N_compare_three_way, N_strong_order, N_weak_order, N_partial_order,
    N_uninitialized_copy, N_uninitialized_fill, N_destroy, N_destroy_n, N_add_sat, N_sub_sat, N_mul_sat, N_ws_,
    N_transform_inclusive_scan, N_transform_exclusive_scan, N_ospanstream, 0 };

static const int c_funcs[] = { // also without std::
    N_printf, N_fprintf, N_sprintf, N_snprintf, N_puts, N_putchar, N_getchar, N_fputs, N_fputc, N_putc, N_fgets,
    N_fgetc, N_getc, N_fopen, N_fclose, N_fflush, N_feof, N_ferror, N_fread, N_fwrite, N_fseek, N_ftell, N_rewind,
    N_perror, N_remove, N_rename, N_scanf, N_sscanf, N_fscanf, N_strlen, N_strcmp, N_strncmp, N_strcpy, N_strncpy,
    N_strcat, N_strncat, N_strchr, N_strrchr, N_strstr, N_strdup, N_strerror, N_strtok, N_strspn, N_strcspn, N_strpbrk,
    N_strcasecmp, N_memcpy, N_memmove, N_memset, N_memcmp, N_memchr, N_atoi, N_atol, N_atoll, N_atof, N_strtol,
    N_strtoll, N_strtoul, N_strtoull, N_strtod, N_strtof, N_abs, N_labs, N_llabs, N_fabs, N_fabsf, N_div, N_ldiv,
    N_lldiv, N_strncasecmp, N_strtok_r, N_strsep, N_strnlen, N_stpcpy, N_ungetc, N_setvbuf, N_setbuf, N_aligned_alloc,
    N_unlink, N_access, N_isatty, N_fmaxf, N_fminf, N_fmodf, N_expf, N_logf, N_log2f, N_log10f, N_hypotf, N_atanf,
    N_atan2f, N_asinf, N_acosf, N_truncf, N_cbrtf, N_lroundf, N_copysignf, N_sqrtl, N_powl, N_fabsl, N_floorl, N_ceill,
    N_roundl, N_fmodl, N_expl, N_logl, N_log10l, N_sinl, N_cosl, N_tanl, N_cbrtl, N_exit, N_abort, N__Exit, N__exit,
    N_quick_exit, N_atexit, N_rand, N_srand, N_time, N_clock, N_difftime, N_getenv, N_system, N_localtime, N_gmtime,
    N_mktime, N_strftime, N_ctime, N_asctime, N_malloc, N_calloc, N_realloc, N_free, N_assert, N_usleep, N_sleep,
    N_qsort, N_bsearch, N_offsetof, N_signal, N_raise, N_isalpha, N_isdigit, N_isalnum, N_isspace, N_isupper, N_islower,
    N_ispunct, N_isprint, N_isgraph, N_iscntrl, N_isxdigit, N_isblank, N_toupper, N_tolower, N_sqrt, N_sqrtf, N_cbrt,
    N_pow, N_powf, N_exp, N_exp2, N_expm1, N_log, N_log2, N_log10, N_log1p, N_sin, N_cos, N_tan, N_asin, N_acos, N_atan,
    N_atan2, N_sinh, N_cosh, N_tanh, N_asinh, N_acosh, N_atanh, N_floor, N_ceil, N_round, N_trunc, N_rint, N_nearbyint,
    N_lround, N_llround, N_lrint, N_fmod, N_remainder, N_hypot, N_fma, N_fmax, N_fmin, N_fdim, N_copysign, N_ldexp,
    N_frexp, N_modf, N_ilogb, N_logb, N_scalbn, N_nextafter, N_erf, N_erfc, N_tgamma, N_lgamma, N_isnan, N_isinf,
    N_isfinite, N_isnormal, N_signbit, N_floorf, N_ceilf, N_roundf, N_sinf, N_cosf, N_tanf, N_beta, N_riemann_zeta,
    N_va_end, N_va_copy, N_vprintf, N_vfprintf, N_vsprintf, N_vsnprintf, 0
};

static const int c_consts[] = { N_NULL, N_EOF, N_stdin, N_stdout, N_stderr, N_RAND_MAX, N_EXIT_SUCCESS, N_EXIT_FAILURE,
    N_CLOCKS_PER_SEC, N_CHAR_BIT, N_CHAR_MAX, N_CHAR_MIN, N_SCHAR_MAX, N_SCHAR_MIN, N_UCHAR_MAX, N_SHRT_MAX, N_SHRT_MIN,
    N_USHRT_MAX, N_INT_MAX, N_INT_MIN, N_UINT_MAX, N_LONG_MAX, N_LONG_MIN, N_ULONG_MAX, N_LLONG_MAX, N_LLONG_MIN,
    N_ULLONG_MAX, N_INT8_MAX, N_INT8_MIN, N_UINT8_MAX, N_INT16_MAX, N_INT16_MIN, N_UINT16_MAX, N_INT32_MAX, N_INT32_MIN,
    N_UINT32_MAX, N_INT64_MAX, N_INT64_MIN, N_UINT64_MAX, N_SIZE_MAX, N_PTRDIFF_MAX, N_DBL_MAX, N_DBL_MIN,
    N_DBL_EPSILON, N_DBL_DIG, N_FLT_MAX, N_FLT_MIN, N_FLT_EPSILON, N_LDBL_MAX, N_LDBL_EPSILON, N_M_PI, N_M_E, N_M_PI_2,
    N_M_PI_4, N_M_SQRT2, N_M_LN2, N_M_LN10, N_HUGE_VAL, N_INFINITY, N_NAN, N_BUFSIZ, N_SEEK_SET, N_SEEK_CUR, N_SEEK_END,
    N_SIGINT, N_SIGSEGV, N_SIGABRT, N_SIGTERM, N_SIGFPE, N___cplusplus, 0 };
static const int c_types[] = { N_va_list, N___int128_t, N___uint128_t, N_FILE, N_size_t, N_ssize_t, N_ptrdiff_t,
    N_int8_t, N_int16_t, N_int32_t, N_int64_t, N_uint8_t, N_uint16_t, N_uint32_t, N_uint64_t, N_intptr_t, N_uintptr_t,
    N_intmax_t, N_uintmax_t, N_time_t, N_clock_t, N_int_fast8_t, N_int_fast16_t, N_int_fast32_t, N_int_fast64_t,
    N_uint_fast8_t, N_uint_fast16_t, N_uint_fast32_t, N_uint_fast64_t, N_int_least8_t, N_int_least16_t, N_int_least32_t,
    N_int_least64_t, N_uint_least8_t, N_uint_least16_t, N_uint_least32_t, N_uint_least64_t, N_max_align_t,
    N_sig_atomic_t, N_wint_t, N_uint, 0 };
static const int std_typedefs[] = { N_streamsize, N_streamoff, N_streampos, N_atomic_int, N_atomic_bool, N_atomic_long,
    N_atomic_size_t, N_atomic_uint, N_atomic_llong, N_atomic_char, N_atomic_uint64_t, N_atomic_int64_t, N_milli,
    N_micro, N_nano, N_centi, N_deci, N_kilo, N_mega, N_giga, N_deca, N_hecto, N_u8string, N_wstring, N_u32string,
    N_u16string, N_wstring_view, N_u8string_view, N_float32_t, N_float64_t, 0 };
static const int std_consts[] = { N_cout, N_cin, N_cerr, N_clog, N_wcout, N_endl, N_ends, N_flush, N_ws, N_hex, N_dec,
    N_oct, N_fixed, N_scientific, N_defaultfloat, N_hexfloat, N_left, N_right, N_internal, N_boolalpha, N_noboolalpha,
    N_showbase, N_noshowbase, N_showpos, N_noshowpos, N_showpoint, N_noshowpoint, N_uppercase, N_nouppercase, N_skipws,
    N_noskipws, N_unitbuf, N_nounitbuf, N_nullopt, N_ignore, N_piecewise_construct, N_in_place, N_defer_lock,
    N_adopt_lock, N_try_to_lock, N_memory_order_relaxed, N_memory_order_acquire, N_memory_order_release,
    N_memory_order_acq_rel, N_memory_order_seq_cst, N_memory_order_consume, N_dynamic_extent, N_unexpect, N_nothrow,
    N_default_sentinel, N_unreachable_sentinel, N_from_range, N_allocator_arg, 0 };
static const int chrono_types[] = { N_duration, N_time_point, N_system_clock, N_steady_clock, N_high_resolution_clock,
    N_year_month_day, N_year, N_month, N_day, N_weekday, N_sys_days, N_hh_mm_ss, 0 };
static const int chrono_defs[] = { N_nanoseconds, N_microseconds, N_milliseconds, N_seconds, N_minutes, N_hours, N_days,
    N_weeks, N_months, N_years, N_sys_seconds, N_sys_time, 0 };
static const int chrono_funcs[] = { N_duration_cast, N_time_point_cast, N_floor, N_ceil, N_round, N_abs, N_current_zone,
    0 };
static const int view_consts[] = { N_filter, N_transform, N_take, N_take_while, N_drop, N_drop_while, N_reverse, N_keys,
    N_values, N_elements, N_enumerate, N_zip, N_zip_transform, N_iota, N_join, N_join_with, N_split, N_lazy_split,
    N_all, N_common, N_counted, N_chunk, N_chunk_by, N_slide, N_stride, N_adjacent, N_pairwise, N_single, N_empty,
    N_repeat, N_cartesian_product, N_as_const, N_as_rvalue, N_adjacent_transform, N_istream, N_concat, 0 };
static const int range_funcs[] = { N_to, N_begin, N_end, N_size, N_empty, N_distance, 0 };
static const int range_wrap[] = { N_subrange, N_ref_view, N_iota_view, N_filter_view, N_transform_view, N_take_view,
    N_drop_view, N_reverse_view, N_dangling, N_view_interface, N_single_view, N_empty_view, 0 };
static const int thread_funcs[] = { N_sleep_for, N_sleep_until, N_yield, N_get_id, 0 };
static const int number_consts[] = { N_pi, N_e, N_sqrt2, N_sqrt3, N_ln2, N_ln10, N_phi, N_inv_pi, N_log2e, N_log10e,
    N_egamma, N_pi_v, N_e_v, N_inv_sqrtpi, N_inv_sqrt3, 0 };
static const int holder_consts[] = { N__1, N__2, N__3, N__4, N__5, N__6, N__7, N__8, N__9, 0 };
static const int regex_consts[] = { N_ECMAScript, N_icase, N_multiline, N_optimize, N_nosubs, N_extended, N_basic,
    N_grep, N_match_default, N_format_first_only, N_error_brack, 0 };
static const int fs_types[] = { N_path, N_directory_iterator, N_recursive_directory_iterator, N_directory_entry,
    N_file_time_type, 0 };
static const int fs_funcs[] = { N_exists, N_is_directory, N_is_regular_file, N_file_size, N_create_directory,
    N_create_directories, N_remove, N_remove_all, N_rename, N_copy, N_copy_file, N_current_path, N_absolute,
    N_canonical, N_weakly_canonical, N_relative, N_temp_directory_path, N_last_write_time, N_is_empty, N_is_symlink,
    N_resize_file, N_space, 0 };

static void add_names(int sp, int kind, const int *l) {
    for (; *l; l++)
        if (!kinds[sp][*l]) kinds[sp][*l] = (u8)kind;
}

static u8 is_tfn[NNAMES], is_tr[NNAMES];
bool is_type_fn(int id) { return id < NNAMES && is_tfn[id]; }
bool is_trait(int id) { return id < NNAMES && is_tr[id]; }

bool std_fn(struct sym *s) {
    return s->id < NNAMES && (kinds[SP_STD][s->id] == D_NFUNC || kinds[SP_USER][s->id] == D_NFUNC) && !is_tr[s->id];
}

void std_init_tables(void) {
    add_names(SP_STD, D_NTYPE, std_types), add_names(SP_STD, D_NTYPE, type_fns), add_names(SP_STD, D_NFUNC, traits),
        add_names(SP_STD, D_NFUNC, std_funcs), add_names(SP_STD, D_VALUE, std_consts),
        add_names(SP_STD, D_TYPE, std_typedefs);
    for (int sp = SP_USER; sp <= SP_STD; sp++)
        add_names(sp, D_NFUNC, c_funcs), add_names(sp, D_VALUE, c_consts), add_names(sp, D_TYPE, c_types);
    add_names(SP_CHRONO, D_NTYPE, chrono_types), add_names(SP_CHRONO, D_TYPE, chrono_defs),
        add_names(SP_CHRONO, D_NFUNC, chrono_funcs);
    add_names(SP_RANGES, D_NFUNC, range_traits), add_names(SP_RANGES, D_NTYPE, range_types),
        add_names(SP_RANGES, D_NTYPE, range_wrap), add_names(SP_RANGES, D_NFUNC, range_funcs),
        add_names(SP_RANGES, D_NFUNC, std_funcs);
    add_names(SP_RANGES, D_NTYPE,
        (const int[]){ N_less, N_greater, N_less_equal, N_greater_equal, N_equal_to, N_not_equal_to, 0 });
    add_names(SP_VIEWS, D_NFUNC, view_consts), add_names(SP_THREAD, D_NFUNC, thread_funcs),
        add_names(SP_NUMBERS, D_VALUE, number_consts), add_names(SP_HOLDERS, D_VALUE, holder_consts),
        add_names(SP_REGEX, D_VALUE, regex_consts);
    add_names(SP_FS, D_NTYPE, fs_types), add_names(SP_FS, D_NFUNC, fs_funcs);
    for (const int *l = type_fns; *l; l++) is_tfn[*l] = 1;
    for (const int *l = range_types; *l; l++) is_tfn[*l] = 1;
    for (const int *l = traits; *l; l++) is_tr[*l] = 1;
    for (const int *l = range_traits; *l; l++) is_tr[*l] = 1;
}

static int space_named(int in, int id) {
    switch (id) {
    case N_chrono: return in == SP_STD ? SP_CHRONO : 0;
    case N_ranges: return in == SP_STD ? SP_RANGES : 0;
    case N_views: return in == SP_STD || in == SP_RANGES ? SP_VIEWS : 0;
    case N_this_thread: return in == SP_STD ? SP_THREAD : 0;
    case N_filesystem: return in == SP_STD ? SP_FS : 0;
    case N_numbers: return in == SP_STD ? SP_NUMBERS : 0;
    case N_placeholders: return in == SP_STD ? SP_HOLDERS : 0;
    case N_regex_constants: return in == SP_STD ? SP_REGEX : 0;
    case N_literals:
    case N_string_literals:
    case N_string_view_literals:
    case N_chrono_literals:
    case N_complex_literals: return in == SP_STD || in == SP_LITERALS || in == SP_CHRONO ? SP_LITERALS : 0;
    case N_execution:
    case N_pmr:
    case N_experimental: return in == SP_STD ? SP_OTHER : 0;
    }
    return 0;
}

struct dcl *std_dcl(struct cls *c, struct sym *s) {
    int sp = c ? CC(c)->space : SP_USER, k;
    struct dcl *d;
    if (!c && (d = find_in(NULL, s)) != NULL) return d;
    if (s->id >= NNAMES) return NULL;
    if ((k = space_named(sp, s->id)) != 0) {
        d = new_dcl(D_SPACE, c, s);
        d->c = std_space(k);
        return d;
    }
    k = kinds[sp][s->id];
    if (sp == SP_OTHER && (s->id == N_seq || s->id == N_par || s->id == N_par_unseq || s->id == N_unseq)) k = D_VALUE;
    if (!k) return NULL;
    d = new_dcl(k, c, s);
    if (k == D_TYPE) d->ty = std_typedef(s->id, sp);
    else if (k == D_VALUE) d->v = cpp_std_const(s->id, sp);
    return d;
}

// ---- types --------------------------------------------------------------------------------------
struct type *lib_type(int id, const char *s, struct type **a, int n) {
    (void)id;
    return hashed(mk_name(intern(s, (int)strlen(s)), NULL, a, n));
}

#define TY0(s) lib_type(0, s, NULL, 0)

static struct type *ratio(i64 num, i64 den) {
    struct type *a[2] = { mk_num(vlong(num)), mk_num(vlong(den)) };
    return lib_type(0, "ratio", a, 2);
}

struct type *std_typedef(int id, int sp) {
    struct type *t;
    switch (id) {
    case N_int8_t:
    case N_int_fast8_t:
    case N_int_least8_t: return prim(T_I8);
    case N_int16_t:
    case N_int_least16_t: return prim(T_I16);
    case N_int32_t:
    case N_int_least32_t:
    case N_sig_atomic_t: return prim(T_I32);
    case N_uint8_t:
    case N_uint_fast8_t:
    case N_uint_least8_t: return prim(T_U8);
    case N_uint16_t:
    case N_uint_least16_t: return prim(T_U16);
    case N_uint32_t:
    case N_uint_least32_t:
    case N_wint_t:
    case N_uint: return prim(T_U32);
    case N_size_t:
    case N_uint64_t:
    case N_uintptr_t:
    case N_uintmax_t:
    case N_uint_fast16_t:
    case N_uint_fast32_t:
    case N_uint_fast64_t:
    case N_uint_least64_t: return prim(T_U64);
    case N_max_align_t:
    case N_float64_t: return prim(T_F64);
    case N_float32_t: return prim(T_F32);
    case N_atomic_int: t = prim(T_I32); break;
    case N_atomic_bool: t = prim(T_BOOL); break;
    case N_atomic_char: t = prim(T_CHAR); break;
    case N_atomic_uint: t = prim(T_U32); break;
    case N_atomic_long:
    case N_atomic_llong:
    case N_atomic_int64_t: t = prim(T_I64); break;
    case N_atomic_size_t:
    case N_atomic_uint64_t: t = prim(T_U64); break;
    case N_milli: return ratio(1, 1000);
    case N_micro: return ratio(1, 1000000);
    case N_nano: return ratio(1, 1000000000);
    case N_centi: return ratio(1, 100);
    case N_deci: return ratio(1, 10);
    case N_deca: return ratio(10, 1);
    case N_hecto: return ratio(100, 1);
    case N_kilo: return ratio(1000, 1);
    case N_mega: return ratio(1000000, 1);
    case N_giga: return ratio(1000000000, 1);
    case N_u8string: return TY0("string");
    case N_u8string_view: return TY0("string_view");
    case N_wstring:
    case N_u16string:
    case N_u32string:
    case N_wstring_view: bad_type("strings of wide characters are not supported by Micro C++; use the full C++ (g++)");
    case N_FILE: return TY0("FILE");
    case N_va_list: return TY0("va_list");
    case N___int128_t: return TY0("__int128_t");
    case N___uint128_t: return TY0("__uint128_t");
    default:
        if (sp == SP_CHRONO) {
            struct type *a[2] = { prim(T_I64), NULL };
            switch (id) {
            case N_nanoseconds: a[1] = ratio(1, 1000000000); break;
            case N_microseconds: a[1] = ratio(1, 1000000); break;
            case N_milliseconds: a[1] = ratio(1, 1000); break;
            case N_minutes: a[1] = ratio(60, 1); break;
            case N_hours: a[1] = ratio(3600, 1); break;
            case N_days: a[1] = ratio(86400, 1); break;
            case N_weeks: a[1] = ratio(604800, 1); break;
            case N_months: a[1] = ratio(2629746, 1); break;
            case N_years: a[1] = ratio(31556952, 1); break;
            default: a[1] = ratio(1, 1);
            }
            t = lib_type(0, "duration", a, 2);
            if (id == N_sys_seconds || id == N_sys_time)
                return lib_type(0, "time_point", (struct type *[]){ TY0("system_clock"), t }, 2);
            return t;
        }
        return prim(T_I64);
    }
    return lib_type(0, "atomic", &t, 1);
}

static struct type *pair_type(struct type *a, struct type *b) {
    return lib_type(0, "pair", (struct type *[]){ a, b }, 2);
}

struct type *cpp_elem_type(struct arr *a) {
    struct type *t = a->ty;
    if (t && t->narg && a->h.flag != A_TUPLE) return t->arg[0];
    return a->h.ek ? prim(a->h.ek) : NULL;
}

static struct type *ent_type(struct ent *e)  // what an entry of a map or set is

{
    struct map *m = owner_of(e);
    if (m && m->ty && m->ty->narg)
        return m->set || m->kind == M_LIST ? m->ty->arg[0]
            : m->ty->narg > 1              ? pair_type(m->ty->arg[0], m->ty->arg[1])
                                           : NULL;
    return pair_type(cpp_type_of(e->k), cpp_type_of(e->v));
}

struct type *std_type_of(val v) {
    struct type *t[40], *u;
    int n = 0;
    switch (v.t) {
    case T_STR: return v.s->h.flag ? TY0("string_view") : TY0("string");
    case T_ARR: {
        struct arr *a = v.a;
        static const char *const names[] = { [A_LIST] = "vector",
            [A_ARRAY] = "array",
            [A_DEQUE] = "deque",
            [A_STACK] = "stack",
            [A_HEAP] = "priority_queue",
            [A_QUEUE] = "queue",
            [A_SPAN] = "span",
            [A_BITS] = "bitset",
            [A_ILIST] = "initializer_list",
            [A_BRACE] = "initializer_list" };
        if (a->ty) return a->ty;
        if (a->h.flag == A_TUPLE) {
            for (u32 i = 0; i < a->n && n < 40; i++) {
                val x = aget(a, i);
                t[n++] = x.t == T_REF ? mk_ref(cpp_type_of(x), false) : cpp_type_of(x);
            }
            return lib_type(0, n == 2 ? "pair" : "tuple", t, n);
        }
        if (a->h.flag == A_BITS) return lib_type(0, "bitset", (struct type *[]){ mk_num(vsize(a->n)) }, 1);
        u = a->h.ek ? prim(a->h.ek) : a->n ? cpp_type_of(aget(a, 0)) : prim(T_I32);
        if (a->h.flag == A_ARRAY) {
            struct type at = { .k = TY_ARR, .narg = 1, .arg = &u, .num = a->n };
            return a->ty = hashed(&at);
        }
        return lib_type(0, a->h.flag < LEN(names) && names[a->h.flag] ? names[a->h.flag] : "vector", &u, 1);
    }
    case T_MAP: return v.m->ty ? v.m->ty : TY0("map");
    case T_ENT: return ent_type(v.e);
    case T_IT: return TY0("view");
    case T_FUN:
        if (v.f->nat) {
            struct type f = { .k = TY_FN, .num = v.f->m + 1000000 };
            return hashed(&f);
        }
        break;
    case T_NAT: return v.na->ty ? v.na->ty : more_type(v);
    }
    return TY0("unknown");
}

static bool same_type(struct type *a, struct type *b) {
    if (a->k == TY_REF || b->k == TY_REF) return a->k == b->k && a->rval == b->rval && same_type(a->arg[0], b->arg[0]);
    return a->mut == b->mut && hashed(a) == hashed(b);
}

static struct type *bare(struct type *t) { return t->k == TY_REF ? t->arg[0] : t; }

static bool is_iter_type(struct type *t) {
    return t->k == TY_PTR ||
        (t->k == TY_NAME && !t->c && t->name && (strstr(t->name->s, "iterator") || !strcmp(t->name->s, "iterator")));
}

static struct type *value_type(struct type *t)  // of a container or an iterator

{
    t = bare(t);
    if (t->k == TY_PTR || t->k == TY_ARR) return hashed(t->arg[0]);
    if (t->k != TY_NAME) return NULL;
    if (t->c) {
        struct tenv *te = NULL;
        struct cls *c = cls_for(t, &te);
        struct dcl *d = find_member(c, intern("value_type", 10));
        if (d && d->kind == D_TYPE) return hashed(cpp_resolve(d->ty, te));
        d = find_member(c, intern("begin", 5));
        if (d && d->kind == D_FUNC) {
            bool ok;
            struct node n = { .op = E_METHOD, .a = konst(zero_of(t), 0), .s = d->s };
            val v = cpp_trial(&n, NULL, &ok);
            if (ok) return cpp_type_of(cpp_deref(v));
        }
        return NULL;
    }
    switch (t->name->id) {
    case N_string:
    case N_string_view: return prim(T_CHAR);
    case N_map:
    case N_multimap:
    case N_unordered_map:
    case N_unordered_multimap:
    case N_flat_map: return t->narg > 1 ? pair_type(t->arg[0], t->arg[1]) : NULL;
    case N_iterator_traits:
    case N_reverse_iterator:
    case N_move_iterator: return t->narg ? value_type(t->arg[0]) : NULL;
    }
    return t->narg ? hashed(t->arg[0]) : NULL;
}

static bool is_mapping(struct type *t) {
    switch (t->name ? t->name->id : 0) {
    case N_map:
    case N_multimap:
    case N_unordered_map:
    case N_unordered_multimap:
    case N_flat_map: return true;
    }
    return false;
}

struct type *std_member_type(struct type *t, struct sym *s, struct tenv *te) {
    struct type *a = t->narg ? t->arg[0] : NULL, *v;
    (void)te;
    if (t->k == TY_PTR && s->id != N_type) {  // iterator_traits<T*> and the like come here with their argument
        if (s->id == N_value_type || s->id == N_element_type) return hashed(t->arg[0]);
    }
    if (t->k != TY_NAME) return NULL;
    switch (s->id) {
    case N_type: {
        if (t->name->id == N_reference_wrapper) return a;
        if (is_trait(t->name->id) || (kinds[SP_STD][t->name->id] == D_NTYPE && strncmp(t->name->s, "is_", 3) == 0))
            return t;
        struct type *r = std_type_fn(t->name->id, t->arg, t->narg);
        return r;
    }
    case N_value_type:
        if (!a && t->name->id != N_string && t->name->id != N_string_view) return NULL;
        if (t->name->id == N_optional || t->name->id == N_expected || t->name->id == N_atomic) return a;
        return value_type(t);
    case N_reference:
    case N_const_reference: return (v = value_type(t)) ? mk_ref(s->id == N_reference ? v : mk_const(v), false) : NULL;
    case N_pointer:
    case N_const_pointer: return (v = t->name->id == N_unique_ptr ? a : value_type(t)) ? mk_ptr(v) : NULL;
    case N_iterator:
    case N_const_iterator:
    case N_reverse_iterator:
    case N_const_reverse_iterator:
        v = value_type(t);
        if (!v) return NULL;
        if (s->id == N_reverse_iterator || s->id == N_const_reverse_iterator)
            return lib_type(0, "reverse_iterator", (struct type *[]){ mk_ptr(v) }, 1);
        switch (t->name->id) {
        case N_map:
        case N_multimap:
        case N_unordered_map:
        case N_unordered_multimap:
        case N_set:
        case N_multiset:
        case N_unordered_set:
        case N_unordered_multiset:
        case N_list:
        case N_forward_list:
        case N_flat_map:
        case N_flat_set: return lib_type(0, "iterator", &v, 1);
        }
        return mk_ptr(v);
    case N_size_type: return prim(T_U64);
    case N_difference_type: return prim(T_I64);
    case N_key_type: return a;
    case N_mapped_type: return t->narg > 1 && is_mapping(t) ? hashed(t->arg[1]) : NULL;
    case N_first_type: return a;
    case N_second_type: return t->narg > 1 ? hashed(t->arg[1]) : NULL;
    case N_element_type: return a;
    case N_result_type:
        return t->name->id == N_mt19937_64                    ? prim(T_U64)
            : t->name->id == N_function && a && a->k == TY_FN ? a->arg[0]
            : a                                               ? a
                                                              : prim(T_U64);
    case N_rep: return t->name->id == N_duration ? a : t->narg > 1 && t->arg[1]->narg ? t->arg[1]->arg[0] : prim(T_I64);
    case N_period:
        return t->name->id == N_duration         ? t->narg > 1 ? t->arg[1] : ratio(1, 1)
            : t->narg > 1 && t->arg[1]->narg > 1 ? t->arg[1]->arg[1]
                                                 : ratio(1, 1000000000);
    case N_duration:
        if (t->name->id == N_time_point && t->narg > 1) return t->arg[1];
        return lib_type(0, "duration", (struct type *[]){ prim(T_I64), ratio(1, 1000000000) }, 2);
    case N_time_point:
        return lib_type(0, "time_point",
            (struct type *[]){ t, lib_type(0, "duration", (struct type *[]){ prim(T_I64), ratio(1, 1000000000) }, 2) },
            2);
    case N_clock: return a;
    case N_mutex_type: return a;
    case N_char_type: return prim(T_CHAR);
    case N_int_type: return prim(T_I32);
    case N_allocator_type: return TY0("allocator");
    case N_id: return TY0("thread::id");
    case N_fmtflags:
    case N_openmode:
    case N_iostate:
    case N_seekdir: return prim(T_I32);
    case N_failure: {
        struct dcl *d = find_in(cpp_std, intern("ios_failure", 11));
        return d ? d->c->self : NULL;
    }
    case N_error_type: return t->narg > 1 ? hashed(t->arg[1]) : NULL;
    case N_deleter_type: return t->narg > 1 ? hashed(t->arg[1]) : TY0("default_delete");
    case N_weak_type: return lib_type(0, "weak_ptr", t->arg, t->narg);
    case N_key_compare:
    case N_value_compare:
        return t->narg > (is_mapping(t) ? 2 : 1) ? t->arg[is_mapping(t) ? 2 : 1]
                                                 : lib_type(0, "less", t->arg, t->narg ? 1 : 0);
    case N_hasher:
        return t->narg > (is_mapping(t) ? 2 : 1) ? t->arg[is_mapping(t) ? 2 : 1]
                                                 : lib_type(0, "hash", t->arg, t->narg ? 1 : 0);
    case N_param_type:
    case N_node_type:
    case N_iterator_category:
    case N_iterator_concept:
    case N_syntax_option_type:
    case N_insert_return_type: return TY0(s->id == N_iterator_category ? "random_access_iterator_tag" : s->s);
    case N_rebind: return NULL;
    }
    if (t->name->id == N_chrono || t->name->id == N_steady_clock) return NULL;
    return NULL;
}

static struct type *signed_of(struct type *t, bool uns) {
    int g = t->k == TY_PRIM ? t->tag : T_I32;
    switch (g) {
    case T_CHAR:
    case T_I8:
    case T_U8: return prim(uns ? T_U8 : T_I8);
    case T_I16:
    case T_U16: return prim(uns ? T_U16 : T_I16);
    case T_I32:
    case T_U32: return prim(uns ? T_U32 : T_I32);
    default: return prim(uns ? T_U64 : T_I64);
    }
}

static struct type *invoke_type(struct type *f, struct type **a, int n)  // what a call gives

{
    struct node c = { .op = E_CALL }, *tail = NULL;
    bool ok;
    f = bare(f);
    if (f->k == TY_PTR && f->arg[0]->k == TY_FN) f = f->arg[0];
    if (f->k == TY_FN && f->narg) return f->arg[0];
    if (is_a(f, N_function) && f->narg && f->arg[0]->k == TY_FN) return f->arg[0]->arg[0];
    extern val closure_like(struct type * t);
    val fn = closure_like(f);
    if (fn.t == T_NIL) return NULL;
    c.a = konst(fn, 0);
    for (int i = 0; i < n; i++) {
        val v = zero_of(a[i]);
        if (v.t == T_NIL) return NULL;
        struct node *x = konst(NILV, 0);
        if (a[i]->k == TY_REF && v.t != T_REF) {
            struct arr *b = arr_new(A_ARRAY, 0, 1);
            ((val *)adata(b))[0] = v;
            v = v.t >= T_STR && v.t != T_PTR ? ref_obj(v) : ref_elem(b, 0);
            if (a[i]->arg[0]->mut) v = rset(v, rflags(v) | KONST);
            if (a[i]->rval) v = rv(v);
        }
        x->v = v;
        if (tail) tail->next = x;
        else c.b = x;
        tail = x, c.slot++;
    }
    bool was = sampling;
    sampling = true;
    val r = cpp_trial(&c, NULL, &ok);
    sampling = was;
    if (!ok) return NULL;
    if (follow(r).t == T_NIL) return mktype(TY_VOID);
    struct type *t = cpp_type_of(r);
    return r.t == T_REF ? mk_ref(t, false) : t;
}

struct type *std_type_fn(int id, struct type **a, int n) {
    struct type *t = n ? a[0] : NULL, *u;
    if (!n && id != N_void_t && id != N_index_sequence_for) return NULL;
    switch (id) {
    case N_remove_reference:
    case N_remove_reference_t: return bare(t);
    case N_remove_const:
    case N_remove_const_t:
    case N_remove_cv:
    case N_remove_cv_t:
    case N_remove_volatile:
    case N_remove_volatile_t: return t->k == TY_REF ? t : hashed(t);
    case N_remove_cvref:
    case N_remove_cvref_t: return hashed(bare(t));
    case N_decay:
    case N_decay_t:
    case N_unwrap_ref_decay_t: return decayed(t);
    case N_add_const:
    case N_add_const_t: return t->k == TY_REF ? t : mk_const(t);
    case N_add_pointer:
    case N_add_pointer_t: return mk_ptr(bare(t));
    case N_remove_pointer:
    case N_remove_pointer_t: return t->k == TY_PTR ? t->arg[0] : t;
    case N_add_lvalue_reference:
    case N_add_lvalue_reference_t: return mk_ref(bare(t), false);
    case N_add_rvalue_reference:
    case N_add_rvalue_reference_t: return t->k == TY_REF ? t : mk_ref(t, true);
    case N_conditional:
    case N_conditional_t: return n > 2 ? truthy(num_val(t)) ? a[1] : a[2] : NULL;
    case N_enable_if:
    case N_enable_if_t: return truthy(num_val(t)) ? n > 1 ? a[1] : mktype(TY_VOID) : NULL;
    case N_common_type:
    case N_common_type_t:
    case N_common_reference_t:
        u = decayed(t);
        for (int i = 1; i < n; i++) {
            struct type *w = decayed(a[i]);
            if (u == w) continue;
            if (u->k == TY_PRIM && w->k == TY_PRIM) u = prim(arith(E_ADD, mk(u->tag, 0), mk(w->tag, 0)).t);
            else if (u->k == TY_PTR && w->k == TY_NAME) u = w;
            else if (is_a(u, N_duration) && is_a(w, N_duration)) {
                extern struct type *common_duration(struct type * a, struct type * b);
                u = common_duration(u, w);
            }
        }
        return u;
    case N_make_signed:
    case N_make_signed_t: return signed_of(t, false);
    case N_make_unsigned:
    case N_make_unsigned_t: return signed_of(t, true);
    case N_underlying_type:
    case N_underlying_type_t: return t->c && t->c->kind == C_ENUM ? prim(CC(t->c)->etag) : NULL;
    case N_invoke_result:
    case N_invoke_result_t: return invoke_type(t, a + 1, n - 1);
    case N_result_of:
    case N_result_of_t: return t->k == TY_FN ? invoke_type(t->arg[0], t->arg + 1, t->narg - 1) : NULL;
    case N_tuple_element:
    case N_tuple_element_t:
        u = n > 1 ? bare(a[1]) : NULL;
        return u && is_a(u, N_array) ? u->arg[0] : u && t->num < u->narg ? u->arg[t->num] : NULL;
    case N_variant_alternative:
    case N_variant_alternative_t: return n > 1 && t->num < bare(a[1])->narg ? bare(a[1])->arg[t->num] : NULL;
    case N_type_identity:
    case N_type_identity_t: return t;
    case N_remove_extent:
    case N_remove_extent_t: return t->k == TY_ARR ? t->arg[0] : t;
    case N_remove_all_extents:
    case N_remove_all_extents_t:
        while (t->k == TY_ARR) t = t->arg[0];
        return t;
    case N_void_t: return mktype(TY_VOID);
    case N_make_index_sequence:
    case N_index_sequence_for:
    case N_make_integer_sequence: {
        struct type *l[64];
        int k = id == N_index_sequence_for ? n : (int)a[n - 1]->num;
        if (k > 60) bad_type("std::make_index_sequence: Micro C++ goes up to 60");
        for (int i = 0; i < k; i++) l[i] = hashed(mk_num(vsize((u64)i)));
        return lib_type(0, "index_sequence", l, k);
    }
    case N_iter_value_t:
    case N_range_value_t: return value_type(t);
    case N_iter_reference_t:
    case N_range_reference_t: return (u = value_type(t)) ? mk_ref(u, false) : NULL;
    case N_iter_difference_t:
    case N_range_difference_t: return prim(T_I64);
    case N_range_size_t: return prim(T_U64);
    case N_iterator_t:
    case N_sentinel_t: return std_member_type(bare(t), intern("iterator", 8), NULL);
    }
    return NULL;
}

static bool can_make(struct type *t, struct type **a, int n)  // T(a…)

{
    bool ok;
    if (t->k == TY_REF) return n == 1;
    if (t->k == TY_VOID) return false;
    if (t->k == TY_NAME && !t->c && !n) return t->name->id != N_reference_wrapper;
    if (t->k == TY_NAME && !t->c && n == 1 && bare(a[0]) != t) {
        struct type *b = hashed(bare(a[0]));
        if (b == hashed(t)) {
            if (is_a(t, N_unique_ptr) || is_a(t, N_thread) || is_a(t, N_mutex) || is_a(t, N_atomic) ||
                is_a(t, N_future) || is_a(t, N_promise) || is_a(t, N_jthread) || is_a(t, N_unique_lock))
                return a[0]->k != TY_REF || a[0]->rval;
            if (t->narg && a[0]->k == TY_REF && !a[0]->rval && (is_a(t, N_vector) || is_a(t, N_optional)))
                return can_make(t->arg[0], (struct type *[]){ mk_ref(mk_const(t->arg[0]), false) }, 1);
            return true;
        }
    }
    struct node m = { .op = E_MAKE, .ty = t }, *tail = NULL;
    for (int i = 0; i < n; i++) {
        val v = zero_of(a[i]);
        if (v.t == T_NIL) return false;
        if (a[i]->k == TY_REF && v.t >= T_STR && v.t != T_PTR) {
            v = ref_obj(v);
            if (a[i]->arg[0]->mut) v = rset(v, KONST);
            if (a[i]->rval) v = rv(v);
        }
        struct node *x = konst(NILV, 0);
        x->v = v;
        if (tail) tail->next = x;
        else m.b = x;
        tail = x, m.slot++;
    }
    bool was = sampling;
    sampling = false;  // the constructor has to be chosen in earnest …
    if (t->k == TY_NAME && t->c && t->c->kind != C_ENUM) {
        struct tenv *te = NULL;
        struct cls *c = cls_for(t, &te);
        struct ccls *x = CC(c);
        extern int ctor_fits(struct cls * c, struct tenv * te, val * a, int n);
        val l[16];
        int k = 0;
        for (struct node *p = m.b; p && k < 16; p = p->next) l[k++] = p->v;
        sampling = was;
        if (c->abstr && !(n == 1 && same_type(bare(a[0]), t))) return false;
        if (n == 1 && follow(l[0]).t == T_OBJ && follow(l[0]).in->c == c) {
            bool move = is_rv(l[0]) || l[0].t != T_REF;
            struct func *f = move && x->move ? x->move : x->copy;
            if (x->deleted || (f && f->deleted) || (!f && !move && (x->move || x->massign))) return false;
            if (f && f->body) return true;
            for (int i = 0; i < c->nf; i++)
                if (c->f[i].ty && c->f[i].ty->k != TY_PRIM) {
                    struct type *q = cpp_resolve(c->f[i].ty, te), *arg = move ? q : mk_ref(mk_const(q), false);
                    if (q->k != TY_REF && q->k != TY_PTR && !can_make(q, &arg, 1)) return false;
                }
            return true;
        }
        return ctor_fits(c, te, l, k) >= 0;  // … but it does not run
    }
    val r = cpp_trial(&m, NULL, &ok);
    (void)r;
    sampling = was;
    return ok;
}

static bool can_op(int op, struct type *a, struct type *b)  // a op b

{
    bool ok;
    struct node n = { .op = (u16)op, .a = konst(zero_of(a), 0), .b = konst(b ? zero_of(b) : NILV, 0) };
    if (n.a->v.t == T_NIL || (b && n.b->v.t == T_NIL)) return false;
    if (n.a->v.t >= T_STR && n.a->v.t != T_PTR) n.a->v = ref_obj(n.a->v);
    if (n.b->v.t >= T_STR && n.b->v.t != T_PTR) n.b->v = ref_obj(n.b->v);
    if (a->k == TY_NAME && a->c && a->c->kind != C_ENUM && (op == E_EQ || op == E_LT)) {
        struct cls *c = cls_for(a, NULL), *in;
        if (!CC(c)->eq && !CC(c)->cmp3 && !find_named(c, op_sym(op), &in) && !find_named(c, op_sym(E_CMP3), &in) &&
            !pool_of(op_sym(op)) && !pool_of(op_sym(E_CMP3)))
            return false;
    }
    bool was = sampling;
    sampling = true;
    cpp_trial(&n, NULL, &ok);
    sampling = was;
    return ok;
}

static bool range_type(struct type *t) {
    t = bare(t);
    if (t->k == TY_ARR) return true;
    if (t->k != TY_NAME) return false;
    if (t->c) return t->c->kind != C_ENUM && find_member(cls_for(t, NULL), intern("begin", 5)) != NULL;
    switch (t->name->id) {
    case N_string:
    case N_string_view:
    case N_vector:
    case N_array:
    case N_deque:
    case N_list:
    case N_forward_list:
    case N_map:
    case N_multimap:
    case N_set:
    case N_multiset:
    case N_unordered_map:
    case N_unordered_multimap:
    case N_unordered_set:
    case N_unordered_multiset:
    case N_span:
    case N_initializer_list:
    case N_flat_map:
    case N_flat_set: return true;
    }
    return !strcmp(t->name->s, "view");
}

bool std_trait(int id, struct type **t, int n, val *r) {
    struct type *a = n ? t[0] : NULL, *b = n > 1 ? t[1] : NULL, *x = a ? bare(a) : NULL;
    bool y = false, cls = x && x->k == TY_NAME && x->c && x->c->kind != C_ENUM;
    struct cls *c = cls ? cls_for(x, NULL) : NULL;
    int g = a && a->k == TY_PRIM ? a->tag : 0;
    if (!a && id != N_conjunction_v && id != N_disjunction_v && id != N_conjunction && id != N_disjunction)
        return false;
    switch (id) {
    case N_is_same:
    case N_is_same_v:
    case N_same_as: y = b && same_type(a, b); break;
    case N_is_integral:
    case N_is_integral_v:
    case N_integral: y = g >= T_BOOL && g <= T_U64; break;
    case N_is_floating_point:
    case N_is_floating_point_v:
    case N_floating_point: y = g >= T_F32; break;
    case N_is_arithmetic:
    case N_is_arithmetic_v: y = g > 0; break;
    case N_is_signed:
    case N_is_signed_v: y = g >= T_F32 || (g >= T_CHAR && g <= T_I64); break;
    case N_signed_integral: y = g >= T_CHAR && g <= T_I64; break;
    case N_is_unsigned:
    case N_is_unsigned_v:
    case N_unsigned_integral: y = g == T_BOOL || (g >= T_U8 && g <= T_U64); break;
    case N_is_pointer:
    case N_is_pointer_v: y = a->k == TY_PTR; break;
    case N_is_reference:
    case N_is_reference_v: y = a->k == TY_REF; break;
    case N_is_lvalue_reference:
    case N_is_lvalue_reference_v: y = a->k == TY_REF && !a->rval; break;
    case N_is_rvalue_reference:
    case N_is_rvalue_reference_v: y = a->k == TY_REF && a->rval; break;
    case N_is_const:
    case N_is_const_v: y = a->k != TY_REF && a->mut; break;
    case N_is_void:
    case N_is_void_v: y = a->k == TY_VOID; break;
    case N_is_array:
    case N_is_array_v: y = a->k == TY_ARR; break;
    case N_is_enum:
    case N_is_enum_v: y = a->k == TY_NAME && a->c && a->c->kind == C_ENUM; break;
    case N_is_scoped_enum:
    case N_is_scoped_enum_v: y = a->k == TY_NAME && a->c && a->c->kind == C_ENUM && CC(a->c)->scoped; break;
    case N_is_class:
    case N_is_class_v: y = a->k == TY_NAME && !(a->c && (a->c->kind == C_ENUM || CC(a->c)->isunion)); break;
    case N_is_union:
    case N_is_union_v: y = c && CC(c)->isunion; break;
    case N_is_function:
    case N_is_function_v: y = a->k == TY_FN && a->num == 0; break;
    case N_is_object:
    case N_is_object_v: y = a->k != TY_REF && a->k != TY_VOID && !(a->k == TY_FN && !a->num); break;
    case N_is_null_pointer:
    case N_is_null_pointer_v: y = is_a(a, N_nullptr_t); break;
    case N_is_fundamental:
    case N_is_fundamental_v: y = g > 0 || a->k == TY_VOID || is_a(a, N_nullptr_t); break;
    case N_is_compound:
    case N_is_compound_v: y = !(g > 0 || a->k == TY_VOID || is_a(a, N_nullptr_t)); break;
    case N_is_scalar:
    case N_is_scalar_v: y = g > 0 || a->k == TY_PTR || is_a(a, N_nullptr_t) || (a->c && a->c->kind == C_ENUM); break;
    case N_is_member_pointer:
    case N_is_member_pointer_v: y = false; break;
    case N_is_abstract:
    case N_is_abstract_v: y = c && c->abstr; break;
    case N_is_polymorphic:
    case N_is_polymorphic_v: y = c && CC(c)->poly; break;
    case N_is_final:
    case N_is_final_v: y = c && CC(c)->final; break;
    case N_is_empty:
    case N_is_empty_v: y = c && !c->nf && !CC(c)->poly; break;
    case N_is_aggregate:
    case N_is_aggregate_v:
        y = a->k == TY_ARR || is_a(a, N_array) || (c && !CC(c)->hasctor && !CC(c)->noagg && !CC(c)->poly);
        break;
    case N_has_virtual_destructor:
    case N_has_virtual_destructor_v: y = c && CC(c)->dtor && CC(c)->dtor->virt; break;
    case N_is_trivially_copyable:
    case N_is_trivially_copyable_v:
    case N_is_trivial:
    case N_is_trivial_v:
    case N_is_pod:
    case N_is_pod_v:
    case N_is_trivially_copy_constructible:
    case N_is_trivially_copy_constructible_v:
    case N_is_trivially_destructible:
    case N_is_trivially_destructible_v:
    case N_is_standard_layout:
    case N_is_standard_layout_v:
    case N_is_trivially_default_constructible:
    case N_is_trivially_default_constructible_v: {
        struct type *z = a;
        while (z->k == TY_ARR || is_a(z, N_array)) z = z->arg[0];
        y = z->k == TY_PRIM || z->k == TY_PTR || (z->c && z->c->kind == C_ENUM);
        c = z->k == TY_NAME && z->c && z->c->kind != C_ENUM ? cls_for(z, NULL) : NULL;
        if (c) {
            bool ends = id == N_is_trivially_destructible || id == N_is_trivially_destructible_v,
                 layout = id == N_is_standard_layout || id == N_is_standard_layout_v,
                 trivial = id == N_is_trivial || id == N_is_trivial_v || id == N_is_pod || id == N_is_pod_v ||
                id == N_is_trivially_default_constructible || id == N_is_trivially_default_constructible_v;
            y = ends ? !CC(c)->dtor || !CC(c)->dtor->body
                : layout
                ? !CC(c)->poly
                : !CC(c)->poly && !CC(c)->loud && !(CC(c)->dtor && CC(c)->dtor->body) && !(trivial && CC(c)->hasctor);
            for (int i = 0; i < c->nf && y; i++) {
                struct type *f = cpp_resolve(c->f[i].ty, NULL);
                val q;
                if (trivial && c->f[i].init) y = false;
                if (f->k == TY_NAME) y = std_trait(id, &f, 1, &q) && truthy(q);
            }
        }
        break;
    }
    case N_is_default_constructible:
    case N_is_default_constructible_v:
    case N_default_initializable:
    case N_is_nothrow_default_constructible:
    case N_is_nothrow_default_constructible_v: y = can_make(a, NULL, 0); break;
    case N_is_copy_constructible:
    case N_is_copy_constructible_v:
    case N_copy_constructible:
    case N_is_nothrow_copy_constructible:
    case N_is_nothrow_copy_constructible_v:
        y = a->k == TY_PRIM || a->k == TY_PTR || can_make(a, (struct type *[]){ mk_ref(mk_const(x), false) }, 1);
        break;
    case N_is_nothrow_move_constructible:
    case N_is_nothrow_move_constructible_v:
        if (c && CC(c)->move && CC(c)->move->body && !FN(CC(c)->move)->noexc) break;
        // fall through
    case N_is_move_constructible:
    case N_is_move_constructible_v:
    case N_move_constructible:
        y = a->k == TY_PRIM || a->k == TY_PTR || can_make(a, (struct type *[]){ mk_ref(x, true) }, 1);
        break;
    case N_is_constructible:
    case N_is_constructible_v:
    case N_constructible_from:
    case N_is_nothrow_constructible:
    case N_is_nothrow_constructible_v: y = can_make(a, t + 1, n - 1); break;
    case N_is_copy_assignable:
    case N_is_copy_assignable_v:
        y = !(c &&
                ((CC(c)->assign && CC(c)->assign->deleted) || CC(c)->deleted ||
                    (!CC(c)->assign && (CC(c)->move || CC(c)->massign)))) &&
            can_make(a, (struct type *[]){ mk_ref(mk_const(x), false) }, 1);
        break;
    case N_is_move_assignable:
    case N_is_move_assignable_v:
    case N_is_nothrow_move_assignable:
    case N_is_nothrow_move_assignable_v:
        y = !(c &&
            ((CC(c)->massign && CC(c)->massign->deleted) ||
                (!CC(c)->massign && CC(c)->assign && CC(c)->assign->deleted)));
        break;
    case N_is_assignable:
    case N_is_assignable_v:
    case N_assignable_from: y = b && can_make(x, (struct type *[]){ b }, 1); break;
    case N_is_destructible:
    case N_is_destructible_v:
    case N_destructible: y = !(c && CC(c)->dtor && CC(c)->dtor->deleted); break;
    case N_is_swappable:
    case N_is_swappable_v:
    case N_swappable:
    case N_movable:
        y = a->k != TY_VOID &&
            (a->k == TY_PRIM || a->k == TY_PTR || can_make(a, (struct type *[]){ mk_ref(x, true) }, 1));
        break;
    case N_copyable:
    case N_semiregular:
    case N_regular:
        y = a->k == TY_PRIM || a->k == TY_PTR ||
            (can_make(a, (struct type *[]){ mk_ref(mk_const(x), false) }, 1) &&
                (id == N_copyable || can_make(a, NULL, 0)));
        if (y && id == N_regular) y = can_op(E_EQ, x, x);
        break;
    case N_is_convertible:
    case N_is_convertible_v:
    case N_convertible_to:
    case N_common_with:
    case N_common_reference_with: {
        val v = zero_of(a);
        if (a->k == TY_REF && v.t >= T_STR && v.t != T_PTR) v = ref_obj(v);
        y = b && (a->k == TY_VOID ? b->k == TY_VOID : b->k == TY_VOID ? false : cpp_fit(v, b, NULL) >= 0);
        break;
    }
    case N_is_invocable:
    case N_is_invocable_v:
    case N_invocable:
    case N_regular_invocable: y = invoke_type(a, t + 1, n - 1) != NULL; break;
    case N_is_invocable_r:
    case N_is_invocable_r_v: {
        struct type *q = n > 1 ? invoke_type(b, t + 2, n - 2) : NULL;
        y = q && (a->k == TY_VOID || (q->k != TY_VOID && cpp_fit(zero_of(q), a, NULL) >= 0));
        break;
    }
    case N_predicate:
    case N_relation:
    case N_strict_weak_order: {
        struct type *q = invoke_type(a, t + 1, n - 1);
        y = q && bare(q)->k != TY_VOID && cpp_fit(zero_of(q), prim(T_BOOL), NULL) >= 0;
        break;
    }
    case N_equality_comparable:
    case N_equality_comparable_with: y = can_op(E_EQ, x, b ? bare(b) : x); break;
    case N_totally_ordered:
    case N_totally_ordered_with:
    case N_three_way_comparable: y = can_op(E_EQ, x, b ? bare(b) : x) && can_op(E_LT, x, b ? bare(b) : x); break;
    case N_formattable: y = x->k != TY_NAME || !x->c; break;
    case N_range:
    case N_sized_range:
    case N_input_range:
    case N_output_range:
    case N_forward_range:
    case N_common_range:
    case N_viewable_range:
    case N_borrowed_range: y = range_type(a); break;
    case N_bidirectional_range:
        y = range_type(a) && !is_a(x, N_forward_list) && !(x->name && !strncmp(x->name->s, "unordered", 9));
        break;
    case N_random_access_range:
    case N_contiguous_range:
        y = x->k == TY_ARR || is_a(x, N_vector) || is_a(x, N_array) || is_a(x, N_string) || is_a(x, N_string_view) ||
            is_a(x, N_span) || (id == N_random_access_range && is_a(x, N_deque));
        break;
    case N_view:
        y = is_a(x, N_string_view) || is_a(x, N_span) || (x->k == TY_NAME && !x->c && !strcmp(x->name->s, "view"));
        break;
    case N_input_iterator:
    case N_output_iterator:
    case N_forward_iterator:
    case N_input_or_output_iterator:
    case N_indirectly_readable:
    case N_bidirectional_iterator:
    case N_incrementable:
    case N_weakly_incrementable:
    case N_sentinel_for: y = is_iter_type(x) || (c && find_member(c, op_sym(E_DEREF))); break;
    case N_random_access_iterator:
    case N_contiguous_iterator:
    case N_sized_sentinel_for:
    case N_sortable: y = x->k == TY_PTR; break;
    case N_conjunction:
    case N_conjunction_v:
    case N_disjunction:
    case N_disjunction_v: {
        bool all = id == N_conjunction || id == N_conjunction_v;
        y = all;
        for (int i = 0; i < n && y == all; i++) {
            val q = std_static(t[i], intern("value", 5), NULL, 0, false);
            y = q.t != T_TAGS && truthy(follow(q));
        }
        break;
    }
    case N_negation:
    case N_negation_v: {
        val q = std_static(a, intern("value", 5), NULL, 0, false);
        y = !(q.t != T_TAGS && truthy(follow(q)));
        break;
    }
    case N_tuple_size:
    case N_tuple_size_v:
    case N_variant_size:
    case N_variant_size_v:
        *r = vsize(is_a(x, N_array) && x->narg > 1 ? (u64)x->arg[1]->num : (u64)x->narg);
        return true;
    case N_extent:
    case N_extent_v: *r = vsize(a->k == TY_ARR ? (u64)MAX(a->num, 0) : 0); return true;
    case N_rank:
    case N_rank_v: {
        u64 k = 0;
        for (; a->k == TY_ARR; a = a->arg[0]) k++;
        *r = vsize(k);
        return true;
    }
    case N_alignment_of:
    case N_alignment_of_v: {
        int al;
        type_size(a, &al);
        *r = vsize((u64)al);
        return true;
    }
    default: return false;
    }
    *r = vbool(y);
    return true;
}

// ---- constants ----------------------------------------------------------------------------------
val stream_std(int which);
static val file_ptr(struct nat *st) { return (val){ .t = T_PTR, .k = AT_OBJ, .o = &st->h }; }  // FILE *

static val tag_const(int id, const char *type, i64 n) {
    struct nat *a = nat_new(R_NONE);
    a->i = id, a->j = n, a->ty = TY0(type);
    return vobj(T_NAT, a);
}

static val manip(int id, i64 n, val v) {
    struct nat *a = nat_new(R_MANIP);
    a->i = id, a->j = n, a->a = v, a->ty = TY0("manipulator");
    return vobj(T_NAT, a);
}

static val number_const(int id) {
    switch (id) {
    case N_pi:
    case N_pi_v: return vdbl(M_PI);
    case N_e:
    case N_e_v: return vdbl(M_E);
    case N_sqrt2: return vdbl(M_SQRT2);
    case N_sqrt3: return vdbl(1.7320508075688772);
    case N_ln2: return vdbl(M_LN2);
    case N_ln10: return vdbl(M_LN10);
    case N_phi: return vdbl(1.618033988749895);
    case N_inv_pi: return vdbl(M_1_PI);
    case N_log2e: return vdbl(M_LOG2E);
    case N_log10e: return vdbl(M_LOG10E);
    case N_egamma: return vdbl(0.5772156649015329);
    case N_inv_sqrtpi: return vdbl(0.5641895835477563);
    default: return vdbl(0.5773502691896257);
    }
}

val cpp_std_const(int id, int sp) {
    if (sp == SP_NUMBERS) return number_const(id);
    if (sp == SP_HOLDERS)
        return tag_const(N_placeholders, "placeholder",
            id == N__1       ? 1
                : id == N__2 ? 2
                : id == N__3 ? 3
                : id == N__4 ? 4
                : id == N__5 ? 5
                : id == N__6 ? 6
                : id == N__7 ? 7
                : id == N__8 ? 8
                             : 9);
    if (sp == SP_REGEX) return vint(id == N_icase ? 1 : id == N_multiline ? 4 : id == N_format_first_only ? 64 : 0);
    switch (id) {
    case N_cout:
    case N_wcout: return stream_std(0);
    case N_cerr:
    case N_clog: return stream_std(1);
    case N_cin: return stream_std(2);
    case N_stdout:
    case N_stderr:
    case N_stdin: return file_ptr(follow(stream_std(id == N_stdout ? 0 : id == N_stderr ? 1 : 2)).na);
    case N_NULL: return (val){ .t = T_PTR, .k = AT_SLOT };
    case N_EOF: return vint(-1);
    case N_RAND_MAX:
    case N_INT_MAX:
    case N_INT32_MAX: return vint(INT32_MAX);
    case N_INT_MIN:
    case N_INT32_MIN: return vint(INT32_MIN);
    case N_EXIT_SUCCESS:
    case N_SEEK_SET: return vint(0);
    case N_EXIT_FAILURE:
    case N_SEEK_CUR: return vint(1);
    case N_SEEK_END:
    case N_SIGINT: return vint(2);
    case N_SIGABRT: return vint(6);
    case N_SIGFPE: return vint(8);
    case N_SIGSEGV: return vint(11);
    case N_SIGTERM: return vint(15);
    case N_CLOCKS_PER_SEC: return vlong(1000000);
    case N_CHAR_BIT: return vint(8);
    case N_CHAR_MAX:
    case N_SCHAR_MAX:
    case N_INT8_MAX: return vint(127);
    case N_CHAR_MIN:
    case N_SCHAR_MIN:
    case N_INT8_MIN: return vint(-128);
    case N_UCHAR_MAX:
    case N_UINT8_MAX: return vint(255);
    case N_SHRT_MAX:
    case N_INT16_MAX: return vint(32767);
    case N_SHRT_MIN:
    case N_INT16_MIN: return vint(-32768);
    case N_USHRT_MAX:
    case N_UINT16_MAX: return vint(65535);
    case N_UINT_MAX:
    case N_UINT32_MAX: return mk(T_U32, UINT32_MAX);
    case N_LONG_MAX:
    case N_LLONG_MAX:
    case N_INT64_MAX:
    case N_PTRDIFF_MAX: return vlong(INT64_MAX);
    case N_LONG_MIN:
    case N_LLONG_MIN:
    case N_INT64_MIN: return vlong(INT64_MIN);
    case N_ULONG_MAX:
    case N_ULLONG_MAX:
    case N_UINT64_MAX:
    case N_SIZE_MAX:
    case N_dynamic_extent: return vsize(UINT64_MAX);
    case N_DBL_MAX:
    case N_LDBL_MAX: return vdbl(1.7976931348623157e308);
    case N_DBL_MIN: return vdbl(2.2250738585072014e-308);
    case N_DBL_EPSILON:
    case N_LDBL_EPSILON: return vdbl(2.220446049250313e-16);
    case N_DBL_DIG: return vint(15);
    case N_FLT_MAX: return (val){ .t = T_F32, .d = 3.4028234663852886e38 };
    case N_FLT_MIN: return (val){ .t = T_F32, .d = 1.1754943508222875e-38 };
    case N_FLT_EPSILON: return (val){ .t = T_F32, .d = 1.1920928955078125e-07 };
    case N_M_PI: return vdbl(M_PI);
    case N_M_E: return vdbl(M_E);
    case N_M_PI_2: return vdbl(M_PI_2);
    case N_M_PI_4: return vdbl(M_PI_4);
    case N_M_SQRT2: return vdbl(M_SQRT2);
    case N_M_LN2: return vdbl(M_LN2);
    case N_M_LN10: return vdbl(M_LN10);
    case N_HUGE_VAL: return vdbl(INFINITY);
    case N_INFINITY: return (val){ .t = T_F32, .d = INFINITY };
    case N_NAN: return (val){ .t = T_F32, .d = NAN };
    case N_BUFSIZ: return vint(8192);
    case N___cplusplus: return vlong(202302);
    case N_nullopt: return tag_const(id, "nullopt_t", 0);
    case N_ignore: return tag_const(id, "ignore", 0);
    case N_piecewise_construct: return tag_const(id, "piecewise_construct_t", 0);
    case N_in_place: return tag_const(id, "in_place_t", 0);
    case N_unexpect: return tag_const(id, "unexpect_t", 0);
    case N_defer_lock: return tag_const(id, "defer_lock_t", 0);
    case N_adopt_lock: return tag_const(id, "adopt_lock_t", 0);
    case N_try_to_lock: return tag_const(id, "try_to_lock_t", 0);
    case N_nothrow:
    case N_from_range:
    case N_allocator_arg:
    case N_default_sentinel:
    case N_unreachable_sentinel:
    case N_seq:
    case N_par:
    case N_par_unseq:
    case N_unseq: return tag_const(id, "tag", 0);
    case N_memory_order_relaxed:
    case N_memory_order_acquire:
    case N_memory_order_release:
    case N_memory_order_acq_rel:
    case N_memory_order_seq_cst:
    case N_memory_order_consume: return tag_const(N_memory_order, "memory_order", 0);
    }
    return manip(id, 0, NILV);
}

static val limits(struct type *t, int id)  // numeric_limits<T>

{
    int g = t && t->k == TY_PRIM ? t->tag : 0;
    bool flt = g >= T_F32, dbl = g == T_F64;
    static const i64 lo[] = { [T_BOOL] = 0,
        [T_CHAR] = -128,
        [T_I8] = -128,
        [T_I16] = -32768,
        [T_I32] = INT32_MIN,
        [T_I64] = INT64_MIN,
        [T_U64] = 0 },
                     hi[] = { [T_BOOL] = 1,
                         [T_CHAR] = 127,
                         [T_I8] = 127,
                         [T_I16] = 32767,
                         [T_I32] = INT32_MAX,
                         [T_I64] = INT64_MAX,
                         [T_U8] = 255,
                         [T_U16] = 65535,
                         [T_U32] = UINT32_MAX,
                         [T_U64] = -1 };
    static const u8 digits[] = { [T_BOOL] = 1,
        [T_CHAR] = 7,
        [T_I8] = 7,
        [T_I16] = 15,
        [T_I32] = 31,
        [T_I64] = 63,
        [T_U8] = 8,
        [T_U16] = 16,
        [T_U32] = 32,
        [T_U64] = 64,
        [T_F32] = 24,
        [T_F64] = 53 };
#define FL(a, b) ((val){ .t = (u8)g, .d = dbl ? (a) : (b) })
    switch (id) {
    case N_max: return flt ? FL(1.7976931348623157e308, 3.4028234663852886e38) : mk(g, hi[g]);
    case N_min: return flt ? FL(2.2250738585072014e-308, 1.1754943508222875e-38) : mk(g, lo[g]);
    case N_lowest: return flt ? FL(-1.7976931348623157e308, -3.4028234663852886e38) : mk(g, lo[g]);
    case N_epsilon: return flt ? FL(2.220446049250313e-16, 1.1920928955078125e-07) : mk(g, 0);
    case N_infinity: return flt ? FL(INFINITY, INFINITY) : mk(g, 0);
    case N_quiet_NaN:
    case N_signaling_NaN: return flt ? FL(NAN, NAN) : mk(g, 0);
    case N_denorm_min: return flt ? FL(4.9406564584124654e-324, 1.401298464324817e-45) : mk(g, 0);
    case N_round_error: return flt ? FL(0.5, 0.5) : mk(g, 0);
    case N_digits: return vint(digits[g]);
    case N_digits10: return vint(flt ? dbl ? 15 : 6 : (int)(digits[g] * 0.30103));
    case N_max_digits10: return vint(flt ? dbl ? 17 : 9 : 0);
    case N_radix: return vint(2);
    case N_max_exponent: return vint(flt ? dbl ? 1024 : 128 : 0);
    case N_min_exponent: return vint(flt ? dbl ? -1021 : -125 : 0);
    case N_max_exponent10: return vint(flt ? dbl ? 308 : 38 : 0);
    case N_min_exponent10: return vint(flt ? dbl ? -307 : -37 : 0);
    case N_is_signed: return vbool(flt || (g >= T_CHAR && g <= T_I64));
    case N_is_integer:
    case N_is_exact: return vbool(g && !flt);
    case N_is_specialized: return vbool(g != 0);
    case N_has_infinity:
    case N_has_quiet_NaN:
    case N_is_iec559: return vbool(flt);
    case N_is_bounded: return vbool(g != 0);
    case N_is_modulo: return vbool(g >= T_U8 && g <= T_U64);
    }
    return NOVAL;
}

val std_static(struct type *t, struct sym *s, val *a, int n, bool call) {
    val r;
    if (t->k == TY_PTR && s->id == N_value) return NOVAL;
    if (t->k != TY_NAME) return NOVAL;
    int id = t->name->id;
    if (s->id == N_value && !call) {  // is_same<A, B>::value
        if (id == N_integral_constant && t->narg > 1) return num_val(t->arg[1]);
        if (id == N_is_base_of && t->narg == 2) {
            struct type *b = t->arg[0], *d = t->arg[1];
            if (!b->c || !d->c || b->c->kind == C_ENUM || d->c->kind == C_ENUM) return vbool(false);
            struct cls *x = cls_for(b, NULL), *y = cls_for(d, NULL);
            return vbool(x == y || part_off(y, x) >= 0);
        }
        return std_trait(id, t->arg, t->narg, &r) ? r : NOVAL;
    }
    switch (id) {
    case N_numeric_limits: return limits(t->narg ? hashed(t->arg[0]) : NULL, s->id);
    case N_string:
    case N_string_view:
        if (s->id == N_npos) return vsize(UINT64_MAX);
        break;
    case N_ios:
    case N_ios_base:
    case N_ofstream:
    case N_ifstream:
    case N_fstream:
    case N_ostream:
    case N_istream:
    case N_iostream:
    case N_stringstream:
        switch (s->id) {
        case N_in: return vint(8);
        case N_out: return vint(16);
        case N_app: return vint(1);
        case N_ate: return vint(2);
        case N_binary: return vint(4);
        case N_trunc: return vint(32);
        case N_noreplace: return vint(64);
        case N_beg: return vint(0);
        case N_cur: return vint(1);
        case N_end: return vint(2);
        case N_goodbit: return vint(0);
        case N_badbit: return vint(1);
        case N_eofbit: return vint(2);
        case N_failbit: return vint(4);
        case N_sync_with_stdio: return vbool(true);
        case N_hex: return vint(1);
        case N_oct: return vint(2);
        case N_dec: return vint(0);
        case N_basefield: return vint(3);
        case N_left: return vint(4);
        case N_right: return vint(8);
        case N_internal: return vint(16);
        case N_adjustfield: return vint(28);
        case N_fixed: return vint(32);
        case N_scientific: return vint(64);
        case N_floatfield: return vint(96);
        case N_boolalpha: return vint(128);
        case N_showbase: return vint(256);
        case N_uppercase: return vint(512);
        case N_showpos: return vint(1024);
        case N_showpoint: return vint(2048);
        }
        break;
    case N_ratio:
        if (s->id == N_num || s->id == N_den) {
            i64 p = t->narg ? t->arg[0]->num : 1, q = t->narg > 1 ? t->arg[1]->num : 1, x = p, y = q;
            while (y) {
                i64 z = x % y;
                x = y, y = z;
            }
            return vlong((s->id == N_num ? p : q) / MAX(x, 1));
        }
        break;
    case N_char_traits:
        if (s->id == N_length && n == 1) return vsize(to_str(follow(a[0]))->len);
        if (s->id == N_eof) return vint(-1);
        break;
    case N_index_sequence:
        if (s->id == N_size) return vsize((u64)t->narg);
        break;
    case N_regex: return cpp_std_const(s->id, SP_REGEX);
    case N_memory_order: return cpp_std_const(N_memory_order_seq_cst, SP_STD);
    }
    extern val more_static(struct type * t, struct sym * s, val * a, int n, bool call);
    return more_static(t, s, a, n, call);
}

// ---- strings ------------------------------------------------------------------------------------
val cstr(struct str *s, u32 at) {
    s->h.ek = 1;
    return (val){ .t = T_PTR, .k = AT_ELEM, .n = at, .o = &s->h };
}

bool is_cstr(val v) {
    if (v.t == T_PTR)
        return v.o && v.k == AT_ELEM && (v.o->kind == K_STR || (v.o->kind == K_ARR && v.a->h.ek == T_CHAR));
    return v.t == T_ARR && v.a->h.ek == T_CHAR && v.a->h.flag == A_ARRAY;
}

bool is_text(val v) { return v.t == T_STR || is_cstr(v); }

struct str *to_str(val v) {
    v = follow(v);
    if (v.t == T_STR) return v.s;
    if (v.t == T_PTR && v.o && v.k == AT_ELEM && v.o->kind == K_STR) {
        struct str *s = v.s;
        if (v.n > s->len) return str_new("", 0);
        int n = (int)strnlen(s->s + v.n, s->len - v.n);
        return !v.n && n == (int)s->len && !s->h.flag && s->h.ek ? s : str_new(s->s + v.n, n);
    }
    if ((v.t == T_PTR || v.t == T_ARR) && v.o && v.o->kind == K_ARR && v.a->h.ek == T_CHAR) {
        u32 from = v.t == T_PTR ? v.n : 0;
        // it may go on in the next row
        u32 end = v.a->h.flag == A_ARRAY && v.a->cap > v.a->off ? v.a->cap - v.a->off : v.a->n;
        if (from >= end) return str_new("", 0);
        const char *s = (const char *)adata(v.a) + from;
        return str_new(s, (int)strnlen(s, end - from));
    }
    if (v.t == T_CHAR) {
        char c = (char)v.i;
        return str_new(&c, 1);
    }
    if (v.t == T_PTR && !v.o) throw_new("logic_error", "basic_string: construction from null is not valid");
    struct str *o = str_room(30);
    std_text(o, v);
    return o;
}

static struct str *view_of(val v)  // the text of anything that can become a string_view, without a copy when possible

{
    v = follow(v);
    if (v.t == T_OBJ) {
        bool ok;
        val r = cpp_conv_op(v, TY0("string_view"), &ok);
        if (!ok) r = cpp_conv_op(v, TY0("string"), &ok);
        if (ok) return r.s;
        bad_type("cannot convert '%s' to 'std::string_view'", type_str(cpp_type_of(v)));
    }
    if (v.t == T_NAT && v.na->type == R_PATH) return follow(v.na->a).s;
    if (v.t == T_NAT && v.na->type == R_SUB) return sub_text(v.na);
    if (v.t == T_NAT && v.na->type == R_SLICE) {  // a part of a text: from split
        struct rng r;
        rng_all(&r, v);
        struct str *o = str_room((int)r.n);
        for (i64 i = 0; i < r.n; i++) {
            char c = (char)to_i(rng_get(&r, i));
            str_add(o, &c, 1);
        }
        return o;
    }
    return to_str(v);
}

static val sview(const char *s, int n) {
    val v = vstrn(s, n);
    v.s->h.flag = 2;
    return v;
}

#define NPOS UINT64_MAX

static u64 find_text(const struct str *s, const char *t, u64 n, u64 from) {
    if (from > s->len || n > s->len - from) return NPOS;
    if (!n) return from;
    const char *p = memmem(s->s + from, s->len - from, t, n);
    return p ? (u64)(p - s->s) : NPOS;
}

static u64 rfind_text(const struct str *s, const char *t, u64 n, u64 from) {
    if (n > s->len) return NPOS;
    for (u64 i = MIN(from, s->len - n) + 1; i-- > 0;)
        if (!memcmp(s->s + i, t, n)) return i;
    return NPOS;
}

static void str_changed(struct str *s) { s->hash = 0, s->ascii = 2; }
static void splice_text(struct str *s, u64 at, u64 n, const char *t, u64 m)  // replaces n characters

{
    char *copy = NULL;
    if (t >= s->s && t < s->s + s->len) t = copy = memcpy(malloc(m + 1), t, m);  // a part of itself
    if (m > n) {
        u32 old = s->len;
        for (u64 k = m - n; k > 0;) {
            static const char pad[256];
            int c = (int)MIN(k, sizeof pad);
            str_add(s, pad, c), k -= (u64)c;
        }
        memmove(s->s + at + m, s->s + at + n, old - at - n);
    } else {
        memmove(s->s + at + m, s->s + at + n, s->len - at - n);
        s->len -= (u32)(n - m), s->s[s->len] = 0;
    }
    if (m) memcpy(s->s + at, t, m);
    str_changed(s);
    free(copy);
}

struct piece {
    const char *s;
    u64 n;
    struct str *keep;
    char one;
};

// (count, char), (text), (pointer, count), (text, position, count), (first, last): how many arguments it took
static int text_arg(val *a, int n, struct piece *p) {
    val x = follow(a[0]), y = n > 1 ? follow(a[1]) : NILV;
    *p = (struct piece){ 0 };
    if (n > 1 && IS_NUM(x) && (y.t == T_CHAR || (IS_NUM(y) && x.t != T_CHAR))) {
        p->n = (u64)to_i(x);
        if (p->n > 1u << 30) throw_new("length_error", "basic_string::_M_replace_aux");
        p->keep = str_room((int)p->n + 1);
        memset(p->keep->s, (int)to_i(y), p->n), p->keep->s[p->n] = 0, p->keep->len = (u32)p->n, p->keep->ascii = 2;
        p->s = p->keep->s;
        return 2;
    }
    if (x.t == T_CHAR || (IS_NUM(x) && n == 1)) {
        p->keep = str_room(2);
        p->keep->s[0] = (char)to_i(x), p->keep->len = 1, p->keep->ascii = 2, p->s = p->keep->s, p->n = 1;
        return 1;
    }
    if (n > 1 && x.t == T_PTR && y.t == T_PTR && x.o == y.o && x.o && x.k == AT_ELEM) {
        if (x.o->kind == K_STR) {
            p->keep = x.s, p->s = x.s->s + x.n, p->n = y.n - x.n;
            return 2;
        }
        p->keep = str_room((int)(y.n - x.n) + 1);
        for (u32 i = x.n; i < y.n; i++) {
            char c = (char)to_i(aget(x.a, i));
            str_add(p->keep, &c, 1);
        }
        p->s = p->keep->s, p->n = p->keep->len;
        return 2;
    }
    if (x.t == T_ARR && (x.a->h.flag == A_BRACE || x.a->h.flag == A_ILIST || x.a->h.flag == A_LIST)) {
        p->keep = str_room((int)x.a->n + 1);
        for (u32 i = 0; i < x.a->n; i++) {
            char c = (char)to_i(follow(aget(x.a, i)));
            str_add(p->keep, &c, 1);
        }
        p->s = p->keep->s, p->n = p->keep->len;
        return 1;
    }
    if (n > 1 && !is_text(x) && (x.t == T_PTR || x.t == T_NAT || x.t == T_IT)) {  // any two iterators
        p->keep = str_room(20);
        for (val i = x; !it_eq(i, y); i = it_inc(i, 1)) {
            char c = (char)to_i(follow(it_get(i)));
            str_add(p->keep, &c, 1);
        }
        p->s = p->keep->s, p->n = p->keep->len;
        return 2;
    }
    if (n > 1 && is_cstr(x) && IS_NUM(y)) {  // exactly so many, also behind a zero
        u64 k = (u64)to_i(y);
        if (x.t == T_PTR && x.o->kind == K_STR)
            p->keep = x.s, p->s = x.s->s + x.n, p->n = MIN(k, (u64)x.s->len - MIN(x.n, x.s->len));
        else {
            u32 from = x.t == T_PTR ? x.n : 0;
            p->s = (const char *)adata(x.a) + from, p->n = MIN(k, x.a->n - from);
            p->keep = str_new(p->s, (int)p->n), p->s = p->keep->s;
        }
        return 2;
    }
    p->keep = view_of(x), p->s = p->keep->s, p->n = p->keep->len;
    if (n > 1 && IS_NUM(y)) {
        u64 from = (u64)to_i(y), k = n > 2 ? (u64)to_i(a[2]) : NPOS;
        if (from > p->n)
            throw_new("out_of_range",
                "basic_string::basic_string: __pos (which is %llu) > this->size() (which is %llu)",
                (unsigned long long)from, (unsigned long long)p->n);
        p->s += from, p->n = MIN(k, p->n - from);
        return n > 2 ? 3 : 2;
    }
    return 1;
}

static void check_pos(const char *fn, const char *what, u64 at, u64 size) {
    if (at > size)
        throw_new("out_of_range", "%s: %s (which is %llu) > this->size() (which is %llu)", fn, what,
            (unsigned long long)at, (unsigned long long)size);
}

static val str_make(val *a, int n) {
    struct piece p;
    if (!n) return vstrn("", 0);
    if (n == 1 && a[0].t == T_STR && !a[0].s->h.flag) return cpp_own(a[0]);
    val x = follow(a[0]);
    if (n == 1 && x.t == T_STR && a[0].t == T_REF && !x.s->h.flag) return cpp_take(a[0]);
    text_arg(a, n, &p);
    return vstrn(p.s, (int)p.n);
}

static bool one_of(char c, const char *t, u64 n) { return n && memchr(t, c, n) != NULL; }

val cpp_str_method(val at, struct sym *s, val *a, int n, struct node *site) {
    struct str *o = follow(at).s, *t;
    struct piece p;
    val x = n ? follow(a[0]) : NILV;
    u64 i, k;
    (void)site;
    switch (s->id) {
    case N_size:
    case N_length: return vsize(o->len);
    case N_empty: return vbool(!o->len);
    case N_max_size: return vsize(o->h.flag ? 4611686018427387899ull : 9223372036854775807ull);
    case N_capacity: return vsize(MAX(o->cap - 1, 15));
    case N_c_str:
    case N_data: return (val){ .t = T_PTR, .k = AT_ELEM, .x = o->h.flag || s->id == N_c_str ? KONST : 0, .o = &o->h };
    case N_begin:
    case N_cbegin: return (val){ .t = T_PTR, .k = AT_ELEM, .o = &o->h };
    case N_end:
    case N_cend: return (val){ .t = T_PTR, .k = AT_ELEM, .n = o->len, .o = &o->h };
    case N_front: return ref_elem(o, 0);
    case N_back:
        if (!o->len) {
            if (sampling) return mk(T_CHAR, 0);
            bad_type("back() of an empty string");
        }
        return ref_elem(o, o->len - 1);
    case N_at:
        i = (u64)to_i(x);
        if (i >= o->len && !sampling)
            throw_new("out_of_range", "%s: __n (which is %llu) >= this->size() (which is %u)",
                o->h.flag ? "basic_string_view::at" : "basic_string::at", (unsigned long long)i, o->len);
        return ref_elem(o, (u32)i);
    case N_clear: o->len = 0, o->s[0] = 0, str_changed(o); return NILV;
    case N_push_back: {
        char c = (char)to_i(x);
        str_add(o, &c, 1);
        return NILV;
    }
    case N_pop_back:
        if (!o->len) bad_type("pop_back() of an empty string");
        o->s[--o->len] = 0, str_changed(o);
        return NILV;
    case N_append:
        text_arg(a, n, &p);
        splice_text(o, o->len, 0, p.s, p.n);
        return at;
    case N_append_range: text_arg(a, 1, &p), splice_text(o, o->len, 0, p.s, p.n); return at;
    case N_assign: text_arg(a, n, &p), splice_text(o, 0, o->len, p.s, p.n); return at;
    case N_insert: {
        bool it = x.t == T_PTR;
        i = it ? x.n : (u64)to_i(x);
        check_pos("basic_string::insert", "__pos", i, o->len);
        text_arg(a + 1, n - 1, &p);
        splice_text(o, i, 0, p.s, p.n);
        return it ? (val){ .t = T_PTR, .k = AT_ELEM, .n = (u32)i, .o = &o->h } : at;
    }
    case N_erase:
        if (x.t == T_PTR) {
            k = n > 1 ? follow(a[1]).n - x.n : 1;
            splice_text(o, x.n, k, "", 0);
            return x;
        }
        i = n ? (u64)to_i(x) : 0, k = n > 1 ? (u64)to_i(a[1]) : NPOS;
        check_pos("basic_string::erase", "__pos", i, o->len);
        splice_text(o, i, MIN(k, o->len - i), "", 0);
        return at;
    case N_replace:
        if (x.t == T_PTR) i = x.n, k = follow(a[1]).n - x.n;
        else i = (u64)to_i(x), k = (u64)to_i(a[1]);
        check_pos("basic_string::replace", "__pos", i, o->len);
        text_arg(a + 2, n - 2, &p);
        splice_text(o, i, MIN(k, o->len - i), p.s, p.n);
        return at;
    case N_substr:
    case N_subview:
        i = n ? (u64)to_i(x) : 0, k = n > 1 ? (u64)to_i(a[1]) : NPOS;
        check_pos(o->h.flag ? "basic_string_view::substr"
                : is_rv(at) ? "string::string"
                            : "basic_string::substr",
            "__pos", i, o->len);
        k = MIN(k, o->len - i);
        return o->h.flag ? sview(o->s + i, (int)k) : vstrn(o->s + i, (int)k);
    case N_find:
    case N_rfind: {
        bool back = s->id == N_rfind;
        i = n > 1 ? (u64)to_i(a[1]) : back ? NPOS : 0;
        if (x.t == T_CHAR || IS_NUM(x)) p.one = (char)to_i(x), p.s = &p.one, p.n = 1;
        else {
            t = view_of(x), p.s = t->s, p.n = t->len;
            if (n > 2) p.n = MIN(p.n, (u64)to_i(a[2]));
        }
        return vsize(back ? rfind_text(o, p.s, p.n, i) : find_text(o, p.s, p.n, i));
    }
    case N_contains:
        if (x.t == T_CHAR) p.one = (char)x.i, p.s = &p.one, p.n = 1;
        else t = view_of(x), p.s = t->s, p.n = t->len;
        return vbool(find_text(o, p.s, p.n, 0) != NPOS);
    case N_starts_with:
    case N_ends_with:
        if (x.t == T_CHAR) p.one = (char)x.i, p.s = &p.one, p.n = 1;
        else t = view_of(x), p.s = t->s, p.n = t->len;
        return vbool(p.n <= o->len && !memcmp(s->id == N_starts_with ? o->s : o->s + o->len - p.n, p.s, p.n));
    case N_find_first_of:
    case N_find_first_not_of:
    case N_find_last_of:
    case N_find_last_not_of: {
        bool last = s->id == N_find_last_of || s->id == N_find_last_not_of,
             want = s->id == N_find_first_of || s->id == N_find_last_of;
        i = n > 1 ? (u64)to_i(a[1]) : last ? NPOS : 0;
        if (x.t == T_CHAR || IS_NUM(x)) p.one = (char)to_i(x), p.s = &p.one, p.n = 1;
        else {
            t = view_of(x), p.s = t->s, p.n = t->len;
            if (n > 2) p.n = MIN(p.n, (u64)to_i(a[2]));
        }
        if (last) {
            for (i = MIN(i, (u64)o->len - 1) + 1; o->len && i-- > 0;)
                if (one_of(o->s[i], p.s, p.n) == want) return vsize(i);
        } else
            for (; i < o->len; i++)
                if (one_of(o->s[i], p.s, p.n) == want) return vsize(i);
        return vsize(NPOS);
    }
    case N_compare: {
        const char *q = o->s;
        k = o->len;
        int used = 0;
        if (n >= 3 || (n == 2 && IS_NUM(x))) {
            i = (u64)to_i(x);
            check_pos("basic_string::compare", "__pos", i, o->len);
            q += i, k = MIN((u64)to_i(a[1]), k - i), used = 2;
        }
        text_arg(a + used, n - used, &p);
        int c = memcmp(q, p.s, MIN(k, p.n));
        if (!c) {
            i64 d = (i64)k - (i64)p.n;
            c = d > INT32_MAX ? INT32_MAX : d < INT32_MIN ? INT32_MIN : (int)d;
        }
        return vint(c);
    }
    case N_resize:
        i = (u64)to_i(x);
        if (i <= o->len) o->len = (u32)i, o->s[i] = 0, str_changed(o);
        else {
            char c = n > 1 ? (char)to_i(a[1]) : 0;
            struct str *q = str_room((int)(i - o->len) + 1);
            memset(q->s, c, i - o->len);
            str_add(o, q->s, (int)(i - o->len));
        }
        return NILV;
    case N_reserve:
        i = n ? (u64)to_i(x) : 0;
        if (i > MAX(o->cap - 1, 15)) {
            struct buf *b = gc_new(K_BUF, sizeof *b + i + 1);
            memcpy(b->data, o->s, o->len + 1);
            o->b = b, o->s = (char *)b->data, o->cap = (u32)i + 1;
        }
        return NILV;
    case N_shrink_to_fit: o->cap = MAX(o->len, 15) + 1 <= o->cap ? MAX(o->len, 15) + 1 : o->cap; return NILV;
    case N_copy: {
        i = n > 2 ? (u64)to_i(a[2]) : 0, k = MIN((u64)to_i(a[1]), o->len - i);
        for (u64 j = 0; j < k; j++) {
            val q = x;
            q.t = T_REF, q.n += (u32)j;
            store(q, mk(T_CHAR, o->s[i + j]));
        }
        return vsize(k);
    }
    case N_swap: {
        struct str h = *o, *q = x.s;
        if (o->s == o->in || q->s == q->in) {
            val u = vstrn(o->s, (int)o->len);
            splice_text(o, 0, o->len, q->s, q->len), splice_text(q, 0, q->len, u.s->s, u.s->len);
            return NILV;
        }
        o->len = q->len, o->cap = q->cap, o->s = q->s, o->b = q->b, q->len = h.len, q->cap = h.cap, q->s = h.s,
        q->b = h.b;
        str_changed(o), str_changed(q);
        return NILV;
    }
    case N_remove_prefix: splice_text(o, 0, MIN((u64)to_i(x), o->len), "", 0); return NILV;
    case N_remove_suffix: o->len -= (u32)MIN((u64)to_i(x), o->len), o->s[o->len] = 0, str_changed(o); return NILV;
    case N_rbegin:
    case N_rend:
    case N_crbegin:
    case N_crend: {
        struct nat *r = nat_new(R_RITER);
        r->a = (val){ .t = T_PTR, .k = AT_ELEM, .n = s->id == N_rbegin || s->id == N_crbegin ? o->len : 0, .o = &o->h };
        return vobj(T_NAT, r);
    }
    case N_get_allocator: return tag_const(0, "allocator", 0);
    }
    return NOVAL;
}

static struct str *plain_text(val v) {
    v = follow(v);
    return v.t == T_STR ? v.s : to_str(v);
}

static bool text_oper(int op, val a, val b, val *r) {
    val x = follow(a), y = follow(b);
    if (x.t == T_OBJ || y.t == T_OBJ) return false;
    if (op == E_ADD) {
        if ((x.t != T_STR && y.t != T_STR) || !(is_text(x) || x.t == T_CHAR) || !(is_text(y) || y.t == T_CHAR))
            return false;
        char p[2] = { (char)x.i, (char)y.i };
        struct str *s = x.t == T_CHAR ? NULL : plain_text(x), *t = y.t == T_CHAR ? NULL : plain_text(y);
        if (a.t == T_STR && !s->h.flag) {  // a temporary value grows
            str_add(s, t ? t->s : p + 1, t ? (int)t->len : 1);
            *r = a;
            return true;
        }
        struct str *o = str_room((s ? (int)s->len : 1) + (t ? (int)t->len : 1));
        str_add(o, s ? s->s : p, s ? (int)s->len : 1), str_add(o, t ? t->s : p + 1, t ? (int)t->len : 1);
        *r = vS(o);
        return true;
    }
    if (op == E_ADD << 8 && x.t == T_STR) {
        if (y.t == T_CHAR || IS_NUM(y)) {
            char c = (char)to_i(y);
            str_add(x.s, &c, 1);
        } else {
            struct piece p;
            if (y.t == T_STR) p.s = y.s->s, p.n = y.s->len;
            else text_arg(&y, 1, &p);
            if (p.s >= x.s->s && p.s <= x.s->s + x.s->len) splice_text(x.s, x.s->len, 0, p.s, p.n);
            else str_add(x.s, p.s, (int)p.n);
        }
        *r = a;
        return true;
    }
    if (op >= E_LT && op <= E_CMP3 && (x.t == T_STR || y.t == T_STR)) {
        if (!is_text(x) || !is_text(y)) return false;
        struct str *s = plain_text(x), *t = plain_text(y);
        int c = memcmp(s->s, t->s, MIN(s->len, t->len));
        if (!c) c = (s->len > t->len) - (s->len < t->len);
        *r = op == E_LT  ? vbool(c < 0)
            : op == E_LE ? vbool(c <= 0)
            : op == E_GT ? vbool(c > 0)
            : op == E_GE ? vbool(c >= 0)
            : op == E_EQ ? vbool(!c)
            : op == E_NE ? vbool(c != 0)
                         : compare(E_CMP3, vint(c), vint(0));
        return true;
    }
    if (op == E_INDEX && x.t == T_STR && IS_NUM(y)) {
        if ((u64)to_i(y) > x.s->len) {
            if (sampling) return *r = mk(T_CHAR, 0), true;
            struct str *o = str_room(100);
            str_fmt(o, "%s:%d: character %lld of a string of %u characters\n", file_name, cur_line(),
                (long long)to_i(y), x.s->len);
            err_out(o->s, (int)o->len);
            leave(134);
        }
        *r = ref_elem(x.s, (u32)to_i(y));
        return true;
    }
    return false;
}

// ---- streams ------------------------------------------------------------------------------------
struct stream {
    int kind, fd, width, prec;
    u32 fl;
    u8 state, in, out, app, exc, last;
    char fill;
    u32 at, wat;
    i64 base, got;
};

enum { ST_OUT, ST_ERR, ST_IN, ST_STR, ST_FILE };

enum {
    F_HEX = 1,
    F_OCT = 2,
    F_LEFT = 4,
    F_RIGHT = 8,
    F_INTERNAL = 16,
    F_FIXED = 32,
    F_SCI = 64,
    F_BOOL = 128,
    F_BASE = 256,
    F_UPPER = 512,
    F_PLUS = 1024,
    F_POINT = 2048,
    F_NOSKIP = 4096,
    F_UNIT = 8192
};

enum { S_BAD = 1, S_EOF = 2, S_FAIL = 4 };
#define ST(n) ((struct stream *)((struct buf *)(n)->p)->data)
static struct nat **files;  // open for writing
static int nfiles;

static struct nat *stream_new(int kind, const char *type) {
    struct nat *n = nat_new(R_STREAM);
    struct buf *b = gc_new(K_BUF, sizeof *b + sizeof(struct stream));
    b->h.ek = B_DATA, n->p = b, n->ty = TY0(type);
    struct stream *s = ST(n);
    *s = (struct stream){
        .kind = kind, .fd = -1, .prec = 6, .fill = ' ', .in = kind == ST_IN || kind == ST_STR, .out = kind != ST_IN
    };
    n->a = vS(str_room(kind == ST_STR ? 64 : 0));
    return n;
}

val stream_std(int which) {
    static struct nat **t;
    static const char *const types[] = { "ostream", "ostream", "istream" };
    if (!t) t = mem(3 * sizeof *t);
    if (!t[which]) t[which] = stream_new(which, types[which]);
    return vobj(T_NAT, t[which]);
}

static void set_state(struct nat *n, int bits) {
    struct stream *s = ST(n);
    s->state |= (u8)bits;
    if (s->state & s->exc) throw_new("ios_failure", "basic_ios::clear: iostream error");
}

bool stream_ok(struct nat *n) { return !(ST(n)->state & (S_FAIL | S_BAD)); }

static void file_flush(struct nat *n) {
    struct stream *s = ST(n);
    struct str *b = n->a.s;
    for (u32 i = 0; s->fd >= 0 && s->out && i < b->len && !s->in;) {
        ssize_t k = write(s->fd, b->s + i, b->len - i);
        if (k <= 0) {
            s->state |= S_BAD;
            break;
        }
        i += (u32)k;
    }
    if (!s->in) b->len = 0, b->s[0] = 0;
}

void streams_flush(void) {
    for (int i = 0; i < nfiles; i++)
        if (ST(files[i])->fd >= 0) file_flush(files[i]);
}

void stream_close(struct nat *n) {
    struct stream *s = ST(n);
    if (s->fd < 0) return;
    file_flush(n);
    close(s->fd);
    s->fd = -1, n->c = NILV;
    for (int i = 0; i < nfiles; i++)
        if (files[i] == n) files[i] = files[--nfiles];
}

void stream_text(struct nat *n, const char *t, int len) {
    struct stream *s = ST(n);
    struct str *b = n->a.s;
    if (len <= 0 || quiet) return;
    switch (s->kind) {
    case ST_OUT: out(t, len); return;
    case ST_ERR: err_out(t, len); return;
    case ST_IN: set_state(n, S_BAD); return;
    case ST_FILE:
        if (s->fd < 0) {
            set_state(n, S_BAD);
            return;
        }
        if (s->in && s->out) {  // both: straight into the file
            lseek(s->fd, s->app ? 0 : s->base + s->at, s->app ? SEEK_END : SEEK_SET);
            if (write(s->fd, t, (size_t)len) != len) set_state(n, S_BAD);
            s->base = lseek(s->fd, 0, SEEK_CUR), s->at = 0, b->len = 0;
            return;
        }
        str_add(b, t, len);
        if (b->len > 1 << 15 || (s->fl & F_UNIT)) file_flush(n);
        return;
    }
    if (s->app) s->wat = b->len;
    if (s->wat < b->len) {  // over what is there
        int k = MIN(len, (int)(b->len - s->wat));
        memcpy(b->s + s->wat, t, (size_t)k);
        s->wat += (u32)k, t += k, len -= k, b->ascii = 2;
    }
    if (len > 0) str_add(b, t, len), s->wat = b->len;
    if (s->state & S_EOF) s->state &= (u8)~S_EOF;
}

static void padded(struct nat *n, const char *t, int len) {
    struct stream *s = ST(n);
    int pad = s->width - len;
    s->width = 0;
    if (pad <= 0) {
        stream_text(n, t, len);
        return;
    }
    char b[256];
    memset(b, s->fill, sizeof b);
    if (s->fl & F_LEFT) stream_text(n, t, len);
    for (int k; pad > 0; pad -= k) stream_text(n, b, k = MIN(pad, (int)sizeof b));
    if (!(s->fl & F_LEFT)) stream_text(n, t, len);
}

// lead: sign and prefix, padding can come behind them
static void number_out(struct nat *n, const char *t, int len, int lead) {
    struct stream *s = ST(n);
    int pad = s->width - len;
    if (pad > 0 && (s->fl & F_INTERNAL)) {
        s->width = 0;
        stream_text(n, t, lead);
        while (pad-- > 0) stream_text(n, &s->fill, 1);
        stream_text(n, t + lead, len - lead);
    } else padded(n, t, len);
}

void double_text(struct str *o, double d, int prec, int style, bool upper, bool point) {
    char f[16], b[500];
    if (style == 'a') snprintf(f, sizeof f, "%%%s%c", point ? "#" : "", upper ? 'A' : 'a');
    else
        snprintf(f, sizeof f, "%%%s.%d%c", point ? "#" : "", prec,
            upper       ? style == 'f'   ? 'F'
                          : style == 'e' ? 'E'
                                         : 'G'
                : style ? style
                        : 'g');
    int k = snprintf(b, sizeof b, f, d);
    if (k < (int)sizeof b) {
        str_add(o, b, k);
        return;
    }
    char *p = malloc((size_t)k + 1);
    snprintf(p, (size_t)k + 1, f, d);
    str_add(o, p, k);
    free(p);
}

static void run_manip(struct nat *st, struct nat *m) {
    struct stream *s = ST(st);
    u32 *f = &s->fl;
    switch (m->i) {
    case N_endl:
        stream_text(st, "\n", 1);
        if (s->kind == ST_FILE) file_flush(st);
        break;
    case N_flush:
        if (s->kind == ST_FILE) file_flush(st);
        else if (s->kind == ST_OUT) out_flush();
        break;
    case N_ends: stream_text(st, "", 1); break;
    case N_ws:
        while (stream_peek(st) >= 0 && isspace(stream_peek(st))) stream_getc(st);
        break;
    case N_hex: *f = (*f & ~3u) | F_HEX; break;
    case N_oct: *f = (*f & ~3u) | F_OCT; break;
    case N_dec: *f &= ~3u; break;
    case N_left: *f = (*f & ~28u) | F_LEFT; break;
    case N_right: *f = (*f & ~28u) | F_RIGHT; break;
    case N_internal: *f = (*f & ~28u) | F_INTERNAL; break;
    case N_fixed: *f = (*f & ~96u) | F_FIXED; break;
    case N_scientific: *f = (*f & ~96u) | F_SCI; break;
    case N_hexfloat: *f |= F_FIXED | F_SCI; break;
    case N_defaultfloat: *f &= ~96u; break;
    case N_boolalpha: *f |= F_BOOL; break;
    case N_noboolalpha: *f &= ~(u32)F_BOOL; break;
    case N_showbase: *f |= F_BASE; break;
    case N_noshowbase: *f &= ~(u32)F_BASE; break;
    case N_showpos: *f |= F_PLUS; break;
    case N_noshowpos: *f &= ~(u32)F_PLUS; break;
    case N_showpoint: *f |= F_POINT; break;
    case N_noshowpoint: *f &= ~(u32)F_POINT; break;
    case N_uppercase: *f |= F_UPPER; break;
    case N_nouppercase: *f &= ~(u32)F_UPPER; break;
    case N_skipws: *f &= ~(u32)F_NOSKIP; break;
    case N_noskipws: *f |= F_NOSKIP; break;
    case N_unitbuf: *f |= F_UNIT; break;
    case N_nounitbuf: *f &= ~(u32)F_UNIT; break;
    case N_setw: s->width = (int)m->j; break;
    case N_setprecision: s->prec = (int)m->j; break;
    case N_setfill: s->fill = (char)m->j; break;
    case N_setbase: *f = (*f & ~3u) | (m->j == 16 ? F_HEX : m->j == 8 ? F_OCT : 0); break;
    case N_setiosflags: *f |= (u32)m->j; break;
    case N_resetiosflags: *f &= ~(u32)m->j; break;
    case N_quoted: {
        struct str *t = to_str(m->a), *o = str_room((int)t->len + 8);
        char q = m->b.t == T_CHAR ? (char)m->b.i : '"', e = m->c.t == T_CHAR ? (char)m->c.i : '\\';
        str_add(o, &q, 1);
        for (u32 i = 0; i < t->len; i++) {
            if (t->s[i] == q || t->s[i] == e) str_add(o, &e, 1);
            str_add(o, t->s + i, 1);
        }
        str_add(o, &q, 1);
        padded(st, o->s, (int)o->len);
        break;
    }
    case N_put_time: {
        extern void tm_text(struct str * o, val tm, const char *f);
        struct str *o = str_room(60);
        tm_text(o, m->a, to_str(m->b)->s);
        padded(st, o->s, (int)o->len);
        break;
    }
    }
}

bool stream_put(struct nat *st, val v) {
    struct stream *s = ST(st);
    v = follow(v);
    if (v.t == T_NAT && v.na->type == R_MANIP) {
        run_manip(st, v.na);
        return true;
    }
    if (s->state & (S_FAIL | S_BAD)) return true;
    char b[100], c;
    int len = 0, lead = 0;
    struct str *o;
    switch (v.t) {
    case T_STR: padded(st, v.s->s, (int)v.s->len); return true;
    case T_CHAR:
    case T_I8:
    case T_U8:
        c = (char)v.i;
        padded(st, &c, 1);
        return true;
    case T_BOOL:
        if (s->fl & F_BOOL) padded(st, v.i ? "true" : "false", v.i ? 4 : 5);
        else padded(st, v.i ? "1" : "0", 1);
        return true;
    case T_I16:
    case T_I32:
    case T_I64:
    case T_U16:
    case T_U32:
    case T_U64: {
        if (v.x && CC(classes[v.x - 1])->scoped) return false;
        u64 u = v.u;
        bool dec = !(s->fl & 3), neg = v.t <= T_I64 && v.i < 0 && dec;
        if (dec) {
            if (LIKELY(!s->width && !(s->fl & F_PLUS))) {
                char *p = b + sizeof b, *e = p;
                u = neg ? 0 - u : u;
                do *--p = (char)('0' + u % 10);
                while (u /= 10);
                if (neg) *--p = '-';
                stream_text(st, p, (int)(e - p));
                return true;
            }
            len = snprintf(b, sizeof b, "%s%llu",
                neg ? "-"
                    : (s->fl & F_PLUS) && v.t <= T_I64 ? "+"
                                                       : "",
                (unsigned long long)(neg ? 0 - u : u));
            lead = !isdigit((u8)b[0]);
        } else {
            if (tag_size[v.t] == 2) u = (u16)u;
            else if (tag_size[v.t] == 4) u = (u32)u;
            bool base = (s->fl & F_BASE) && u;
            len = snprintf(b, sizeof b,
                s->fl & F_OCT         ? "%s%llo"
                    : s->fl & F_UPPER ? "%s%llX"
                                      : "%s%llx",
                !base                 ? ""
                    : s->fl & F_OCT   ? "0"
                    : s->fl & F_UPPER ? "0X"
                                      : "0x",
                (unsigned long long)u);
            lead = base && !(s->fl & F_OCT) ? 2 : 0;
        }
        number_out(st, b, len, lead);
        return true;
    }
    case T_F32:
    case T_F64: {
        int style = (s->fl & 96) == 96 ? 'a' : s->fl & F_FIXED ? 'f' : s->fl & F_SCI ? 'e' : 0;
        o = str_room(40);
        if ((s->fl & F_PLUS) && !signbit(v.d)) str_ch(o, '+');
        double_text(o, v.d, s->prec, style, s->fl & F_UPPER, s->fl & F_POINT);
        number_out(st, o->s, (int)o->len, !isdigit((u8)o->s[0]) && (o->s[0] == '-' || o->s[0] == '+'));
        return true;
    }
    case T_ARR:
        if (v.a->h.flag == A_BITS) {
            o = str_room((int)v.a->n + 1);
            for (u32 i = v.a->n; i-- > 0;) str_ch(o, aget(v.a, i).i ? '1' : '0');
            padded(st, o->s, (int)o->len);
            return true;
        }
        if (v.a->h.flag != A_ARRAY || (v.a->ty && v.a->ty->k != TY_ARR)) return false;
        if (v.a->h.ek == T_CHAR) {
            o = to_str(v);
            padded(st, o->s, (int)o->len);
            return true;
        }
        v = (val){ .t = T_PTR, .k = AT_ELEM, .o = v.o };
        // fall through
    case T_PTR:
        if (is_cstr(v)) {
            o = to_str(v);
            padded(st, o->s, (int)o->len);
            return true;
        }
        if (v.o && (v.k == AT_ENT || (v.k == AT_OBJ && v.o->kind == K_ENT))) return false;
        if (!v.o) len = snprintf(b, sizeof b, v.k == AT_SLOT ? "0" : "0");
        else
            len = snprintf(b, sizeof b, "%p",
                v.k == AT_SLOT ? (void *)v.p
                    : v.k == AT_ELEM && v.o->kind == K_ARR && v.a->b
                    ? (void *)((char *)adata(v.a) + (size_t)v.n * (v.a->h.ek ? tag_size[v.a->h.ek] : 16))
                    : (void *)v.o);
        padded(st, b, len);
        return true;
    case T_FUN: padded(st, s->fl & F_BOOL ? "true" : "1", s->fl & F_BOOL ? 4 : 1); return true;
    case T_NAT:
        switch (v.na->type) {
        case R_STREAM: {  // the rest of another stream (rdbuf)
            bool any = false;
            for (int k; (k = stream_getc(v.na)) >= 0;) c = (char)k, stream_text(st, &c, 1), any = true;
            if (!any) set_state(st, S_FAIL);
            return true;
        }
        case R_DUR:
        case R_PATH:
        case R_TIME:
        case R_SUB:
        case R_NONE:
        case R_MATCH:
        case R_SLICE:
        case R_THREAD:
            o = str_room(40);
            if (v.na->type == R_NONE && !v.na->ty) return false;
            if (v.na->type == R_NONE && !is_a(v.na->ty, N_error_code) && strcmp(v.na->ty->name->s, "thread::id"))
                return false;
            more_text(o, v);
            if (v.na->type == R_PATH) {  // in quotes
                struct str *q = str_room((int)o->len + 4);
                str_add(q, "\"", 1);
                for (u32 i = 0; i < o->len; i++) str_fmt(q, o->s[i] == '"' || o->s[i] == '\\' ? "\\%c" : "%c", o->s[i]);
                str_add(q, "\"", 1), o = q;
            }
            padded(st, o->s, (int)o->len);
            return true;
        case R_ATOMIC: return stream_put(st, v.na->a);
        case R_SHARED:
        case R_UNIQUE: return stream_put(st, v.na->a.t == T_NIL ? (val){ .t = T_PTR, .k = AT_SLOT } : v.na->a);
        case R_HASHER: return stream_put(st, v.na->a);
        }
        return false;
    }
    return false;
}

static bool fill_buffer(struct nat *n)  // the next part of a file

{
    struct stream *s = ST(n);
    struct str *b = n->a.s;
    if (s->fd < 0) return false;
    char t[1 << 14];
    if (s->out) lseek(s->fd, s->base + b->len, SEEK_SET);
    ssize_t k = read(s->fd, t, sizeof t);
    if (k <= 0) return false;
    s->base += b->len, s->at = 0, b->len = 0;
    str_add(b, t, (int)k);
    return true;
}

int stream_peek(struct nat *n) {
    struct stream *s = ST(n);
    if (s->kind == ST_IN) return quiet ? -1 : peek_char();
    if (s->kind < ST_IN || !s->in) return -1;
    if (s->at < n->a.s->len || (s->kind == ST_FILE && fill_buffer(n))) return (u8)n->a.s->s[s->at];
    return -1;
}

static void stream_unget(struct nat *n) {
    struct stream *s = ST(n);
    s->state &= (u8)~S_EOF;
    if (s->kind == ST_IN) unread_char();
    else if (s->at) s->at--;
}

int stream_getc(struct nat *n) {
    struct stream *s = ST(n);
    if (s->kind == ST_IN) return quiet ? -1 : read_char();
    int c = stream_peek(n);
    if (c >= 0) s->at++;
    return c;
}

static bool skip_space(struct nat *n)  // false: the stream is at its end

{
    int c;
    if (!(ST(n)->fl & F_NOSKIP))
        while ((c = stream_peek(n)) >= 0 && isspace(c)) stream_getc(n);
    if (stream_peek(n) >= 0) return true;
    set_state(n, S_EOF | S_FAIL);
    return false;
}

bool stream_line(struct nat *n, struct str *o, int delim) {
    int c, k = 0;
    if (ST(n)->state) {
        set_state(n, S_FAIL);
        return false;
    }
    while ((c = stream_getc(n)) >= 0) {
        k++;
        if (c == delim) return true;
        char b = (char)c;
        str_add(o, &b, 1);
    }
    set_state(n, k ? S_EOF : S_EOF | S_FAIL);
    return k > 0;
}

static val read_number(struct nat *n, int tag) {
    char b[400];
    int k = 0, c, base = ST(n)->fl & F_HEX ? 16 : ST(n)->fl & F_OCT ? 8 : 10;
    bool flt = tag >= T_F32, dot = false, exp = false, digit = false;
    while ((c = stream_peek(n)) >= 0 && k < 390) {
        if (c == '+' || c == '-') {
            if (k && !(exp && (b[k - 1] == 'e' || b[k - 1] == 'E'))) break;
        } else if (base == 16 ? isxdigit(c) : isdigit(c)) digit = true;
        else if (base == 16 && (c == 'x' || c == 'X') && k && b[k - 1] == '0') {
        } else if (flt && c == '.' && !dot && !exp) dot = true;
        else if (flt && (c == 'e' || c == 'E') && digit && !exp) exp = true;
        else break;
        b[k++] = (char)c;
        stream_getc(n);
    }
    b[k] = 0;
    if (stream_peek(n) < 0) set_state(n, S_EOF);
    if (!digit) {
        set_state(n, S_FAIL);
        return flt ? (val){ .t = (u8)tag } : mk(tag, 0);
    }
    if (flt) return cast_num(vdbl(strtod(b, NULL)), tag);
    errno = 0;
    if (tag == T_U64) {
        u64 u = strtoull(b, NULL, base);
        if (errno) set_state(n, S_FAIL);
        return mk(tag, (i64)u);
    }
    i64 i = strtoll(b, NULL, base);
    val v = mk(tag, i), lo = limits(prim(tag), N_min), hi = limits(prim(tag), N_max);
    if (errno || i < lo.i || (i > hi.i)) v = i < 0 && lo.i ? lo : hi, set_state(n, S_FAIL);
    return v;
}

bool stream_get(struct nat *n, val to) {
    struct stream *s = ST(n);
    val old = follow(to);
    if (old.t == T_NAT && old.na->type == R_MANIP) {
        if (old.na->i == N_quoted) {  // in >> quoted(s)
            struct str *o = old.na->a.t == T_REF ? follow(old.na->a).s : to_str(old.na->a);
            if (!skip_space(n)) return true;
            if (stream_peek(n) != '"') return stream_get(n, old.na->a);
            stream_getc(n), o->len = 0;
            for (int c; (c = stream_getc(n)) >= 0 && c != '"';) {
                if (c == '\\') c = stream_getc(n);
                char b = (char)c;
                str_add(o, &b, 1);
            }
            return true;
        }
        if (old.na->i == N_get_time) {
            extern bool tm_read(struct nat * st, val tm, const char *f);
            if (!tm_read(n, old.na->a, to_str(old.na->b)->s)) set_state(n, S_FAIL);
            return true;
        }
        run_manip(n, old.na);
        return true;
    }
    if (sampling) return true;
    if (s->state) {
        set_state(n, S_FAIL);
        return true;
    }
    if (to.t != T_REF && old.t < T_STR) return false;
    int c, max = s->width;
    switch (old.t) {
    case T_CHAR:
    case T_I8:
    case T_U8:
        if (skip_space(n)) store(to, mk(old.t, stream_getc(n)));
        return true;
    case T_STR: {
        struct str *o = old.s;
        if (!skip_space(n)) return true;
        o->len = 0, o->s[0] = 0, str_changed(o), s->width = 0;
        for (int k = 0; (c = stream_peek(n)) >= 0 && !isspace(c) && (!max || k < max); k++) {
            char b = (char)stream_getc(n);
            str_add(o, &b, 1);
        }
        if (c < 0) set_state(n, S_EOF);
        return true;
    }
    case T_ARR:
        if (old.a->h.ek != T_CHAR) return false;
        if (!skip_space(n)) return true;
        {
            char *d = adata(old.a);
            u32 k = 0, room = max ? MIN((u32)max, old.a->n) : old.a->n;
            s->width = 0;
            while (k + 1 < room && (c = stream_peek(n)) >= 0 && !isspace(c)) d[k++] = (char)stream_getc(n);
            d[k] = 0;
            if (stream_peek(n) < 0) set_state(n, S_EOF);
        }
        return true;
    case T_BOOL:
        if (!skip_space(n)) return true;
        if (s->fl & F_BOOL) {
            char w[8];
            int k = 0;
            while (k < 6 && (c = stream_peek(n)) >= 0 && isalpha(c)) w[k++] = (char)stream_getc(n);
            w[k] = 0;
            if (!strcmp(w, "true") || !strcmp(w, "false")) store(to, vbool(w[0] == 't'));
            else store(to, vbool(false)), set_state(n, S_FAIL);
            return true;
        }
        {
            val v = read_number(n, T_I64);
            store(to, vbool(v.i != 0));
            if (v.i != 0 && v.i != 1) set_state(n, S_FAIL);
        }
        return true;
    case T_NAT:
        if (old.na->type != R_PATH) return false;
        {
            val t = vstrn("", 0);
            stream_get(n, ref_obj(t));
            old.na->a = t;
        }
        return true;
    }
    if (old.t < T_I16 || old.t > T_F64) return false;
    if (old.x && old.t == T_I32) return false;
    if (skip_space(n)) store(to, read_number(n, old.t));
    return true;
}

static void open_file(struct nat *n, const char *path, int mode)  // mode: ios::…

{
    struct stream *s = ST(n);
    streams_flush();
    stream_close(n);
    bool in = mode & 8, wr = mode & 16, app = mode & 1;
    int fl = in && (wr || app) ? O_RDWR : wr || app ? O_WRONLY : O_RDONLY;
    if (app) fl |= O_CREAT | O_APPEND;
    else if (wr && (!in || (mode & 32))) fl |= O_CREAT | O_TRUNC;
    if (mode & 64) fl |= O_EXCL;
    s->kind = ST_FILE, s->in = in, s->out = wr || app, s->app = app, s->at = 0, s->base = 0, s->state = 0,
    n->a = vS(str_room(64));
    if ((s->fd = open(path, fl | O_CLOEXEC, 0666)) < 0) {
        set_state(n, S_FAIL);
        return;
    }
    n->c = vint(s->fd);
    if (mode & 2) s->base = lseek(s->fd, 0, SEEK_END);
    if (s->out && !s->in) {
        if (!files) files = mem(256 * sizeof *files);
        if (nfiles < 256) files[nfiles++] = n;
    }
}

val stream_make(struct type *t, val *a, int n) {
    int id = t->name->id;
    if (id == N_stringstream || id == N_istringstream || id == N_ostringstream) {
        struct nat *r = stream_new(ST_STR, t->name->s);
        struct stream *s = ST(r);
        s->in = id != N_ostringstream, s->out = id != N_istringstream;
        int mode = 0;
        for (int i = 0; i < n; i++)
            if (IS_NUM(follow(a[i]))) mode = (int)to_i(a[i]);
        if (n && !IS_NUM(follow(a[0]))) {
            struct str *x = view_of(a[0]);
            str_add(r->a.s, x->s, (int)x->len);
        }
        s->app = (mode & 1) != 0;
        if (mode & 2) s->wat = r->a.s->len;
        return vobj(T_NAT, r);
    }
    if (id == N_ifstream || id == N_ofstream || id == N_fstream) {
        struct nat *r = stream_new(ST_FILE, t->name->s);
        struct stream *s = ST(r);
        s->in = id != N_ofstream, s->out = id != N_ifstream;
        if (n)
            open_file(r, view_of(a[0])->s,
                (n > 1 ? (int)to_i(a[1])
                        : id == N_fstream ? 24
                                          : 0) |
                    (id == N_ifstream          ? 8
                            : id == N_ofstream ? 16
                                               : 0));
        return vobj(T_NAT, r);
    }
    if (n) return cpp_take(a[0]);  // ostream out(cout.rdbuf())
    return stream_std(0);
}

val stream_method(val at, struct sym *sy, val *a, int n, struct node *site) {
    struct nat *st = follow(at).na;
    struct stream *s = ST(st);
    val x = n ? follow(a[0]) : NILV;
    int c;
    (void)site;
    if (at.t != T_REF) at = ref_obj(at);
    switch (sy->id) {
    case N_width:
        c = s->width;
        if (n) s->width = (int)to_i(x);
        return vlong(c);
    case N_precision:
        c = s->prec;
        if (n) s->prec = (int)to_i(x);
        return vlong(c);
    case N_fill:
        c = s->fill;
        if (n) s->fill = (char)to_i(x);
        return mk(T_CHAR, (char)c);
    case N_flags: {
        u32 f = s->fl;
        if (n) s->fl = (u32)to_i(x);
        return vint((int)f);
    }
    case N_setf: {
        u32 f = s->fl, w = (u32)to_i(x);
        if (n > 1) s->fl &= ~(u32)to_i(a[1]);
        s->fl |= w;
        return vint((int)f);
    }
    case N_unsetf: s->fl &= ~(u32)to_i(x); return NILV;
    case N_good: return vbool(!s->state);
    case N_eof: return vbool(s->state & S_EOF);
    case N_fail: return vbool(s->state & (S_FAIL | S_BAD));
    case N_bad: return vbool(s->state & S_BAD);
    case N_rdstate: return vint(s->state);
    case N_clear:
        s->state = 0;
        if (n) set_state(st, (int)to_i(x));
        return NILV;
    case N_setstate: set_state(st, (int)to_i(x)); return NILV;
    case N_exceptions:
        if (n) s->exc = (u8)to_i(x), set_state(st, 0);
        return vint(s->exc);
    case N_get:
        if (!n) {
            c = s->state ? -1 : stream_getc(st);
            s->got = c >= 0;
            if (c < 0) set_state(st, S_EOF | S_FAIL);
            return vint(c);
        }
        if (n == 1) {
            c = s->state ? -1 : stream_getc(st);
            s->got = c >= 0;
            if (c < 0) set_state(st, S_EOF | S_FAIL);
            else store(a[0], mk(T_CHAR, (char)c));
            return at;
        }
        // fall through
    case N_getline: {
        struct str *o = str_room(80);
        int delim = n > 2 ? (int)to_i(a[2]) : '\n';
        i64 room = to_i(a[1]);
        while ((i64)o->len + 1 < room && (c = stream_peek(st)) >= 0 && c != delim) {
            char b = (char)stream_getc(st);
            str_add(o, &b, 1);
        }
        s->got = o->len;
        c = stream_peek(st);
        if (c < 0) set_state(st, o->len ? S_EOF : S_EOF | S_FAIL);
        else if (sy->id == N_getline && c == delim) stream_getc(st), s->got++;
        else if (sy->id == N_getline) set_state(st, S_FAIL);
        val p = x.t == T_ARR ? (val){ .t = T_PTR, .k = AT_ELEM, .o = x.o } : x;
        for (u32 i = 0; i <= o->len; i++) aset(p.a, p.n + i, mk(T_CHAR, i < o->len ? o->s[i] : 0));
        return at;
    }
    case N_peek:
        c = s->state ? -1 : stream_peek(st);
        if (c < 0) set_state(st, S_EOF);
        return vint(c);
    case N_putback:
    case N_unget: stream_unget(st); return at;
    case N_ignore: {
        i64 k = n ? to_i(x) : 1, done = 0;
        int delim = n > 1 ? (int)to_i(a[1]) : -2;
        while (done < k) {
            if ((c = stream_getc(st)) < 0) {
                set_state(st, S_EOF);
                break;
            }
            done++;
            if (c == delim) break;
        }
        s->got = done;
        return at;
    }
    case N_read:
    case N_readsome: {
        i64 k = to_i(a[1]), i = 0;
        val p = x.t == T_ARR ? (val){ .t = T_PTR, .k = AT_ELEM, .o = x.o } : x;
        struct str *t = str_room((int)MAX(k, 1));
        for (; i < k && (c = stream_getc(st)) >= 0; i++) t->s[i] = (char)c;
        put_bytes(p, (u8 *)t->s, i);
        s->got = i;
        if (i < k) set_state(st, S_EOF | S_FAIL);
        return sy->id == N_read ? at : vlong(i);
    }
    case N_gcount: return vlong(s->got);
    case N_put: {
        char b = (char)to_i(x);
        stream_text(st, &b, 1);
        return at;
    }
    case N_write: {
        struct str *t = bytes_of(x, to_i(a[1]));
        stream_text(st, t->s, (int)t->len);
        return at;
    }
    case N_flush:
        if (s->kind == ST_FILE) file_flush(st);
        else if (s->kind == ST_OUT) out_flush();
        return at;
    case N_str:
    case N_view:
        if (n) {
            struct str *t = view_of(x);
            st->a = vstrn(t->s, (int)t->len);
            s->at = s->wat = 0;
            return NILV;
        }
        return vstrn(st->a.s->s, (int)st->a.s->len);
    case N_tellg: return vlong(s->state & (S_FAIL | S_BAD) ? -1 : s->base + s->at);
    case N_tellp:
        if (s->kind == ST_FILE) return vlong(s->in ? s->base + s->at : lseek(s->fd, 0, SEEK_CUR) + st->a.s->len);
        return vlong(s->wat);
    case N_seekg:
    case N_seekp: {
        i64 to = to_i(x);
        int from = n > 1 ? (int)to_i(a[1]) : 0;
        s->state &= (u8)~S_EOF;
        if (s->kind == ST_FILE) {
            if (!s->in) file_flush(st);
            i64 now = s->base + s->at;
            s->base = lseek(s->fd, from == 1 ? now + to : to, from == 2 ? SEEK_END : SEEK_SET), s->at = 0,
            st->a.s->len = 0;
        } else if (sy->id == N_seekg) s->at = (u32)(from == 1 ? s->at + to : from == 2 ? st->a.s->len + to : to);
        else s->wat = (u32)(from == 1 ? s->wat + to : from == 2 ? st->a.s->len + to : to);
        return at;
    }
    case N_open: {
        int id = st->ty->name->id;
        open_file(st, view_of(x)->s,
            (n > 1 ? (int)to_i(a[1])
                    : id == N_fstream ? 24
                                      : 0) |
                (id == N_ifstream          ? 8
                        : id == N_ofstream ? 16
                                           : 0));
        return NILV;
    }
    case N_close:
        if (s->fd < 0) set_state(st, S_FAIL);
        stream_close(st);
        return NILV;
    case N_is_open: return vbool(s->fd >= 0);
    case N_rdbuf: return n ? NILV : at;
    case N_tie:
    case N_sync_with_stdio:
    case N_imbue:
    case N_getloc: return NILV;
    case N_sync: return vint(0);
    case N_copyfmt: s->fl = ST(x.na)->fl, s->prec = ST(x.na)->prec, s->fill = ST(x.na)->fill; return at;
    case N_swap: {
        struct nat h = *st;
        st->a = x.na->a, st->p = x.na->p, st->c = x.na->c, x.na->a = h.a, x.na->p = h.p, x.na->c = h.c;
        return NILV;
    }
    }
    return NOVAL;
}

// ---- memory as bytes ----------------------------------------------------------------------------
static val unrolled(val p)  // a pointer into an array of arrays as one into the block of all its elements

{
    p = follow(p);
    if (p.t == T_ARR) p = (val){ .t = T_PTR, .k = AT_ELEM, .o = p.o };
    if (p.t != T_PTR || p.k != AT_ELEM || !p.o || p.o->kind != K_ARR) return p;
    while (!p.a->h.ek && p.n < p.a->n && a_row(RAW(p.a)[p.n]))
        p = (val){ .t = T_PTR, .k = AT_ELEM, .o = RAW(p.a)[p.n].o };
    struct arr w;
    val x = p;
    if (p.a->h.flag == A_ARRAY && p.a->b && p.a->cap > p.a->off + p.a->n && beside(&x, &w)) {
        struct arr *all = aslice(p.a, 0, 0);
        all->off = 0, all->n = all->cap = w.n;
        x.o = &all->h, p = x;
    }
    return p;
}

static i64 value_size(val v) {
    int al;
    return v.t == T_NIL ? 1 : v.t <= T_FLT ? tag_size[v.t] : type_size(cpp_type_of(v), &al);
}

static i64 elem_size(struct arr *a) {
    int al;
    return MAX(a->h.ek         ? tag_size[a->h.ek]
            : cpp_elem_type(a) ? type_size(cpp_elem_type(a), &al)
            : a->n             ? value_size(follow(RAW(a)[0]))
                               : 1,
        1);
}

static void to_bytes(val v, u8 *b, i64 n)  // the bytes of a value as they lie in memory; b is empty

{
    if (v.t == T_REF) v = follow(v);
    if (n <= 0) return;
    switch (v.t) {
    case T_ARR: {
        i64 w = elem_size(v.a);
        if (v.a->h.ek) memcpy(b, adata(v.a), (size_t)MIN(n, v.a->n * w));
        else
            for (u32 i = 0; i < v.a->n && i * w < n; i++) to_bytes(RAW(v.a)[i], b + i * w, MIN(w, n - i * w));
        return;
    }
    case T_OBJ: {
        struct cls *c = v.in->c;
        i64 at[c->nf + 1];
        int al;
        memset(at, 0, sizeof at);
        cpp_layout(c, v.in->te, at, &al);
        for (int i = 0; i < c->nf; i++) {
            int bits = c->f[i].bits;
            i64 k = at[i] / 8;
            if (bits == NEW_UNIT || k >= n) continue;
            if (!bits) to_bytes(v.in->f[i], b + k, n - k);
            else
                for (i64 j = 0; j < bits && (at[i] + j) / 8 < n; j++)
                    b[(at[i] + j) / 8] |= (u8)((v.in->f[i].u >> j & 1) << (at[i] + j) % 8);
        }
        return;
    }
    case T_F32: {
        float f = (float)v.d;
        memcpy(b, &f, (size_t)MIN(n, 4));
        return;
    }
    case T_PTR: {
        u64 x = v.o ? v.u + (v.k == AT_ELEM ? v.n : 0) : 0;
        memcpy(b, &x, (size_t)MIN(n, 8));
        return;
    }
    }
    if (v.t <= T_FLT) memcpy(b, &v.i, (size_t)MIN(n, tag_size[v.t]));
}

static void from_bytes(val *v, const u8 *b, i64 n) {
    if (n <= 0) return;
    switch (v->t) {
    case T_ARR: {
        i64 w = elem_size(v->a);
        if (v->a->h.ek) memcpy(adata(v->a), b, (size_t)MIN(n, v->a->n * w));
        else
            for (u32 i = 0; i < v->a->n && i * w < n; i++) from_bytes(&RAW(v->a)[i], b + i * w, MIN(w, n - i * w));
        return;
    }
    case T_OBJ: {
        struct cls *c = v->in->c;
        i64 at[c->nf + 1];
        int al;
        memset(at, 0, sizeof at);
        cpp_layout(c, v->in->te, at, &al);
        for (int i = 0; i < c->nf; i++) {
            int bits = c->f[i].bits;
            i64 k = at[i] / 8;
            if (bits == NEW_UNIT || k >= n) continue;
            if (!bits) {
                from_bytes(&v->in->f[i], b + k, n - k);
                continue;
            }
            val *f = &v->in->f[i];
            for (i64 j = 0; j < bits && (at[i] + j) / 8 < n; j++)
                f->u = (f->u & ~(1ull << j)) | (u64)(b[(at[i] + j) / 8] >> (at[i] + j) % 8 & 1) << j;
            *f = cut_bits(*f, bits);
        }
        return;
    }
    case T_PTR:
        for (i64 i = 0; i < MIN(n, 8); i++)
            if (b[i]) return;
        *v = (val){ .t = T_PTR, .k = AT_SLOT, .x = v->x };
        return;
    case T_F32: {
        float f = (float)v->d;
        memcpy(&f, b, (size_t)MIN(n, 4));
        v->d = f;
        return;
    }
    case T_F64:
    case T_FLT: memcpy(&v->d, b, (size_t)MIN(n, 8)); return;
    }
    if (v->t == T_NIL || v->t > T_FLT) return;
    u16 x = v->x;
    i64 i = v->i;
    memcpy(&i, b, (size_t)MIN(n, tag_size[v->t]));
    *v = cast_num(vlong(i), v->t), v->x = x;
}

void put_bytes(val p, const u8 *b, i64 n)  // n bytes to where p points to

{
    p = unrolled(p);
    if (p.t != T_PTR || !p.o || n <= 0) return;
    if (p.k == AT_ELEM) {
        i64 w = p.o->kind == K_STR ? 1 : elem_size(p.a),
            room = ((i64)(p.o->kind == K_STR ? p.s->len : p.a->n) - (i32)p.n) * w;
        if (n > room || (i32)p.n < 0)
            misuse("%lld bytes do not fit into an array with room for %lld", (long long)n, (long long)MAX(room, 0));
        if (p.o->kind == K_STR) memcpy(p.s->s + p.n, b, (size_t)n), str_changed(p.s);
        else if (p.a->h.ek) memcpy((u8 *)adata(p.a) + p.n * w, b, (size_t)n);
        else
            for (i64 i = 0; i * w < n; i++) from_bytes(&RAW(p.a)[p.n + i], b + i * w, MIN(w, n - i * w));
        return;
    }
    if (p.k == AT_SLOT) from_bytes(p.p, b, n);
    else if (p.k == AT_OBJ) {
        val o = load(p);
        from_bytes(&o, b, n);
    }
}

struct str *bytes_of(val p, i64 n)  // n bytes behind a pointer

{
    p = unrolled(p);
    struct str *o = str_room((int)MAX(n, 1));
    if (p.t != T_PTR || !p.o || n <= 0) return o;
    if (p.k == AT_ELEM && p.o->kind == K_STR) {
        str_add(o, p.s->s + p.n, (int)MIN(n, (i64)p.s->len + 1 - p.n));
        return o;
    }
    val v = p.k == AT_ELEM ? NILV : load(p);
    i64 w = p.k == AT_ELEM ? elem_size(p.a) : value_size(v);
    n = MIN(n, p.k == AT_ELEM ? MAX((i64)p.a->n - p.n, 0) * w : w);
    if (n <= 0) return o;
    memset(o->s, 0, (size_t)n + 1), o->len = (u32)n;
    if (p.k != AT_ELEM) to_bytes(v, (u8 *)o->s, n);
    else if (p.a->h.ek) memcpy(o->s, (u8 *)adata(p.a) + p.n * w, (size_t)n);
    else
        for (i64 i = 0; i * w < n; i++) to_bytes(RAW(p.a)[p.n + i], (u8 *)o->s + i * w, MIN(w, n - i * w));
    return o;
}

static bool copy_values(val p, val q, i64 n)  // memcpy of objects and pointers

{
    p = unrolled(p), q = unrolled(q);
    if (p.t != T_PTR || q.t != T_PTR || !p.o || !q.o || (p.k == AT_ELEM && (p.o->kind != K_ARR || p.a->h.ek)) ||
        (q.k == AT_ELEM && (q.o->kind != K_ARR || q.a->h.ek || q.n >= q.a->n)))
        return false;
    val x = load(q);
    i64 w = value_size(x), k = n / MAX(w, 1);
    if (x.t < T_STR || !k || n % w || (p.k == AT_ELEM && (i64)p.n + k > p.a->n) ||
        (q.k == AT_ELEM && (i64)q.n + k > q.a->n) || (k > 1 && (p.k != AT_ELEM || q.k != AT_ELEM)))
        return false;
    bool back = p.k == AT_ELEM && p.o == q.o && p.n > q.n;
    for (i64 j = 0; j < k; j++) {
        i64 i = back ? k - 1 - j : j;
        x = q.k == AT_ELEM ? RAW(q.a)[q.n + i] : x;
        val y = p.k == AT_ELEM ? RAW(p.a)[p.n + i] : load(p);
        if (x.t == T_OBJ && y.t == T_OBJ) {
            if (x.in->c != y.in->c) return false;
            cpp_assign(ref_obj(y), ref_obj(x));
        } else if (p.k == AT_ELEM) RAW(p.a)[p.n + i] = copy_val(x);
        else if (p.k == AT_SLOT) *p.p = copy_val(x);
        else return false;
    }
    return true;
}

// ---- functions that come from C -----------------------------------------------------------------
static struct type *targ(struct node *site, int i)  // f<T>: the template argument i

{
    return site && site->d && i < site->d->slot ? cpp_resolve(((struct type **)site->d->p)[i], F ? F->te : NULL) : NULL;
}

static val dval(int tag, double d) { return (val){ .t = (u8)tag, .d = tag == T_F32 ? (double)(float)d : d }; }

static bool math_call(int id, val *a, int n, val *r) {
    val x = n ? follow(a[0]) : NILV, y = n > 1 ? follow(a[1]) : NILV;
    if (!(x.t <= T_FLT && x.t != T_NIL)) return false;
    double p = to_d(x), q = n > 1 && y.t <= T_FLT ? to_d(y) : 0, d;
    int t = x.t == T_F32 && (n < 2 || y.t == T_F32 || y.t > T_FLT) ? T_F32 : T_F64;
#define M1(name) \
    case N_##name: d = t == T_F32 ? name##f((float)p) : name(p); break;
#define M2(name) \
    case N_##name: d = t == T_F32 ? name##f((float)p, (float)q) : name(p, q); break;
    switch (id) {
    case N_sqrt: d = t == T_F32 ? sqrtf((float)p) : sqrt(p); break;
    case N_cbrt: d = t == T_F32 ? cbrtf((float)p) : cbrt(p); break;
    case N_exp: d = t == T_F32 ? expf((float)p) : exp(p); break;
    case N_exp2: d = t == T_F32 ? exp2f((float)p) : exp2(p); break;
    case N_expm1: d = expm1(p); break;
    case N_log: d = t == T_F32 ? logf((float)p) : log(p); break;
    case N_log2: d = t == T_F32 ? log2f((float)p) : log2(p); break;
    case N_log10: d = t == T_F32 ? log10f((float)p) : log10(p); break;
    case N_log1p: d = log1p(p); break;
    case N_sin: d = t == T_F32 ? sinf((float)p) : sin(p); break;
    case N_cos: d = t == T_F32 ? cosf((float)p) : cos(p); break;
    case N_tan: d = t == T_F32 ? tanf((float)p) : tan(p); break;
    case N_asin: d = t == T_F32 ? asinf((float)p) : asin(p); break;
    case N_acos: d = t == T_F32 ? acosf((float)p) : acos(p); break;
    case N_atan: d = t == T_F32 ? atanf((float)p) : atan(p); break;
    case N_sinh: d = sinh(p); break;
    case N_cosh: d = cosh(p); break;
    case N_tanh: d = tanh(p); break;
    case N_asinh: d = asinh(p); break;
    case N_acosh: d = acosh(p); break;
    case N_atanh: d = atanh(p); break;
    case N_floor: d = floor(p); break;
    case N_ceil: d = ceil(p); break;
    case N_round: d = round(p); break;
    case N_trunc: d = trunc(p); break;
    case N_rint:
    case N_nearbyint: d = rint(p); break;
    case N_erf: d = erf(p); break;
    case N_erfc: d = erfc(p); break;
    case N_tgamma: d = tgamma(p); break;
    case N_lgamma: d = lgamma(p); break;
    case N_logb: d = logb(p); break;
    case N_fabs: d = fabs(p); break;
    case N_pow: d = t == T_F32 ? powf((float)p, (float)q) : pow(p, q); break;
    case N_atan2: d = t == T_F32 ? atan2f((float)p, (float)q) : atan2(p, q); break;
    case N_fmod: d = fmod(p, q); break;
    case N_remainder: d = remainder(p, q); break;
    case N_hypot: d = n > 2 ? sqrt(p * p + q * q + to_d(a[2]) * to_d(a[2])) : hypot(p, q); break;
    case N_fmax: d = fmax(p, q); break;
    case N_fmin: d = fmin(p, q); break;
    case N_fdim: d = fdim(p, q); break;
    case N_copysign: d = copysign(p, q); break;
    case N_ldexp:
    case N_scalbn: d = ldexp(p, (int)to_i(y)), t = x.t == T_F32 ? T_F32 : T_F64; break;
    case N_nextafter: d = t == T_F32 ? nextafterf((float)p, (float)q) : nextafter(p, q); break;
    case N_fma: d = fma(p, q, to_d(a[2])); break;
    case N_beta: d = exp(lgamma(p) + lgamma(q) - lgamma(p + q)); break;
    case N_lerp: d = p + to_d(a[2]) * (q - p); break;
    case N_sqrtf:
    case N_powf:
    case N_fabsf:
    case N_floorf:
    case N_ceilf:
    case N_roundf:
    case N_sinf:
    case N_cosf:
    case N_tanf:
        d = id == N_sqrtf    ? sqrtf((float)p)
            : id == N_powf   ? powf((float)p, (float)q)
            : id == N_fabsf  ? fabsf((float)p)
            : id == N_floorf ? floorf((float)p)
            : id == N_ceilf  ? ceilf((float)p)
            : id == N_roundf ? roundf((float)p)
            : id == N_sinf   ? sinf((float)p)
            : id == N_cosf   ? cosf((float)p)
                             : tanf((float)p);
        t = T_F32;
        break;
    case N_abs:
    case N_labs:
    case N_llabs:
        if (IS_FLT(x)) d = fabs(p);
        else {
            if (x.t < T_I32) x.t = T_I32;
            *r = mk(x.t, x.t == T_I32 ? (i32)(x.i < 0 ? 0 - (u32)x.i : (u32)x.i) : x.i < 0 ? (i64)(0 - x.u) : x.i);
            return true;
        }
        break;
    case N_lround:
    case N_llround: *r = vlong((i64)round(p)); return true;
    case N_lrint: *r = vlong((i64)rint(p)); return true;
    case N_ilogb: *r = vint(ilogb(p)); return true;
    case N_isnan: *r = vbool(p != p); return true;
    case N_isinf: *r = vbool(isinf(p) != 0); return true;
    case N_isfinite: *r = vbool(isfinite(p) != 0); return true;
    case N_isnormal: *r = vbool(isnormal(p) != 0); return true;
    case N_signbit: *r = vbool(signbit(p) != 0); return true;
    case N_isgreater: *r = vbool(p > q); return true;
    case N_isless: *r = vbool(p < q); return true;
    case N_frexp: {
        int e;
        d = frexp(p, &e);
        store(cpp_deref(y), vint(e));
        break;
    }
    case N_modf: {
        double w;
        d = modf(p, &w);
        store(cpp_deref(y), vdbl(w));
        break;
    }
    case N_isalpha:
    case N_isdigit:
    case N_isalnum:
    case N_isspace:
    case N_isupper:
    case N_islower:
    case N_ispunct:
    case N_isprint:
    case N_isgraph:
    case N_iscntrl:
    case N_isxdigit:
    case N_isblank:
    case N_toupper:
    case N_tolower: {
        int c = (int)(u8)x.i, k = 0;
        if (x.t != T_CHAR && (x.i < 0 || x.i > 255))
            return *r = vint(id == N_toupper || id == N_tolower ? (int)x.i : 0), true;
        switch (id) {
        case N_isalpha: k = isalpha(c) != 0; break;
        case N_isdigit: k = isdigit(c) != 0; break;
        case N_isalnum: k = isalnum(c) != 0; break;
        case N_isspace: k = isspace(c) != 0; break;
        case N_isupper: k = isupper(c) != 0; break;
        case N_islower: k = islower(c) != 0; break;
        case N_ispunct: k = ispunct(c) != 0; break;
        case N_isprint: k = isprint(c) != 0; break;
        case N_isgraph: k = isgraph(c) != 0; break;
        case N_iscntrl: k = iscntrl(c) != 0; break;
        case N_isxdigit: k = isxdigit(c) != 0; break;
        case N_isblank: k = isblank(c) != 0; break;
        case N_toupper: k = x.t == T_CHAR && x.i < 0 ? (int)x.i : toupper(c); break;
        case N_tolower: k = x.t == T_CHAR && x.i < 0 ? (int)x.i : tolower(c); break;
        }
        *r = vint(k);
        return true;
    }
    default: return false;
    }
    *r = dval(t, d);
    return true;
}

static val to_number(int id, val *a, int n)  // stoi and its brothers

{
    struct str *s = view_of(a[0]);
    const char *name = id == N_stoi ? "stoi"
        : id == N_stol              ? "stol"
        : id == N_stoll             ? "stoll"
        : id == N_stoul             ? "stoul"
        : id == N_stoull            ? "stoull"
        : id == N_stof              ? "stof"
        : id == N_stod              ? "stod"
                                    : "stold";
    int base = n > 2 ? (int)to_i(a[2]) : 10;
    char *e;
    val r;
    errno = 0;
    if (id == N_stof || id == N_stod || id == N_stold) {
        double d = id == N_stof ? (double)strtof(s->s, &e) : strtod(s->s, &e);
        r = dval(id == N_stof ? T_F32 : T_F64, d);
    } else if (id == N_stoul || id == N_stoull) r = vsize(strtoull(s->s, &e, base));
    else {
        i64 i = strtoll(s->s, &e, base);
        if (id == N_stoi && i != (i32)i) errno = ERANGE;
        r = id == N_stoi ? vint(i) : vlong(i);
    }
    if (e == s->s) throw_new("invalid_argument", "%s", name);
    if (errno == ERANGE) throw_new("out_of_range", "%s", name);
    if (n > 1) {
        val p = follow(a[1]);
        if (p.t == T_PTR && p.o) p.t = T_REF, store(p, vsize((u64)(e - s->s)));
    }
    return r;
}

static struct nat *file_arg(val v) {
    v = follow(v);
    if (v.t == T_PTR && v.o) v = load(v);
    if (v.t != T_NAT || v.na->type != R_STREAM) bad_type("this is no open file (FILE *)");
    return v.na;
}

val put_back_text(val dst, const char *s, u64 n, bool zero)  // writes characters behind a pointer

{
    val p = follow(dst);
    if (p.t == T_ARR) p = (val){ .t = T_PTR, .k = AT_ELEM, .o = p.o };
    if (p.t != T_PTR || !p.o) bad_type("this does not point to characters");
    u64 room = p.o->kind == K_STR ? (u64)p.s->len + 1 - MIN(p.n, p.s->len) : p.a->n - MIN(p.n, p.a->n);
    if (n + zero > room)
        bad_type("%llu characters do not fit into an array with %llu", (unsigned long long)(n + zero),
            (unsigned long long)room);
    for (u64 i = 0; i < n + zero; i++) {
        val q = p;
        q.t = T_REF, q.n += (u32)i;
        store(q, mk(T_CHAR, i < n ? s[i] : 0));
    }
    return follow(dst).t == T_ARR ? p : follow(dst);
}

static int scan(const char *in, int (*next)(void *), void *arg, const char *f, val *a, int n)  // a small scanf

{
    (void)in;
    int c = next(arg), got = 0, at = 0;
    for (; *f; f++) {
        if (isspace((u8)*f)) {
            while (c >= 0 && isspace(c)) c = next(arg);
            continue;
        }
        if (*f != '%') {
            if (c != (u8)*f) break;
            c = next(arg);
            continue;
        }
        f++;
        bool skip = *f == '*';
        if (skip) f++;
        int w = (int)strtol(f, (char **)&f, 10);
        while (strchr("hlLqjzt", *f) && *f) f++;
        char b[1000];
        int k = 0;
        if (*f == '%') {
            if (c != '%') break;
            c = next(arg);
            continue;
        }
        if (*f != 'c' && *f != '[')
            while (c >= 0 && isspace(c)) c = next(arg);
        if (c < 0) {
            if (!got) got = -1;
            break;
        }
        val to = skip || at >= n ? NILV : follow(a[at++]);
        val ref = to.t == T_PTR ? cpp_deref(to) : NILV;
        if (*f == 'c') {
            if (ref.t) store(ref, mk(T_CHAR, (char)c));
            c = next(arg);
        } else if (*f == 's' || *f == '[') {
            bool set[256] = { 0 }, not= false;
            if (*f == '[') {
                f++;
                if (*f == '^') not= true, f++;
                for (bool first = true; *f && (*f != ']' || first); f++, first = false)
                    if (f[1] == '-' && f[2] && f[2] != ']') {
                        for (int x = (u8)*f; x <= (u8)f[2]; x++) set[x] = true;
                        f += 2;
                    } else set[(u8)*f] = true;
            } else not= true, memset(set, 0, sizeof set), set[' '] = set['\n'] = set['\t'] = set['\r'] = true;
            while (c >= 0 && set[c] != not &&k < 999 && (!w || k < w)) b[k++] = (char)c, c = next(arg);
            if (!k) break;
            if (to.t) put_back_text(to, b, (u64)k, true);
        } else {
            bool flt = strchr("feEgGa", *f) != NULL;
            while (c >= 0 && k < 300 && (!w || k < w) &&
                (isdigit(c) || c == '-' || c == '+' || (flt && (c == '.' || c == 'e' || c == 'E')) ||
                    ((*f == 'x' || *f == 'X' || *f == 'i') && (isxdigit(c) || c == 'x')))) {
                if ((c == '-' || c == '+') && k && !strchr("eE", b[k - 1])) break;
                b[k++] = (char)c, c = next(arg);
            }
            b[k] = 0;
            if (!k || (k == 1 && !isdigit((u8)b[0]) && !isxdigit((u8)b[0]))) break;
            if (ref.t)
                store(ref,
                    flt ? vdbl(strtod(b, NULL))
                        : vlong(strtoll(b, NULL,
                              *f == 'x' || *f == 'X' ? 16
                                  : *f == 'i'        ? 0
                                                     : 10)));
        }
        if (!skip) got++;
    }
    if (arg) ((int *)arg)[0] = c;
    return got;
}

static struct {
    int last;
    struct nat *st;
    const char *s;
} scan_in;

static int scan_next(void *arg) {
    (void)arg;
    if (scan_in.last != -2) {
        int c = scan_in.last;
        scan_in.last = -2;
        return c;
    }
    if (scan_in.s) return *scan_in.s ? (u8)*scan_in.s++ : -1;
    int c = stream_peek(scan_in.st);
    if (c >= 0) stream_getc(scan_in.st);
    return c;
}

val c_tm(int id, val *a, int n);
val term_handler;
static val *exits;
static int nexits;

static val c_call(int id, val *a, int n, struct node *site) {
    val x = n ? follow(a[0]) : NILV, y = n > 1 ? follow(a[1]) : NILV, r;
    struct str *o, *s, *t;
    struct nat *st;
    char c;
    val b2[2];
    if (math_call(id, a, n, &r)) return r;
    static const struct {
        int id, base;
        bool f32;
    } also[] = { { N_fmaxf, N_fmax, 1 }, { N_fminf, N_fmin, 1 }, { N_fmodf, N_fmod, 1 }, { N_expf, N_exp, 1 },
        { N_logf, N_log, 1 }, { N_log2f, N_log2, 1 }, { N_log10f, N_log10, 1 }, { N_hypotf, N_hypot, 1 },
        { N_atanf, N_atan, 1 }, { N_atan2f, N_atan2, 1 }, { N_asinf, N_asin, 1 }, { N_acosf, N_acos, 1 },
        { N_truncf, N_trunc, 1 }, { N_cbrtf, N_cbrt, 1 }, { N_lroundf, N_lround, 0 }, { N_copysignf, N_copysign, 1 },
        { N_sqrtl, N_sqrt, 0 }, { N_powl, N_pow, 0 }, { N_fabsl, N_fabs, 0 }, { N_floorl, N_floor, 0 },
        { N_ceill, N_ceil, 0 }, { N_roundl, N_round, 0 }, { N_fmodl, N_fmod, 0 }, { N_expl, N_exp, 0 },
        { N_logl, N_log, 0 }, { N_log10l, N_log10, 0 }, { N_sinl, N_sin, 0 }, { N_cosl, N_cos, 0 },
        { N_tanl, N_tan, 0 }, { N_cbrtl, N_cbrt, 0 } };
    for (int i = 0; i < LEN(also); i++)
        if (also[i].id == id && math_call(also[i].base, a, n, &r)) return also[i].f32 ? cast_num(r, T_F32) : r;
    switch (id) {
    case N_operator_new: id = N_malloc; goto more_memory;
    case N_va_start:
    case N_va_copy:
    case N_va_end:
    case N_va_arg: {
        val l = follow(a[0]);
        if (l.t != T_NAT || l.na->type != R_VARGS) bad_type("first argument to 'va_arg' is not a va_list");
        if (id == N_va_start) l.na->a = follow(a[1]), l.na->i = 0;
        else if (id == N_va_copy) l.na->a = follow(a[1]).na->a, l.na->i = follow(a[1]).na->i;
        else if (id == N_va_arg) {
            if (l.na->a.t != T_ARR || l.na->i >= l.na->a.a->n) misuse("va_arg: there are no more arguments");
            return follow(aget(l.na->a.a, (u32)l.na->i++));
        }
        return NILV;
    }
    case N_vprintf:
    case N_vfprintf:
    case N_vsprintf:
    case N_vsnprintf: {
        val b[64], l = follow(a[n - 1]);
        if (l.t != T_NAT || l.na->type != R_VARGS)
            bad_type("'va_list' is needed here, not '%s'", type_str(cpp_type_of(l)));
        int k = 0;
        for (; k < n - 1; k++) b[k] = a[k];
        for (u32 i = (u32)l.na->i; l.na->a.t == T_ARR && i < l.na->a.a->n && k < 64; i++) b[k++] = aget(l.na->a.a, i);
        return c_call(id == N_vprintf ? N_printf
                : id == N_vfprintf    ? N_fprintf
                : id == N_vsprintf    ? N_sprintf
                                      : N_snprintf,
            b, k, site);
    }
    case N_printf:
    case N_fprintf:
    case N_sprintf:
    case N_snprintf: {
        int skip = id == N_printf ? 0 : id == N_snprintf ? 2 : 1;
        o = str_room(100);
        for (int i = skip + 1; i < n; i++) a[i] = follow(a[i]);
        fmt_c(o, to_str(a[skip])->s, a + skip + 1, n - skip - 1);
        if (id == N_printf) out(o->s, (int)o->len);
        else if (id == N_fprintf) stream_text(file_arg(a[0]), o->s, (int)o->len);
        else {
            u64 k = id == N_sprintf ? o->len : MIN((u64)o->len, (u64)MAX(to_i(y), 1) - 1);
            if (id == N_sprintf || to_i(y) > 0) put_back_text(a[0], o->s, k, true);
        }
        return vint((int)o->len);
    }
    case N_scanf:
    case N_sscanf:
    case N_fscanf: {
        int skip = id != N_scanf;
        scan_in.last = -2, scan_in.s = id == N_sscanf ? to_str(x)->s : NULL,
        scan_in.st = id == N_scanf ? stream_std(2).na
            : id == N_fscanf       ? file_arg(x)
                                   : NULL;
        int left = -2, k = scan(NULL, scan_next, &left, to_str(a[skip])->s, a + skip + 1, n - skip - 1);
        if (scan_in.st && left > 0) stream_unget(scan_in.st);  // one character too many was read
        return vint(k);
    }
    case N_puts: s = to_str(x), out(s->s, (int)s->len), out("\n", 1); return vint((int)s->len + 1);
    case N_putchar: c = (char)to_i(x), out(&c, 1); return vint((u8)c);
    case N_getchar: return vint(read_char());
    case N_fputs: s = to_str(x), stream_text(file_arg(y), s->s, (int)s->len); return vint(1);
    case N_fputc:
    case N_putc: c = (char)to_i(x), stream_text(file_arg(y), &c, 1); return vint((u8)c);
    case N_fgets: {
        i64 room = to_i(y);
        st = file_arg(a[2]), o = str_room(100);
        for (int k; (i64)o->len + 1 < room && (k = stream_getc(st)) >= 0;) {
            c = (char)k, str_add(o, &c, 1);
            if (c == '\n') break;
        }
        if (!o->len) return ST(st)->state |= S_EOF, (val){ .t = T_PTR, .k = AT_SLOT };
        return put_back_text(a[0], o->s, o->len, true);
    }
    case N_fgetc:
    case N_getc: {
        int k = stream_getc(st = file_arg(x));
        if (k < 0) ST(st)->state |= S_EOF;
        return vint(k);
    }
    case N_fopen: {
        const char *m = to_str(y)->s;
        bool plus = strchr(m, '+') != NULL;
        st = stream_new(ST_FILE, "FILE");
        open_file(st, to_str(x)->s, (m[0] == 'r' ? plus ? 24 : 8 : m[0] == 'w' ? plus ? 56 : 48 : plus ? 25 : 17));
        return ST(st)->fd < 0 ? (val){ .t = T_PTR, .k = AT_SLOT } : file_ptr(st);
    }
    case N_fclose: stream_close(file_arg(x)); return vint(0);
    case N_fflush:
        st = n && x.t == T_PTR && x.o ? file_arg(x) : NULL;
        if (st && ST(st)->kind == ST_FILE) file_flush(st);
        else out_flush();
        return vint(0);
    case N_feof: return vint((ST(file_arg(x))->state & S_EOF) != 0);
    case N_ferror: return vint((ST(file_arg(x))->state & S_BAD) != 0);
    case N_fread: {
        i64 w = to_i(y), k = to_i(a[2]) * w, i = 0;
        st = file_arg(a[3]);
        s = str_room((int)MAX(k, 1));
        for (int q; i < k && (q = stream_getc(st)) >= 0; i++) s->s[i] = (char)q;
        put_bytes(x, (u8 *)s->s, i);
        if (i < k) ST(st)->state |= S_EOF;
        return vsize((u64)(w ? i / w : 0));
    }
    case N_fwrite: s = bytes_of(x, to_i(y) * to_i(a[2])), stream_text(file_arg(a[3]), s->s, (int)s->len); return a[2];
    case N_fseek: stream_method(ref_obj(vobj(T_NAT, file_arg(x))), intern("seekg", 5), a + 1, 2, site); return vint(0);
    case N_ftell:
        return stream_method(
            ref_obj(vobj(T_NAT, file_arg(x))), intern(ST(file_arg(x))->in ? "tellg" : "tellp", 5), NULL, 0, site);
    case N_rewind:
        r = vint(0), stream_method(ref_obj(vobj(T_NAT, file_arg(x))), intern("seekg", 5), &r, 1, site);
        return NILV;
    case N_perror:
        err_out(to_str(x)->s, (int)to_str(x)->len), err_out(": ", 2),
            err_out(strerror((int)cpp_errno.sv.i), (int)strlen(strerror((int)cpp_errno.sv.i))), err_out("\n", 1);
        return NILV;
    case N_rename: return vint(rename(to_str(x)->s, to_str(y)->s));
    case N_strlen: return vsize(to_str(x)->len);
    case N_strcmp:
    case N_strcasecmp: {
        // the difference of the first two bytes that are not the same, like glibc
        const u8 *s = (const u8 *)to_str(x)->s, *t = (const u8 *)to_str(y)->s;
        while (*s && (id == N_strcmp ? *s == *t : tolower(*s) == tolower(*t))) s++, t++;
        return vint(id == N_strcmp ? *s - *t : tolower(*s) - tolower(*t));
    }
    case N_strncmp:
    case N_strncasecmp: {
        int k = id == N_strncmp ? strncmp(to_str(x)->s, to_str(y)->s, (size_t)to_i(a[2]))
                                : strncasecmp(to_str(x)->s, to_str(y)->s, (size_t)to_i(a[2]));
        return vint((k > 0) - (k < 0));
    }
    case N_strnlen: return vsize(MIN((u64)to_str(x)->len, (u64)to_i(y)));
    case N_stpcpy:
        s = to_str(y);
        put_back_text(a[0], s->s, s->len, true);
        r = x.t == T_ARR ? (val){ .t = T_PTR, .k = AT_ELEM, .o = x.o } : x, r.n += s->len;
        return r;
    case N_unlink: return vint(unlink(to_str(x)->s));
    case N_access: return vint(access(to_str(x)->s, (int)to_i(y)));
    case N_isatty: return vint(isatty((int)to_i(x)));
    case N_setvbuf:
    case N_setbuf: return vint(0);
    case N_ungetc: stream_unget(file_arg(y)); return x;
    case N_strcpy: s = to_str(y); return put_back_text(a[0], s->s, s->len, true);
    case N_strncpy: {
        u64 k = (u64)to_i(a[2]);
        s = to_str(y), o = str_room((int)k + 1);
        str_add(o, s->s, (int)MIN(k, s->len));
        while (o->len < k) str_add(o, "", 1);
        return put_back_text(a[0], o->s, k, false);
    }
    case N_strcat:
    case N_strncat: {
        s = to_str(x), t = to_str(y);
        val p = x.t == T_ARR ? (val){ .t = T_PTR, .k = AT_ELEM, .o = x.o } : x;
        p.n += s->len;
        put_back_text(p, t->s, id == N_strncat ? MIN((u64)to_i(a[2]), t->len) : t->len, true);
        p.n -= s->len;
        return p;
    }
    case N_strchr:
    case N_strrchr:
    case N_strstr:
    case N_strpbrk: {
        s = to_str(x);
        const char *p = id == N_strchr ? strchr(s->s, (int)to_i(y))
            : id == N_strrchr          ? strrchr(s->s, (int)to_i(y))
            : id == N_strstr           ? strstr(s->s, to_str(y)->s)
                                       : strpbrk(s->s, to_str(y)->s);
        if (!p) return (val){ .t = T_PTR, .k = AT_SLOT };
        r = x.t == T_ARR ? (val){ .t = T_PTR, .k = AT_ELEM, .o = x.o } : x;
        r.n += (u32)(p - s->s);
        return r;
    }
    case N_strspn: return vsize(strspn(to_str(x)->s, to_str(y)->s));
    case N_strcspn: return vsize(strcspn(to_str(x)->s, to_str(y)->s));
    case N_strdup:
        s = to_str(x);
        r = vA(arr_new(A_ARRAY, T_CHAR, s->len + 1)), memcpy(adata(r.a), s->s, s->len + 1);
        return (val){ .t = T_PTR, .k = AT_ELEM, .o = r.o };
    case N_strerror: return cstr(str_new(strerror((int)to_i(x)), (int)strlen(strerror((int)to_i(x)))), 0);
    case N_strsep: {  // up to the next sign; an empty part counts as well
        val p = follow(cpp_deref(x));
        if (p.t != T_PTR || !p.o) return (val){ .t = T_PTR, .k = AT_SLOT };
        char *b = p.o->kind == K_STR ? p.s->s : adata(p.a);
        u32 i = p.n + (u32)strcspn(b + p.n, to_str(y)->s);
        r = p;
        if (b[i]) b[i] = 0, p.n = i + 1;
        else p = (val){ .t = T_PTR, .k = AT_SLOT };
        cpp_assign(cpp_deref(x), p);
        return r;
    }
    case N_strtok:
    case N_strtok_r: {
        static val *rest;
        if (!rest) rest = mem(sizeof *rest);
        val slot = id == N_strtok_r ? cpp_deref(follow(a[2])) : NILV;
        if (id == N_strtok_r) {
            val was = *rest;
            *rest = follow(slot), b2[0] = a[0], b2[1] = a[1];
            r = c_call(N_strtok, b2, 2, site);
            cpp_assign(slot, *rest);
            *rest = was;
            return r;
        }
        if (x.t == T_ARR) x = (val){ .t = T_PTR, .k = AT_ELEM, .o = x.o };
        if (x.t == T_PTR && x.o) *rest = x;
        if (!rest->o) return (val){ .t = T_PTR, .k = AT_SLOT };
        const char *d = to_str(y)->s;
        char *b = rest->o->kind == K_STR ? rest->s->s : adata(rest->a);
        u32 i = rest->n;
        i += (u32)strspn(b + i, d);
        if (!b[i]) return rest->o = NULL, (val){ .t = T_PTR, .k = AT_SLOT };
        r = *rest, r.n = i;
        i += (u32)strcspn(b + i, d);
        if (b[i]) b[i++] = 0, rest->n = i;
        else rest->o = NULL;
        return r;
    }
    case N_memset:
        if (to_i(a[2]) <= 0) return a[0];
        s = str_room((int)to_i(a[2]));
        memset(s->s, (int)to_i(y), (size_t)to_i(a[2]));
        put_bytes(x, (u8 *)s->s, to_i(a[2]));
        return a[0];
    case N_memcpy:
    case N_memmove:
        if (copy_values(x, y, to_i(a[2]))) return a[0];
        s = bytes_of(y, to_i(a[2]));
        put_bytes(x, (u8 *)s->s, s->len);
        return a[0];
    case N_memcmp: {
        s = bytes_of(x, to_i(a[2])), t = bytes_of(y, to_i(a[2]));
        int k = memcmp(s->s, t->s, MIN(s->len, t->len));
        return vint((k > 0) - (k < 0));
    }
    case N_memchr: {
        s = bytes_of(x, to_i(a[2]));
        const char *p = memchr(s->s, (int)to_i(y), s->len);
        if (!p) return (val){ .t = T_PTR, .k = AT_SLOT };
        r = x.t == T_ARR ? (val){ .t = T_PTR, .k = AT_ELEM, .o = x.o } : x, r.n += (u32)(p - s->s);
        return r;
    }
    case N_atoi: return vint((i64)strtol(to_str(x)->s, NULL, 10));
    case N_atol:
    case N_atoll: return vlong(strtoll(to_str(x)->s, NULL, 10));
    case N_atof: return vdbl(strtod(to_str(x)->s, NULL));
    case N_strtol:
    case N_strtoll:
    case N_strtoul:
    case N_strtoull:
    case N_strtod:
    case N_strtof: {
        char *e;
        s = to_str(x);
        r = id == N_strtod                      ? vdbl(strtod(s->s, &e))
            : id == N_strtof                    ? dval(T_F32, strtof(s->s, &e))
            : id == N_strtol || id == N_strtoll ? vlong(strtoll(s->s, &e, n > 2 ? (int)to_i(a[2]) : 10))
                                                : vsize(strtoull(s->s, &e, n > 2 ? (int)to_i(a[2]) : 10));
        if (y.t == T_PTR && y.o) {
            val p = x.t == T_ARR ? (val){ .t = T_PTR, .k = AT_ELEM, .o = x.o } : x;
            p.n += (u32)(e - s->s);
            cpp_assign(cpp_deref(y), p);
        }
        return r;
    }
    case N_exit: cpp_exit((int)(to_i(x) & 255), true);
    case N__exit:
    case N__Exit:
    case N_quick_exit: out_flush(), streams_flush(), leave((int)(to_i(x) & 255));
    case N_abort: out_flush(), streams_flush(), err_out("Aborted (core dumped)\n", 22), leave(134);
    case N_atexit: {
        if (!exits) exits = mem(40 * sizeof *exits);
        struct fun *f = gc_new(K_FUN, sizeof *f);
        *f = *x.f, f->h.ek = 1;
        if (nexits < 40) exits[nexits] = vobj(T_FUN, f), global_ends(&exits[nexits++]);
        return vint(0);
    }
    case N_rand: return vint(rand());
    case N_srand: srand((unsigned)to_i(x)); return NILV;
    case N_getenv: {
        const char *e = getenv(to_str(x)->s);
        return e ? cstr(str_new(e, (int)strlen(e)), 0) : (val){ .t = T_PTR, .k = AT_SLOT };
    }
    case N_system:
        out_flush();
        return vint(n && x.t == T_PTR && !x.o ? 1 : system(to_str(x)->s));
    more_memory:
    case N_malloc:
    case N_calloc:
    case N_aligned_alloc: {
        i64 k = id == N_malloc ? to_i(x) : id == N_aligned_alloc ? to_i(y) : to_i(x) * to_i(y);
        r = vA(arr_new(A_ARRAY, T_I8, (u32)MAX(k, 1)));
        return (val){ .t = T_PTR, .k = AT_ELEM, .o = r.o };
    }
    case N_realloc: {
        i64 k = to_i(y);
        if (x.t != T_PTR || !x.o)
            return r = vA(arr_new(A_ARRAY, T_I8, (u32)MAX(k, 1))), (val){ .t = T_PTR, .k = AT_ELEM, .o = r.o };
        int w = tag_size[x.a->h.ek ? x.a->h.ek : T_I8];
        r = vA(arr_new(A_ARRAY, x.a->h.ek, (u32)(k / MAX(w, 1))));
        memcpy(adata(r.a), adata(x.a), (size_t)MIN(k, (i64)x.a->n * w));
        return (val){ .t = T_PTR, .k = AT_ELEM, .o = r.o };
    }
    case N_free: return NILV;
    case N_assert:
        if (!truthy(x)) {
            const char *l = source, *e;
            for (int i = 1; i < (site ? site->line : 1) && l; i++) l = strchr(l, '\n'), l = l ? l + 1 : NULL;
            const char *p = l ? strstr(l, "assert") : NULL;
            p = p ? strchr(p, '(') : NULL;
            o = str_room(100);
            int d = 0;
            for (e = p; e && *e; e++) {
                if (*e == '(') d++;
                else if (*e == ')' && !--d) break;
            }
            while (p && isspace((u8) * ++p)) {}
            str_fmt(o, "%s: %s:%d: Assertion `%.*s' failed.\n", file_name, file_name, cur_line(), p ? (int)(e - p) : 0,
                p ? p : "");
            out_flush(), streams_flush();
            err_out(o->s, (int)o->len);
            err_out("Aborted (core dumped)\n", 22);
            leave(134);
        }
        return NILV;
    case N_usleep:
    case N_sleep: thr_block(&nexits, to_i(x) * (id == N_sleep ? 1000000000ll : 1000)); return vint(0);
    case N_time:
    case N_clock:
    case N_difftime:
    case N_localtime:
    case N_gmtime:
    case N_mktime:
    case N_strftime:
    case N_ctime:
    case N_asctime: return c_tm(id, a, n);
    case N_signal: return NILV;
    case N_raise: out_flush(), streams_flush(), leave(128 + (int)to_i(x));
    case N_qsort: {  // merges longer and longer parts; the function gets pointers to the elements
        val p = x.t == T_ARR ? (val){ .t = T_PTR, .k = AT_ELEM, .o = x.o } : x;
        u32 k = (u32)to_i(y);
        if (k < 2) return NILV;
        struct arr *from = arr_new(A_ARRAY, p.a->h.ek, k), *to = arr_new(A_ARRAY, p.a->h.ek, k);
        from->ty = to->ty = p.a->ty;
        for (u32 i = 0; i < k; i++) aset(from, i, aget(p.a, p.n + i));
        *SP++ = vA(from), *SP++ = vA(to);
        for (u32 w = 1; w < k; w *= 2) {
            for (u32 lo = 0; lo < k; lo += 2 * w) {
                u32 mid = MIN(lo + w, k), hi = MIN(lo + 2 * w, k), i = lo, j = mid;
                for (u32 q = lo; q < hi; q++) {
                    bool left = j >= hi;
                    if (!left && i < mid) {
                        val v[2] = { { .t = T_PTR, .k = AT_ELEM, .n = i, .o = &from->h },
                            { .t = T_PTR, .k = AT_ELEM, .n = j, .o = &from->h } };
                        left = to_i(follow(fcall(a[3], v, 2))) <= 0;
                    }
                    aset(to, q, aget(from, left ? i++ : j++));
                }
            }
            struct arr *h = from;
            from = to, to = h;
        }
        for (u32 i = 0; i < k; i++) aset(p.a, p.n + i, aget(from, i));
        SP -= 2;
        return NILV;
    }
    case N_bsearch: {  // key, array, count, size, function
        val p = y.t == T_ARR ? (val){ .t = T_PTR, .k = AT_ELEM, .o = y.o } : y, v[2] = { a[0], p };
        i64 lo = 0, hi = to_i(follow(a[2])) - 1;
        while (lo <= hi) {
            i64 mid = (lo + hi) / 2;
            v[0] = x, v[1].n = p.n + (u32)mid;
            i64 c = to_i(follow(fcall(a[4], v, 2)));
            if (!c) return v[1];
            if (c < 0) hi = mid - 1;
            else lo = mid + 1;
        }
        return (val){ .t = T_PTR, .k = AT_SLOT };
    }
    case N_to_string:
        o = str_room(24);
        if (IS_FLT(x)) str_fmt(o, "%f", x.d);
        else if (x.t <= T_FLT && x.t != T_NIL)
            x.t = x.t == T_CHAR || x.t == T_BOOL || x.t < T_I32 || x.t == T_U8 ? T_I32 : x.t, x.x = 0, to_text(o, x);
        else bad_type("no matching function for call to 'to_string(%s)'", type_str(cpp_type_of(x)));
        return vS(o);
    case N_stoi:
    case N_stol:
    case N_stoll:
    case N_stoul:
    case N_stoull:
    case N_stof:
    case N_stod:
    case N_stold: return to_number(id, a, n);
    case N_getline: {
        if (x.t != T_NAT || x.na->type != R_STREAM || y.t != T_STR) return NOVAL;
        y.s->len = 0, y.s->s[0] = 0, str_changed(y.s);
        stream_line(x.na, y.s, n > 2 ? (int)to_i(a[2]) & 255 : '\n');
        return a[0].t == T_REF ? a[0] : ref_obj(x);
    }
    case N_setw:
    case N_setprecision:
    case N_setfill:
    case N_setbase:
    case N_setiosflags:
    case N_resetiosflags: return manip(id, to_i(x), NILV);
    case N_quoted: r = manip(id, 0, a[0]), r.na->b = n > 1 ? y : NILV, r.na->c = n > 2 ? follow(a[2]) : NILV; return r;
    case N_put_time:
    case N_get_time: r = manip(id, 0, x), r.na->b = y; return r;
    case N_endl:
    case N_flush:
    case N_hex:
    case N_dec:
    case N_oct:
    case N_fixed:
    case N_boolalpha: run_manip(file_arg(x), manip(id, 0, NILV).na); return a[0];
    case N_div:
    case N_ldiv:
    case N_lldiv: {
        struct dcl *d =
            find_in(cpp_std, id == N_div && x.t <= T_I32 && y.t <= T_I32 ? intern("div_t", 5) : intern("ldiv_t", 6));
        val v[2] = { arith(E_DIV, x, y), arith(E_MOD, x, y) };
        return d ? construct(d->c, NULL, v, 2, true) : NOVAL;
    }
    }
    return NOVAL;
}

struct field cpp_errno;
static void set_errno(int id, int e)  // only the functions that tell their errors this way

{
    switch (id) {
    case N_fopen:
    case N_remove:
    case N_rename:
    case N_strtol:
    case N_strtoll:
    case N_strtoul:
    case N_strtoull:
    case N_strtod:
    case N_strtof:
    case N_sqrt:
    case N_log:
    case N_log2:
    case N_log10:
    case N_log1p:
    case N_pow:
    case N_exp:
    case N_exp2:
    case N_acos:
    case N_asin:
    case N_acosh:
    case N_atanh:
    case N_fmod:
    case N_tgamma:
    case N_lgamma:
    case N_sinh:
    case N_cosh:
    case N_fseek:
    case N_getenv: cpp_errno.sv = vint(e);
    }
}

val cpp_std_call(int id, int space, val *a, int n, struct node *site, struct frame *f) {
    val r;
    bool ok = false;
    (void)f;
    if (space <= SP_STD) {
        if (id == N_remove && n == 1) return vint(remove(to_str(a[0])->s));
        if (!((id == N_div || id == N_abs || id == N_floor || id == N_ceil || id == N_round) && n &&
                follow(a[0]).t == T_NAT)) {
            errno = 0;
            r = c_call(id, a, n, site);
            if (UNLIKELY(errno)) set_errno(id, errno);
            if (r.t != T_TAGS) return r;
        }
    }
    r = coll_call(id, space, a, n, site, &ok);
    if (ok) return r;
    r = more_call(id, space, a, n, site, &ok);
    if (ok) return r;
    struct str *o = str_room(100);
    for (int i = 0; i < n; i++) str_fmt(o, "%s%s", i ? ", " : "", type_str(cpp_type_of(a[i])));
    syntax_error(site ? site->line : cur_line(), site && site->col > 0 ? site->col : 1,
        "no matching function for call to '%s(%s)' (or it is not supported by Micro C++)",
        site && site->s ? site->s->s : "function", o->s);
}

struct type *call_targ(struct node *site, int i) { return targ(site, i); }

// ---- everything together ------------------------------------------------------------------------
val std_method(val at, struct sym *s, val *a, int n, struct node *site) {
    val o = follow(at), r = NOVAL;
    if (!s) {
        r = more_method(at, NULL, a, n, site);
        if (r.t != T_TAGS) return r;
        syntax_error(site ? site->line : cur_line(), 1, "'%s' cannot be used as a function", type_str(cpp_type_of(o)));
    }
    switch (o.t) {
    case T_STR: r = cpp_str_method(at, s, a, n, site); break;
    case T_NAT:
        if (o.na->type == R_STREAM) r = stream_method(at, s, a, n, site);
        else r = more_method(at, s, a, n, site);
        break;
    case T_ARR:
    case T_MAP:
    case T_IT:
    case T_ENT: r = coll_method(at, s, a, n, site); break;
    case T_FUN:
    case T_NIL: r = more_method(at, s, a, n, site); break;
    case T_PTR:
        if (!o.o || o.k == AT_SLOT) break;
        if (s->id == N_base) return o;
        break;
    }
    if (r.t == T_TAGS) {
        if (o.t == T_PTR)
            syntax_error(site ? site->line : cur_line(), site ? MAX(site->col, 1) : 1,
                "request for member '%s' in something of pointer type '%s' (maybe you meant to use '->' ?)", s->s,
                type_str(cpp_type_of(o)));
        if (o.t <= T_FLT)
            syntax_error(site ? site->line : cur_line(), site ? MAX(site->col, 1) : 1,
                "request for member '%s' in something of non-class type '%s'", s->s, type_str(cpp_type_of(o)));
        syntax_error(site ? site->line : cur_line(), site ? MAX(site->col, 1) : 1,
            "'%s' has no member named '%s' (or it is not supported by Micro C++)", type_str(cpp_type_of(o)), s->s);
    }
    return r;
}

val std_attr(val o, struct sym *s) {
    extern val more_attr(val o, struct sym * s);
    return more_attr(o, s);
}

static bool order_ptr(int op, val x, val y, val *r)  // comparing pointers and iterators

{
    i64 c;
    bool n1 = x.t == T_NIL || (x.t == T_PTR && !x.o), n2 = y.t == T_NIL || (y.t == T_PTR && !y.o);
    if (n1 || n2) c = n1 == n2 ? 0 : n1 ? -1 : 1;
    else if (x.t == T_FUN || y.t == T_FUN) c = x.t == y.t && x.o == y.o ? 0 : 1;
    else if (x.k == AT_ELEM && y.k == AT_ELEM && x.o == y.o) c = (i64)(i32)x.n - (i64)(i32)y.n;
    else if (x.k == AT_ELEM && y.k == AT_ELEM && x.o->kind == K_ARR && y.o->kind == K_ARR && x.a->b == y.a->b)
        c = ((i64)x.a->off + (i32)x.n) - ((i64)y.a->off + (i32)y.n);  // two views of one array
    else {
        val p = x, q = y;
        if (p.k == AT_ELEM && q.k != AT_ELEM && p.o->kind == K_ARR && p.n < p.a->n)
            p = follow(aget(p.a, p.n)), p.k = AT_OBJ;
        if (q.k == AT_ELEM && x.k != AT_ELEM && q.o->kind == K_ARR && q.n < q.a->n)
            q = follow(aget(q.a, q.n)), q.k = AT_OBJ;
        c = p.u < q.u ? -1 : p.u > q.u;
    }
    switch (op) {
    case E_EQ: *r = vbool(!c); return true;
    case E_NE: *r = vbool(c != 0); return true;
    case E_LT: *r = vbool(c < 0); return true;
    case E_LE: *r = vbool(c <= 0); return true;
    case E_GT: *r = vbool(c > 0); return true;
    case E_GE: *r = vbool(c >= 0); return true;
    }
    return false;
}

bool std_oper(int op, val a, val b, val *r) {
    val x = follow(a), y = follow(b);
    if (x.t == T_NAT && x.na->type == R_STREAM && (op == E_SHL || op == E_SHR)) {
        if (op == E_SHL ? !stream_put(x.na, b) : !stream_get(x.na, b)) return false;
        *r = a.t == T_REF ? a : ref_obj(x);
        return true;
    }
    if ((x.t == T_STR || y.t == T_STR) && text_oper(op, a, b, r)) return true;
    if (op == E_NOT && (x.t == T_PTR || x.t == T_FUN || x.t == T_NIL)) return *r = vbool(!truthy(x)), true;
    if (x.t == T_ARR && DECAY(x) && op < 256 && op != E_INDEX && (!x.a->ty || x.a->ty->k == TY_ARR))
        x = (val){ .t = T_PTR, .k = AT_ELEM, .o = x.o };
    if (y.t == T_ARR && DECAY(y) && op < 256 && op != E_INDEX && x.t == T_PTR && (!y.a->ty || y.a->ty->k == TY_ARR))
        y = (val){ .t = T_PTR, .k = AT_ELEM, .o = y.o };
    if (x.t == T_PTR || (y.t == T_PTR && x.t != T_NAT && op != E_INDEX)) {
        if (op >= E_LT && op <= E_NE && (y.t == T_PTR || y.t == T_NIL || y.t == T_FUN || (y.t == T_I32 && !y.i)) &&
            (x.t == T_PTR || x.t == T_NIL || x.t == T_FUN || (x.t == T_I32 && !x.i)))
            return order_ptr(op, x.t == T_I32 ? NILV : x, y.t == T_I32 ? NILV : y, r);
        if (op == E_CMP3 && x.t == T_PTR && y.t == T_PTR) {
            val l, g;
            order_ptr(E_LT, x, y, &l), order_ptr(E_GT, x, y, &g);
            *r = compare(E_CMP3, vint(l.i ? -1 : g.i ? 1 : 0), vint(0));
            return true;
        }
        if (x.t != T_PTR) {
            if (op == E_ADD && IS_NUM(x)) return *r = it_inc(y, to_i(x)), true;
            return false;
        }
        switch (op) {
        case E_ADD:
        case E_SUB:
            if (IS_NUM(y) || y.t == T_BOOL) return *r = it_inc(x, op == E_ADD ? to_i(y) : -to_i(y)), true;
            if (op == E_SUB && y.t == T_PTR) return *r = vlong(it_diff(y, x)), true;
            return false;
        case E_ADD << 8:
        case E_SUB << 8:
            if (!IS_NUM(y)) return false;
            cpp_assign(a, it_inc(x, op == E_ADD << 8 ? to_i(y) : -to_i(y)));
            *r = a;
            return true;
        case E_INCPRE:
        case E_DECPRE: cpp_assign(a, it_inc(x, op == E_INCPRE ? 1 : -1)), *r = a; return true;
        case E_INCPOST:
        case E_DECPOST: cpp_assign(a, it_inc(x, op == E_INCPOST ? 1 : -1)), *r = x; return true;
        case E_INDEX:
            if (!IS_NUM(y)) return false;
            *r = cpp_deref(it_inc(x, to_i(y)));
            return true;
        case E_POS: *r = x; return true;
        }
        return false;
    }
    extern bool coll_oper(int op, val a, val b, val *r);
    if (coll_oper(op, a, b, r)) return true;
    return more_oper(op, a, b, r);
}

bool std_truth(val v) {
    if (v.t == T_NAT && v.na->type == R_STREAM) return stream_ok(v.na);
    extern bool more_truth(val v);
    return more_truth(v);
}

bool std_eq(val a, val b) {
    if (is_text(a) && is_text(b) && (a.t == T_STR || b.t == T_STR)) {
        struct str *s = to_str(a), *t = to_str(b);
        return s->len == t->len && !memcmp(s->s, t->s, s->len);
    }
    val r;
    if ((a.t == T_PTR || b.t == T_PTR || a.t == T_FUN || a.t == T_NIL) && order_ptr(E_EQ, a, b, &r)) return r.i;
    if (a.t == T_ARR && b.t == T_ARR) {
        if (a.a->n != b.a->n) return false;
        if (a.a->h.ek && a.a->h.ek == b.a->h.ek && a.a->h.ek < T_F32)
            return !a.a->n || !memcmp(adata(a.a), adata(b.a), (size_t)a.a->n * tag_size[a.a->h.ek]);
        for (u32 i = 0; i < a.a->n; i++)
            if (!eq_val(aget(a.a, i), aget(b.a, i))) return false;
        return true;
    }
    if (a.t == T_MAP && b.t == T_MAP) {
        if (a.m->n != b.m->n) return false;
        if (a.m->kind == M_HASH) {
            for (struct ent *e = a.m->head; e; e = e->next) {
                struct ent *o = map_find(b.m, e->k);
                if (!o || (!a.m->set && !a.m->multi && !eq_val(e->v, o->v))) return false;
            }
            return true;
        }
        struct ent *p = a.m->head, *q = b.m->head;
        for (; p && q; p = p->next, q = q->next)
            if (!eq_val(p->k, q->k) || (!a.m->set && a.m->kind != M_LIST && !eq_val(p->v, q->v))) return false;
        return true;
    }
    if (a.t == T_ENT || b.t == T_ENT) {
        val p1 = a.t == T_ENT ? a.e->k : aget(a.a, 0), p2 = a.t == T_ENT ? a.e->v : aget(a.a, 1),
            q1 = b.t == T_ENT ? b.e->k : aget(b.a, 0), q2 = b.t == T_ENT ? b.e->v : aget(b.a, 1);
        return eq_val(p1, q1) && eq_val(p2, q2);
    }
    extern bool more_eq(val a, val b);
    return more_eq(a, b);
}

int std_cmp(val a, val b) {
    if (is_text(a) && is_text(b)) {
        struct str *s = to_str(a), *t = to_str(b);
        int c = memcmp(s->s, t->s, MIN(s->len, t->len));
        return c ? c < 0 ? -1 : 1 : (s->len > t->len) - (s->len < t->len);
    }
    val r, l;
    if (a.t == T_PTR && b.t == T_PTR) return order_ptr(E_LT, a, b, &r), order_ptr(E_GT, a, b, &l), r.i ? -1 : (int)l.i;
    if (a.t == T_ENT) a = std_copy(a);
    if (b.t == T_ENT) b = std_copy(b);
    if (a.t == T_ARR && b.t == T_ARR) {
        for (u32 i = 0; i < a.a->n && i < b.a->n; i++) {
            int c = cmp_val(aget(a.a, i), aget(b.a, i));
            if (c) return c;
        }
        return (a.a->n > b.a->n) - (a.a->n < b.a->n);
    }
    if (a.t == T_MAP && b.t == T_MAP) {
        struct ent *p = a.m->head, *q = b.m->head;
        for (; p && q; p = p->next, q = q->next) {
            int c = cmp_val(p->k, q->k);
            if (!c && !a.m->set && a.m->kind != M_LIST) c = cmp_val(p->v, q->v);
            if (c) return c;
        }
        return p ? 1 : q ? -1 : 0;
    }
    extern int more_cmp(val a, val b);
    return more_cmp(a, b);
}

static u64 hash_bytes(const void *p, size_t len)  // _Hash_bytes of libstdc++

{
    const u64 mul = 0xc6a4a7935bd1e995ull;
    const u8 *s = p, *e = s + (len & ~(size_t)7);
    u64 h = 0xc70f6907ull ^ (len * mul), d;
    for (; s != e; s += 8) {
        memcpy(&d, s, 8);
        d *= mul, d ^= d >> 47, d *= mul;
        h ^= d, h *= mul;
    }
    if (len & 7) {
        d = 0;
        for (int i = (int)(len & 7) - 1; i >= 0; i--) d = (d << 8) + s[i];
        h ^= d, h *= mul;
    }
    h ^= h >> 47, h *= mul, h ^= h >> 47;
    return h;
}

static struct cls *hash_class;

u64 std_hash(val v) {
    v = follow(v);
    switch (v.t) {
    case T_F32: {
        float f = (float)v.d;
        return f == 0 ? 0 : hash_bytes(&f, 4);
    }
    case T_F64: return v.d == 0 ? 0 : hash_bytes(&v.d, 8);
    case T_STR: return hash_bytes(v.s->s, v.s->len);
    case T_PTR: return is_cstr(v) && v.o->ek ? (u64)v.o : v.u + (v.k == AT_ELEM ? v.n : 0);
    case T_OBJ: {  // std::hash<T> of the program
        if (!hash_class) {
            struct dcl *d = find_in(cpp_std, intern("$hash", 5));
            hash_class = d ? d->c : NULL;
        }
        if (hash_class) {
            struct type *t = cpp_type_of(v), *u = mk_name(hash_class->name, hash_class, &t, 1);
            val h = cpp_make(u, NULL, NULL, 0, false), a = ref_obj(v);
            return (u64)to_i(follow(fcall(h, &a, 1)));
        }
        bad_type("use of deleted function 'std::hash<%s>::hash()'", type_str(cpp_type_of(v)));
    }
    case T_NAT: {
        extern u64 more_hash(val v);
        return more_hash(v);
    }
    case T_ARR:
        if (v.a->h.flag == A_LIST && v.a->h.ek == T_BOOL) return hash_bytes(adata(v.a), v.a->n);
        if (v.a->h.flag == A_BITS) {
            u64 u = 0;
            for (u32 i = 0; i < v.a->n && i < 64; i++) u |= (u64)aget(v.a, i).i << i;
            return hash_bytes(&u, 8);
        }
        bad_type("use of deleted function 'std::hash<%s>::hash()'", type_str(cpp_type_of(v)));
    }
    if (v.t <= T_FLT) return v.t == T_I32 || v.t == T_I16 || v.t == T_CHAR || v.t == T_I8 ? (u64)v.i : v.u;
    bad_type("there is no std::hash for '%s'", type_str(cpp_type_of(v)));
}

u64 cpp_hash(struct map *m, val k) {
    if (m->dflt.t == T_NIL) return std_hash(k);
    val a = k.t >= T_STR && k.t < T_REF ? ref_obj(k) : k;
    return (u64)to_i(follow(fcall(m->dflt, &a, 1)));
}

void std_text(struct str *o, val v) {
    v = follow(v);
    if (v.t == T_CHAR || v.t == T_I8 || v.t == T_U8) {
        char c = (char)v.i;
        str_add(o, &c, 1);
    } else if (v.t == T_BOOL) str_fmt(o, "%d", (int)v.i);
    else if (IS_FLT(v)) double_text(o, v.d, 6, 0, false, false);
    else if (is_cstr(v)) {
        struct str *s = to_str(v);
        str_add(o, s->s, (int)s->len);
    } else if (v.t == T_PTR || v.t == T_NIL) {
        if (!v.o) str_add(o, "(nil)", 5);
        else str_fmt(o, "%p", (void *)v.o);
    } else if (v.t == T_NAT) more_text(o, v);
    else str_fmt(o, "%s", type_str(cpp_type_of(v)));
}

val std_copy(val v) {
    extern val coll_copy(val v, bool move), more_copy(val v, bool move);
    return v.t == T_NAT ? more_copy(v, false) : coll_copy(v, false);
}

val std_move(val v) {
    extern val coll_copy(val v, bool move), more_copy(val v, bool move);
    return v.t == T_NAT ? more_copy(v, true) : coll_copy(v, true);
}

void std_assign(val to, val v, bool move) {
    extern void coll_assign(val to, val v, bool move), more_assign(val to, val v, bool move);
    if (to.t == T_STR) {
        val x = follow(v);
        if (to.s->h.flag == 2) {  // a string_view looks somewhere else
            struct str *s = view_of(x);
            splice_text(to.s, 0, to.s->len, s->s, s->len);
            return;
        }
        if (x.o == to.o) return;
        struct piece p;
        text_arg(&x, 1, &p);
        splice_text(to.s, 0, to.s->len, p.s, p.n);
        if (move && x.t == T_STR && !x.s->h.flag) x.s->len = 0, x.s->s[0] = 0, str_changed(x.s);
    } else if (to.t == T_NAT) more_assign(to, v, move);
    else coll_assign(to, v, move);
}

void std_destroy(val v) { more_destroy(v); }
static struct type *brace_type(struct arr *a)  // what {1, 2, 3} is by itself

{
    struct type *t = a->n ? decayed(cpp_type_of(aget(a, 0))) : prim(T_I32);
    return lib_type(0, "initializer_list", &t, 1);
}

int std_fit(val v, struct type *t) {
    v = follow(v);
    if (t->k != TY_NAME) return v.t == T_NAT ? more_fits(v, t) : -1;
    int id = t->name->id;
    bool braces = v.t == T_ARR && v.a->h.flag == A_BRACE;
    if (id == N_string || id == N_string_view) {
        if (v.t == T_STR) return (v.s->h.flag == 2) == (id == N_string_view) ? 0 : id == N_string_view ? 150 : -1;
        if (is_cstr(v)) return id == N_string_view ? 310 : 300;
        if (braces)
            return v.a->n ? is_text(follow(aget(v.a, 0))) && v.a->n <= 2 ? 400
                    : follow(aget(v.a, 0)).t == T_CHAR                   ? 420
                                                                         : -1
                          : 400;
        if (v.t == T_OBJ) {
            bool ok, was = sampling;
            sampling = true;
            cpp_conv_op(v, t, &ok);
            sampling = was;
            return ok ? 1000 : -1;
        }
        return v.t == T_NAT && (v.na->type == R_PATH || v.na->type == R_SUB) ? 400 : -1;
    }
    if (id == N_ostream || id == N_istream || id == N_iostream || id == N_basic_ostream || id == N_basic_istream ||
        id == N_ios || id == N_ios_base) {
        if (v.t != T_NAT || v.na->type != R_STREAM) return -1;
        struct stream *s = ST(v.na);
        bool out = id == N_ostream || id == N_basic_ostream;
        return (out ? s->out
                       : id == N_iostream                ? s->in && s->out
                       : id == N_ios || id == N_ios_base ? 1
                                                         : s->in)
            ? hashed(cpp_type_of(v)) == hashed(t) ? 0 : 20
            : -1;
    }
    extern int coll_fits(val v, struct type * t), more_fits(val v, struct type * t);
    if (v.t == T_ARR || v.t == T_MAP || v.t == T_ENT || v.t == T_IT) {
        int r = coll_fits(v, t);
        return r >= 0 ? r : more_fits(v, t);
    }
    if ((v.t == T_PTR && id == N_iterator) || (v.t == T_NAT && v.na->ty && hashed(v.na->ty) == hashed(t))) return 0;
    if (id == N_nullptr_t) return v.t == T_NIL || (v.t == T_PTR && !v.o) ? 0 : -1;
    int r = coll_fits(v, t);
    return r >= 0 ? r : more_fits(v, t);
}

val std_init(struct type *t, val v)  // T x = v

{
    val w = follow(v);
    if (!t) {  // auto x = {1, 2, 3}
        t = brace_type(w.a);
        return coll_make(t, (val *)adata(w.a), (int)w.a->n, true);
    }
    if (t->k != TY_NAME) {  // a number or something like it from an object of the library
        extern val more_number(val v, struct type * t);
        return w.t == T_NAT ? more_number(w, t) : NOVAL;
    }
    if (w.t == T_ARR && w.a->h.flag == A_BRACE) return std_make(t, (val *)adata(w.a), (int)w.a->n, true);
    int id = t->name->id;
    if (id == N_string) {
        if (w.t == T_STR && !w.s->h.flag) return cpp_take(v);
        if (is_cstr(w)) {
            struct str *s = to_str(w);
            return vstrn(s->s, (int)s->len);
        }
        struct str *s = view_of(w);
        return vstrn(s->s, (int)s->len);
    }
    if (id == N_string_view) {
        if (w.t == T_STR && w.s->h.flag == 2) return cpp_take(v);
        struct str *s = view_of(w);
        return sview(s->s, (int)s->len);
    }
    return std_make(t, &v, 1, false);
}

i64 std_size(struct type *u, int *align)  // sizeof of a type of the library

{
    int al = 1;
    i64 s = 0, k = 0;
    *align = 8;
    switch (u->name->id) {
    case N_string_view:
    case N_shared_ptr:
    case N_weak_ptr:
    case N_initializer_list:
    case N_unique_lock:
    case N_any:
    case N_future:
    case N_shared_future:
    case N_jthread:
    case N_error_code: return 16;
    case N_span: return u->narg > 1 ? 8 : 16;
    case N_list:
    case N_stop_source:
    case N_promise: return 24;
    case N_vector: return u->narg && u->arg[0]->k == TY_PRIM && u->arg[0]->tag == T_BOOL ? 40 : 24;
    case N_string:
    case N_priority_queue:
    case N_function:
    case N_regex: return 32;
    case N_mutex:
    case N_recursive_mutex:
    case N_path: return 40;
    case N_map:
    case N_set:
    case N_multimap:
    case N_multiset:
    case N_condition_variable: return 48;
    case N_unordered_map:
    case N_unordered_multimap:
    case N_unordered_set:
    case N_unordered_multiset:
    case N_shared_mutex: return 56;
    case N_deque:
    case N_stack:
    case N_queue: return 80;
    case N_ostringstream: return 376;
    case N_istringstream: return 384;
    case N_stringstream: return 392;
    case N_ofstream: return 512;
    case N_ifstream: return 520;
    case N_fstream: return 528;
    case N_mt19937: return 5000;
    case N_mt19937_64: return 2504;
    case N_unique_ptr: return u->narg > 1 && u->arg[1]->k != TY_NAME ? 16 : 8;
    case N_array: s = u->narg > 1 ? type_size(u->arg[0], &al) * u->arg[1]->num : 1; return *align = al, MAX(s, 1);
    case N_complex: s = u->narg ? type_size(u->arg[0], &al) : 8; return *align = al, 2 * s;
    case N_pair:
    case N_tuple:
        *align = 1;
        for (int i = 0; i < u->narg; i++) {
            s = type_size(u->arg[u->name->id == N_tuple ? u->narg - 1 - i : i], &al);
            k = (k + al - 1) / al * al + s, *align = MAX(*align, al);
        }
        return MAX((k + *align - 1) / *align * *align, 1);
    case N_optional: s = type_size(u->arg[0], &al); return *align = al, (s + al) / al * al;
    case N_expected:
    case N_variant:
        *align = 1;
        for (int i = 0; i < u->narg; i++)
            s = u->arg[i]->k == TY_VOID ? 1 : type_size(u->arg[i], &al), k = MAX(k, s), *align = MAX(*align, al);
        return (k + *align) / *align * *align;
    case N_atomic: return type_size(u->arg[0], align);
    case N_bitset: return (u->arg[0]->num + 63) / 64 * 8;
    case N_monostate:
    case N_less:
    case N_greater:
    case N_hash:
    case N_plus:
    case N_nullopt_t:
    case N_allocator: return *align = 1;
    case N_byte: return *align = 1;
    case N_uniform_int_distribution: s = u->narg ? type_size(u->arg[0], &al) : 4; return *align = (int)s, 2 * s;
    case N_uniform_real_distribution: s = u->narg ? type_size(u->arg[0], &al) : 8; return *align = (int)s, 2 * s;
    }
    return 8;
}

val std_make(struct type *t, val *a, int n, bool braces) {
    switch (t->name->id) {
    case N_string:
    case N_basic_string: return str_make(a, n);
    case N_string_view:
    case N_basic_string_view: {
        if (!n) return sview("", 0);
        struct piece p;
        text_arg(a, n, &p);
        return sview(p.s, (int)p.n);
    }
    case N_stringstream:
    case N_istringstream:
    case N_ostringstream:
    case N_ifstream:
    case N_ofstream:
    case N_fstream:
    case N_ostream:
    case N_istream:
    case N_iostream: return stream_make(t, a, n);
    }
    val r = coll_make(t, a, n, braces);
    if (r.t == T_TAGS) r = more_make(t, a, n, braces);
    if (r.t == T_TAGS) {
        struct str *o = str_room(80);
        for (int i = 0; i < n; i++) str_fmt(o, "%s%s", i ? ", " : "", type_str(cpp_type_of(a[i])));
        if (!n) bad_type("'std::%s' is not supported by Micro C++", type_str(t));
        bad_type("could not convert '%s' to '%s'", o->s, type_str(t));
    }
    return r;
}
