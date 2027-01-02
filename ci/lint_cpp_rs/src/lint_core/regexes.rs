fn regex_has_include() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\b__has_include\s*\(").unwrap())
}

fn regex_esp_arduino_include() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(
        r#"(?i)^\s*#\s*include\s*[<"]\s*(?:arduino\.h|wprogram\.h|hardwareserial\.h|stream\.h|wstring\.h|print\.h|usb\.h|usbcdc\.h|hwcdc\.h|platforms/arduino/io_arduino\.hpp)\s*[>"]"#
    ).unwrap())
}

fn regex_esp_arduino_probe() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(
        r#"(?i)\b(?:fl_has_include|__has_include)\s*\(\s*[<"]\s*(?:arduino\.h|wprogram\.h|hardwareserial\.h|stream\.h|wstring\.h|print\.h|usb\.h|usbcdc\.h|hwcdc\.h|platforms/arduino/io_arduino\.hpp)\s*[>"]"#
    ).unwrap())
}

fn regex_static_assert() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\bstatic_assert\s*\(").unwrap())
}

fn regex_using_namespace_fl() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\busing\s+namespace\s+fl\s*;").unwrap())
}

fn regex_string_literal() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r#""(?:[^"\\]|\\.)*"|'(?:[^'\\]|\\.)*'"#).unwrap())
}

fn regex_new_alloc() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\bnew\s+[A-Za-z_:]").unwrap())
}

fn regex_delete() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\bdelete\b").unwrap())
}

fn regex_malloc_family() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\b(malloc|calloc|realloc)\s*\(").unwrap())
}

fn regex_free() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\bfree\s*\(").unwrap())
}

fn regex_deleted_func() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"=\s*delete\s*[;{]").unwrap())
}

fn regex_deleted_func_eol() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"=\s*delete\s*$").unwrap())
}

fn regex_inline_func() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\w+\s*\([^)]*\)\s*\{").unwrap())
}

fn regex_template() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"^\s*template\s*<").unwrap())
}

fn regex_static_var() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| {
        Regex::new(r"\bstatic\s+(?:const\s+)?[\w:]+(?:<[^>]+>)?\s+\w+\s*[=({]").unwrap()
    })
}

fn regex_static_func() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"static\s+[\w:]+(?:<[^>]+>)?\s+\w+\s*\([^)]*\)\s*\{").unwrap())
}

fn regex_include_path() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r#"#include\s+"([^"]+)""#).unwrap())
}

fn regex_quoted_include_line() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r#"^\s*#\s*include\s+"([^"]+)""#).unwrap())
}

fn regex_builtin_memcpy() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\b__builtin_memcpy\s*\(").unwrap())
}

fn regex_weak_attribute() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"__attribute__\s*\(\s*\(\s*weak\s*\)\s*\)").unwrap())
}

fn regex_banned_namespace_fl_fl() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\bfl::fl\b").unwrap())
}

fn regex_cpp_include() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r#"#include\s+[<"]([^>"]+\.cpp)[>"]"#).unwrap())
}

fn regex_cpp_hpp_include() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r#"#\s*include\s+[<"]([^>"]+\.cpp\.hpp)[>"]"#).unwrap())
}

fn regex_include_any_path() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r#"^\s*#\s*include\s*[<"](.+?)[>"]"#).unwrap())
}

fn regex_iwyu_include() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r#"^\s*#include\s+[<"]([^>"]+)[>"](?:\s*//\s*(.*))?"#).unwrap())
}

fn regex_iwyu_begin() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"(?i)^\s*//\s*IWYU\s+pragma:\s*begin_keep").unwrap())
}

fn regex_iwyu_end() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"(?i)^\s*//\s*IWYU\s+pragma:\s*end_keep").unwrap())
}

fn regex_iwyu_keep_inline() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"(?i)IWYU\s+pragma:\s*keep").unwrap())
}

fn regex_impl_hpp_include() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r#"#\s*include\s+[<"]([^>"]+\.impl\.hpp)[>"]"#).unwrap())
}

fn regex_asm_js_macro() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\b(?:EM_JS|EM_ASYNC_JS|EM_ASM)\s*\(").unwrap())
}

fn regex_esp_rom_printf() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\besp_rom_printf\s*\(").unwrap())
}

fn regex_sleep_for() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\bsleep_for\s*\(").unwrap())
}

fn regex_thread_local() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\bthread_local\b").unwrap())
}

fn regex_span_data_size() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| {
        Regex::new(r"span<[^>]+>\s*\([^)]*\.data\(\)[^)]*\.size\(\)[^)]*\)").unwrap()
    })
}

fn regex_relative_include() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r#"^\s*#\s*include\s+[<"]([^>"]*\.\..*)[>"]"#).unwrap())
}

fn regex_fastled_h_include() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r#"^\s*#\s*include\s+[<"]FastLED\.h[>"]"#).unwrap())
}

fn regex_fastled_internal_define() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"^\s*#\s*define\s+FASTLED_INTERNAL").unwrap())
}

fn regex_arduino_macro() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\b(INPUT|OUTPUT|DEFAULT)\b").unwrap())
}

fn regex_arduino_scoped_enum() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"::\s*(?:INPUT|OUTPUT|DEFAULT)\b").unwrap())
}

fn regex_arduino_enum_member() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"^\s*(?:INPUT|OUTPUT|DEFAULT)\s*(?:=\s*\w+)?\s*[,}]").unwrap())
}

fn regex_arduino_preprocessor() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| {
        Regex::new(r"^\s*#\s*(?:define|undef|ifdef|ifndef|if|elif|pragma|error|include)\b").unwrap()
    })
}

fn regex_standard_attribute() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\[\[\s*([a-z_]+)\s*\]\]").unwrap())
}

fn regex_alignas() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\balignas\s*\(").unwrap())
}

fn regex_preprocessor_if_elif() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"^\s*#\s*(?:if|elif)\b").unwrap())
}

fn regex_preprocessor_conditional() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"^\s*#\s*(?:if|ifdef|ifndef|elif)\b").unwrap())
}

fn regex_preprocessor_include() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"^#\s*include\b").unwrap())
}

fn regex_namespace_declaration() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"^\s*(?:namespace\s+\w+|namespace\s*\{)").unwrap())
}

fn regex_bare_using_decl() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| {
        Regex::new(r"^\s*using\s+(?:namespace\s+\w+(?:::\w+)*|\w+(?:::\w+)+)\s*;").unwrap()
    })
}

fn regex_bare_using_suppress() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"(?i)//\s*ok(?:ay)?\s+bare\s+using").unwrap())
}

fn regex_named_namespace_open() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"^\s*namespace\s+\w+").unwrap())
}

fn regex_anon_namespace_open() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"^\s*namespace\s*\{").unwrap())
}

fn regex_extern_c_open() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r#"^\s*extern\s+"C""#).unwrap())
}

fn regex_local_scope_keyword() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"^\s*(?:class|struct|enum|union)\b").unwrap())
}

fn regex_preprocessor_line() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"^\s*#").unwrap())
}

fn regex_any_include() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r#"^\s*#\s*include\s*[<"].*[>"]"#).unwrap())
}

fn regex_banned_header_include() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r#"#include\s+[<"]([^>"]+)[>"]"#).unwrap())
}

fn regex_private_libcpp_header() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r#"#include\s+["<](__[^_][^">]*)[">]"#).unwrap())
}

fn regex_namespace_include_using() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"^\s*using\s+namespace\s+\w+\s*;").unwrap())
}

fn regex_namespace_include_open() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"^\s*namespace\s+\w+\s*\{").unwrap())
}

fn regex_namespace_include_directive() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"^\s*#\s*include").unwrap())
}

fn regex_named_enum() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\benum\s+([A-Za-z_]\w*)\s*[{:;]").unwrap())
}

fn regex_class_struct() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| {
        Regex::new(r"\b(?:class|struct)\s+(?:[A-Za-z_]\w*\s+)*[A-Za-z_]\w*").unwrap()
    })
}

fn regex_noexcept_class_def() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\b(?:class|struct)\s+(\w+)").unwrap())
}

fn regex_noexcept_suppress_special() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"(?i)//\s*(?:ok\s+no\s+FL_NO_EXCEPT|nolint)\b").unwrap())
}

fn regex_has_noexcept_special() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\b(?:FL_NO_EXCEPT|noexcept)\b").unwrap())
}

fn regex_has_destructor_noexcept_special() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| {
        Regex::new(r"\b(?:FL_NO_EXCEPT|FL_DTOR_NOEXCEPT|noexcept)\b").unwrap()
    })
}

fn regex_destructor_decl() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"~(\w+)\s*\(").unwrap())
}

fn regex_operator_assign_decl() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\boperator\s*=\s*\(").unwrap())
}

fn regex_member_trailing_underscore() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| {
        Regex::new(
            r"\b(?:const\s+)?(?:static\s+)?(?:volatile\s+)?(?:mutable\s+)?[\w:]+(?:<[^>]+>)?[\s*&]+\s*(\w{2,}_)\s*[;=,)]",
        )
        .unwrap()
    })
}

fn regex_member_m_underscore() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| {
        Regex::new(
            r"\b(?:const\s+)?(?:static\s+)?(?:volatile\s+)?(?:mutable\s+)?[\w:]+(?:<[^>]+>)?[\s*&]+\s*(m_\w+)\s*[;=,)]",
        )
        .unwrap()
    })
}

fn regex_test_main_definition() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| {
        Regex::new(r#"^\s*(?:(?:extern\s+"[^"]*"|extern|static|inline|FL_\w+)\s+)*(?:(?:(?:un)?signed\s+)?(?:int|void|auto|unsigned|signed)\s+)?main\s*\("#)
            .unwrap()
    })
}

fn regex_allow_test_main() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"//\s*allow-test-main\b(?:\s*:\s*(.*?))?\s*$").unwrap())
}

fn regex_allow_include_after_namespace() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"//\s*allow-include-after-namespace").unwrap())
}

fn regex_nolint() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"//\s*nolint").unwrap())
}

fn regex_namespace_fl_declaration() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\bnamespace\s+fl\s*\{").unwrap())
}

fn regex_namespace_platform_singular() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\bnamespace\s+platform\s*\{").unwrap())
}

fn regex_subdir_namespace_decl() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\bnamespace\s+([\w:]+)\s*\{").unwrap())
}

fn regex_using_namespace() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\busing\s+namespace\s+\w+(?:::\w+)*\s*;").unwrap())
}

fn regex_define_using_namespace() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"#define\s+\w+.*using\s+namespace").unwrap())
}

fn regex_force_use_namespace() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"#if\s+.*FORCE_USE_NAMESPACE").unwrap())
}

fn regex_fl_is_token() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\bFL_IS_\w+\b").unwrap())
}

fn regex_defined_fl_is() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"!?\s*defined\s*\(\s*FL_IS_\w+\s*\)").unwrap())
}

fn regex_singleton() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\bSingleton\s*<").unwrap())
}

fn regex_singleton_shared() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\bSingletonShared\b").unwrap())
}

fn regex_friend_class() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\bfriend\s+class\b").unwrap())
}

fn regex_numeric_limit_macro() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(&format!(r"\b({})\b", NUMERIC_LIMIT_MACROS.join("|"))).unwrap())
}

fn regex_platform_pragma() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| {
        Regex::new(r"^\s*#\s*pragma\s+(?:GCC\s+diagnostic|clang\s+diagnostic|warning\s*\()")
            .unwrap()
    })
}

fn regex_raw_pragma() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\b_Pragma\s*\(").unwrap())
}

fn regex_raw_alignas() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\balignas\s*\(").unwrap())
}

fn regex_raw_noexcept() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\bnoexcept\b").unwrap())
}

fn regex_define_fl_noexcept() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"#\s*define\s+FL_NO_EXCEPT\b").unwrap())
}

fn regex_noexcept_suppression() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"(?i)//\s*(?:ok\s+noexcept|nolint)\b").unwrap())
}

fn regex_std_usage() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"std::\w+").unwrap())
}

fn regex_serial_method() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\bSerial\.(\w+)\s*\(").unwrap())
}

fn regex_autoresearch_forbidden_runtime_output() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| {
        Regex::new(
            r"\b(?:FL_(?:PRINT|WARN|ERROR)[A-Z0-9_]*|Serial\.(?:print\w*|write|flush)|fl::(?:Serial\.(?:print\w*|write|flush)|print|println|printf|write(?:_bytes)?|flush|serial_(?:print\w*|write\w*|flush\w*)|serial(?:Print\w*|Write\w*|Flush\w*)))\s*\(",
        )
        .unwrap()
    })
}

fn regex_iram_function() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| {
        Regex::new(
            r"FL_IRAM[\s\n]+(?:static\s+)?(?:inline\s+)?(?:virtual\s+)?(?:const\s+)?(?:(\w+(?:\s*<[^>]+>)?)\s+)?(?:__attribute__\s*\([^)]*\)\s+)?([\w:]+)\s*\([^)]*\)(?:\s*(?:const|override|final))?[^{]*\{",
        )
        .unwrap()
    })
}

fn regex_iram_banned_macro() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\b(FL_WARN|FL_ERROR|FL_DBG|FL_ASSERT)\s*\(").unwrap())
}

fn regex_fl_log_macro() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\bFL_LOG_\w+\s*\(").unwrap())
}

fn regex_unit_test_macro_call() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\b([A-Z_]+)\s*\(").unwrap())
}

fn regex_deep_platform_header() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r#"(#include\s+"(platforms/[^/]+/[^"]+\.h[^"]*)")"#).unwrap())
}

fn regex_deep_platform_include() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| {
        Regex::new(r#"^\s*#\s*include\s+[<"]platforms/([^/"]+)/([^"]+)[">]"#).unwrap()
    })
}

// --- Patterns for the bare/legacy ports (FastLED #3297) ----------------------

fn regex_bare_digit_separator() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    // `\d'\d` — digit, apostrophe, digit. Won't match `'1'` (char literal
    // of one digit) because the trailing apostrophe isn't a digit. Won't
    // match `0x1ULL` or other suffixes. Catches the C++14 separator pattern
    // verbatim. See `BareDigitSeparatorChecker` for the comment / string
    // exclusion that wraps this regex.
    VALUE.get_or_init(|| Regex::new(r"\d'\d").unwrap())
}

fn regex_bare_noinline() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| {
        Regex::new(
            r"__attribute__\s*\(\s*\([^)]*\bnoinline\b[^)]*\)\s*\)|__declspec\s*\(\s*noinline\s*\)",
        )
        .unwrap()
    })
}

fn regex_bare_snprintf() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| {
        // \b excludes identifier-char prefixes; the manual
        // `printf_family_has_qualifier_prefix` adds `:` / `.` exclusion to
        // match the Python lookbehind `(?<![A-Za-z0-9_:.\b])`.
        Regex::new(r"\b(snprintf|sprintf|vsnprintf|vsprintf|fprintf|vfprintf|printf|vprintf)\s*\(")
            .unwrap()
    })
}

fn regex_bare_libm() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| {
        // Optional `::` is part of the match (mirrors Python `(?:::)?`).
        // `\b` excludes identifier-char prefixes; `libm_has_qualifier_prefix`
        // adds `:` exclusion to mirror Python lookbehind `(?<![A-Za-z0-9_:])`.
        const FUNCS: &str = concat!(
            // Trigonometry
            "sin|sinf|cos|cosf|tan|tanf|asin|asinf|acos|acosf|atan|atanf|atan2|atan2f|",
            // Power / log / exponential
            "sqrt|sqrtf|pow|powf|exp|expf|exp2|exp2f|log|logf|log10|log10f|log2|log2f|",
            // IEEE-754 manipulation
            "ldexp|ldexpf|frexp|frexpf|scalbn|scalbnf|",
            // Modulo / hypot / fabs / round
            "fmod|fmodf|hypot|hypotf|fabs|fabsf|lround|lroundf|round|roundf"
        );
        Regex::new(&format!(r"(?:::)?\b(?:{FUNCS})\s*\(")).unwrap()
    })
}

fn regex_fl_no_underscore() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\bFL_NO[A-Z][A-Z0-9_]*\b").unwrap())
}

fn regex_public_setter_decl() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| {
        Regex::new(concat!(
            r"^(?:(?:inline|static|virtual|explicit|constexpr|FL_NO_EXCEPT|FASTLED_FORCE_INLINE)\s+)*",
            r"(?:[\w:]+(?:<[^>]*>)?(?:\s*[*&])?\s+)+",
            r"(?P<name>(?:set|enable|disable|use)_[a-z][a-zA-Z0-9_]*)\s*\(",
        ))
        .unwrap()
    })
}

fn regex_public_settings_suppression() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"(?i)//\s*(?:nolint|ok\s+public_settings)\b").unwrap())
}

fn regex_named_namespace() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"^\s*namespace\s+(\w+)\s*\{").unwrap())
}

fn regex_anonymous_namespace() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"^\s*namespace\s*\{").unwrap())
}

fn regex_class_or_struct_keyword() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\b(class|struct)\b").unwrap())
}

fn regex_class_or_struct_forward_decl() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\b(class|struct)\b\s+\w+\s*;").unwrap())
}

fn regex_unity_build_hpp_include() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| {
        Regex::new(r#"(?m)^\s*#include\s+"([^"]+/_build\.cpp\.hpp)""#).unwrap()
    })
}

fn regex_unity_cpp_hpp_include() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r#"(?m)^\s*#include\s+"[^"]+\.cpp\.hpp""#).unwrap())
}

fn regex_unity_cpp_hpp_include_capture() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r#"(?m)^\s*#include\s+"([^"]+\.cpp\.hpp)""#).unwrap())
}

fn regex_unity_any_include() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r#"(?m)^\s*#include\s+"([^"]+)""#).unwrap())
}

fn regex_simple_identifier() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"^[a-zA-Z_]\w*$").unwrap())
}

fn regex_legacy_log_macro() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| {
        // Obsolete formatted spellings. The unsuffixed macros now accept both
        // stream expressions and printf-style argument lists.
        const MACROS: &[&str] = &[
            "FL_LOG_OBJECTFLED_ASYNC_MAIN_F", "FL_LOG_INTERRUPT_ASYNC_MAIN_F",
            "FL_LOG_PARLIO_ASYNC_MAIN_F", "FL_LOG_AUDIO_ASYNC_MAIN_F",
            "FL_LOG_FLEXIO_ASYNC_MAIN_F", "FL_LOG_SPI_ASYNC_MAIN_F",
            "FL_LOG_RMT_ASYNC_MAIN_F", "FL_LOG_OBJECTFLED_F",
            "FL_LOG_INTERRUPT_F", "FL_LOG_FLEXIO_F", "FL_LOG_PARLIO_F",
            "FL_LOG_AUDIO_F", "FL_LOG_ASYNC_F", "FL_WARN_F_EVERY",
            "FL_PRINT_F_EVERY", "FL_DBG_F_EVERY", "FL_WARN_F_ONCE",
            "FL_ERROR_F_IF", "FL_WARN_F_IF", "FL_DBG_F_IF",
            "FL_LOG_SPI_F", "FL_LOG_RMT_F", "FL_PRINT_F", "FL_ERROR_F",
            "FL_WARN_F", "FL_DBG_F",
        ];
        Regex::new(&format!(r"\b({})\s*\(", MACROS.join("|"))).unwrap()
    })
}

fn macro_prefix_directive() -> &'static Regex {
    static RE: OnceLock<Regex> = OnceLock::new();
    RE.get_or_init(|| Regex::new(r"^#\s*(?:define|undef|if|ifdef|ifndef|elif)\b").unwrap())
}

fn macro_prefix_name() -> &'static Regex {
    static RE: OnceLock<Regex> = OnceLock::new();
    RE.get_or_init(|| Regex::new(r"\bFASTLED_[A-Za-z0-9_]+\b").unwrap())
}

/// `name.data()` / `name->data()` -- captures the receiver identifier.
/// Used by the FastLED#3287 container-pointer checkers in
/// `checkers/container_ptr.rs`.
fn regex_container_data_call() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\b([A-Za-z_]\w*)\s*(?:\.|->)\s*data\s*\(\s*\)").unwrap())
}

/// Raw C array declaration (`int arr[] = {...};`, `u8 buf[8];`) -- captures
/// the leading type token and the declared name. Used by the FastLED#3287
/// container-pointer checkers to drop names that are ambiguous within a file.
fn regex_raw_array_declaration() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| {
        Regex::new(
            r"^\s*(?:const\s+|volatile\s+|static\s+|constexpr\s+|unsigned\s+|signed\s+)*([A-Za-z_]\w*(?:::[A-Za-z_]\w*)*)\s*[*&]?\s+([A-Za-z_]\w*)\s*\[[^\]]*\]\s*(?:=|;)",
        )
        .unwrap()
    })
}

/// Inner condition of a bare unbounded `while (...)` serial wait (#5680),
/// after outer balanced parentheses around the `while` condition have been
/// stripped. Matches only when the entire condition is `!Serial` /
/// `!fl::serial_ready()` (with optional balanced grouping parens around the
/// operand) and no timeout bound (`&&`, `<`, etc.).
fn regex_bare_serial_wait_cond() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| {
        Regex::new(
            r"^\s*!\s*(?:(?:fl|)::)?(?:Serial|fl_serial|serial_ready\s*\(\s*\))\s*$",
        )
        .unwrap()
    })
}

/// Start of a `while (` statement header.
fn regex_while_head() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"\bwhile\s*\(").unwrap())
}

/// Suppression marker for `ExampleSerialWaitChecker`: requires a reason after
/// `-` or `:` (e.g. `// ok serial-wait - interactive bench`).
fn regex_ok_serial_wait() -> &'static Regex {
    static VALUE: OnceLock<Regex> = OnceLock::new();
    VALUE.get_or_init(|| Regex::new(r"(?i)\bok\s+serial-wait\s*[-:]\s*\S").unwrap())
}

#[cfg(test)]
mod noexcept_special_regex_tests {
    use super::{regex_has_destructor_noexcept_special, regex_has_noexcept_special};

    #[test]
    fn destructor_only_marker_is_not_a_general_noexcept_marker() {
        assert!(regex_has_noexcept_special().is_match("Widget(Widget&&) FL_NO_EXCEPT;"));
        assert!(regex_has_noexcept_special().is_match("Widget(Widget&&) noexcept;"));
        assert!(!regex_has_noexcept_special().is_match("Widget(Widget&&) FL_DTOR_NOEXCEPT;"));

        let destructor_regex = regex_has_destructor_noexcept_special();
        assert!(destructor_regex.is_match("~Widget() FL_NO_EXCEPT;"));
        assert!(destructor_regex.is_match("~Widget() FL_DTOR_NOEXCEPT;"));
        assert!(destructor_regex.is_match("~Widget() noexcept;"));
        assert!(!destructor_regex.is_match("~Widget();"));
    }
}
