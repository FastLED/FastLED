// Scope-tracking checkers count braces. A brace inside a character or string
// literal is data; counting it shifted the tracked depth and made checkers
// misfire, which pushed authors to hide braces as '\x7d'.
#[cfg(test)]
mod brace_literal_tests {
    use super::*;

    fn hits(checker: &dyn FileContentChecker, path: &str, content: &str) -> Vec<usize> {
        checker
            .check_file_content(&FileContent {
                path: path.to_string(),
                content: content.to_string(),
                lines: content.lines().map(str::to_string).collect(),
            })
            .into_iter()
            .map(|(line, _)| line)
            .collect()
    }

    #[test]
    fn code_only_lines_keeps_only_real_braces() {
        let count = |line: &str, brace: char| code_only_lines(&[line.to_string()])[0].matches(brace).count();
        assert_eq!(count(r#"f('}', "{{", R"({")", '\'', '{');"#, '{'), 0);
        assert_eq!(count(r#"f('}', "{{", R"({")", '\'', '{');"#, '}'), 0);
        assert_eq!(count("if (c == '}') {", '{'), 1);
        assert_eq!(count("x = 1'000; }", '}'), 1);
    }

    #[test]
    fn singleton_elision_ignores_literal_braces() {
        let src = "namespace fl {\nclass W {\n    bool end() {\n        return put('}');\n    }\n    size_t mLen;\n};\n}\n";
        assert!(hits(&SingletonElisionChecker, "src/fl/x.cpp.hpp", src).is_empty());
        let global = "namespace fl {\nbool end() {\n    return put('{');\n}\nWidget sGlobal;\n}\n";
        assert_eq!(hits(&SingletonElisionChecker, "src/fl/x.cpp.hpp", global), vec![5]);
    }

    #[test]
    fn namespace_includes_ignores_literal_braces() {
        let src = "namespace fl {\nchar c = '{';\n}\n#include \"a.h\"\n";
        assert_eq!(hits(&NamespaceIncludesChecker, "src/fl/x.h", src), vec![4]);
        // These literals balance, but the first one popped the namespace early.
        let inside = "namespace fl {\nchar a = '}';\n#include \"a.h\"\nchar b = '{';\n}\n";
        assert!(hits(&NamespaceIncludesChecker, "src/fl/x.h", inside).is_empty());
    }

    #[test]
    fn static_in_header_ignores_literal_braces() {
        let src = "inline bool f(char c) {\n    return c == '{';\n}\nstatic int sCount = 0;\n";
        assert!(hits(&StaticInHeaderChecker, "src/fl/x.h", src).is_empty());
    }

    #[test]
    fn public_settings_ignores_literal_braces() {
        let src = "namespace fl {\ninline bool f(char c) {\n    return c == '{';\n}\nvoid set_zzz_probe(int v);\n}\n";
        assert_eq!(hits(&PublicSettingsPatternChecker, "src/fl/x.h", src), vec![5]);
    }

    #[test]
    fn enum_class_ignores_literal_braces() {
        let src = "class W {\n    bool end() {\n        return put('}');\n    }\n    enum Mode { A };\n};\n";
        assert!(hits(&EnumClassChecker, "src/fl/x.h", src).is_empty());
    }

    #[test]
    fn logging_in_iram_ignores_literal_braces() {
        let src = "void FL_IRAM isr() {\n    put('{');\n}\nvoid g() {\n    FL_WARN(\"x\");\n}\n}\n";
        assert!(hits(&LoggingInIramChecker, "src/fl/x.h", src).is_empty());
    }

    #[test]
    fn ctype_global_ignores_literal_braces() {
        let src = "namespace fl {\nbool end() {\n    return put('}');\n}\nsize_t n(const char* s) { return strlen(s); }\n}\n";
        let clean = src.replace("'}'", "'x'");
        let path = "src/fl/x.h";
        assert_eq!(hits(&CtypeGlobalChecker, path, src), hits(&CtypeGlobalChecker, path, &clean));
    }

    #[test]
    fn bare_using_ignores_literal_braces() {
        let src = "namespace fl {\nvoid f() {\n    put('}');\n    using fl::x;\n}\n}\n";
        assert!(hits(&BareUsingChecker, "src/fl/x.h", src).is_empty());
    }

    #[test]
    fn static_in_header_selects_functions_from_code_only() {
        let src = "inline int f() {\n    log(\"g() {\");\n    static int sCount = 0;\n    return sCount;\n}\n";
        assert_eq!(hits(&StaticInHeaderChecker, "src/fl/x.h", src), vec![3]);
    }

    #[test]
    fn enum_class_detects_classes_from_code_only() {
        let src = "const char* s = \"struct W {}\";\nnamespace fl {\nenum Mode { A };\n}\n";
        assert_eq!(hits(&EnumClassChecker, "src/fl/x.h", src), vec![3]);
        assert!(hits(&EnumClassChecker, "src/fl/x.h", "auto s = \"enum Mode { A };\";\n").is_empty());
    }

    #[test]
    fn ctype_global_detects_namespace_from_code_only() {
        let src = "const char* s = \"namespace fl {}\";\nsize_t n(const char* s) {\n    return strlen(s);\n}\n";
        assert_eq!(hits(&CtypeGlobalChecker, "src/fl/x.h", src), vec![3]);
    }

    #[test]
    fn character_literal_after_a_keyword_is_not_a_digit_separator() {
        assert_eq!(code_only_lines(&["case'a': break; }".to_string()]), ["case   : break; }"]);
        assert_eq!(code_only_lines(&["f(u8'a'); }".to_string()]), ["f(u8   ); }"]);
        for (code, masked) in [("v[0].a'b'; }", "v[0].a   ; }"), ("return'a'; }", "return   ; }"), ("s.e'a'; }", "s.e   ; }")] {
            assert_eq!(code_only_lines(&[code.to_string()]), [masked]);
        }
        for number in [
            "x = 1'000'000; }",
            "x = 0xA'b; }",
            "x = a+0b1'0; }",
            "x = .5'0; }",
            "x = 0x1.a'bp0; }",
            "x = 0x1.1'bp+1'0; }",
            "return.5'0; }",
            "return.5'0e1'0; }",
            "x = 1'0.0'1; }",
            "x = 1.e1'0; }",
            "x = y?.5'0:1'0; }",
            "x = 0x.a'bp1; }",
        ] {
            assert_eq!(code_only_lines(&[number.to_string()]), [number]);
        }
        let src = "class W {\n    void f(char c) {\n        switch (c) {\n        case'a': break; }\n    }\n};\nenum Mode { A };\n";
        assert_eq!(hits(&EnumClassChecker, "src/fl/x.h", src), vec![7]);
    }

    #[test]
    fn multi_line_raw_strings_do_not_shift_the_scope() {
        const RAW: &str = "    put(R\"js({\n  // it's \" /* \n})js\");\n";
        let path = "src/fl/x.h";
        let mut wrong = Vec::new();
        let mut check = |checker: &dyn FileContentChecker, src: &str, want: Vec<usize>| {
            let got = hits(checker, path, &src.replace("RAW\n", RAW));
            if got != want {
                wrong.push(format!("{}: {got:?} != {want:?}", checker.name()));
            }
        };
        check(&StaticInHeaderChecker, "inline int f(int v) {\nRAW\n    static int sCount = 0;\n}\n", vec![5]);
        check(&EnumClassChecker, "class W {\n    void f() {\nRAW\n    }\n    enum Mode { A };\n};\nenum Other { B };\n", vec![9]);
        check(&CtypeGlobalChecker, "namespace fl {\nvoid f() {\nRAW\n}\nsize_t n() { return strlen(0); }\n}\nsize_t m() { return strlen(0); }\n", vec![9]);
        check(&PublicSettingsPatternChecker, "namespace fl {\nvoid f() {\nRAW\n}\nvoid set_zzz_probe(int v);\n}\n", vec![7]);
        check(&NamespaceIncludesChecker, "namespace fl {\nvoid f() {\nRAW\n}\n}\n#include \"a.h\"\n", vec![8]);
        check(&SingletonElisionChecker, "namespace fl {\nclass W {\n    void f() {\nRAW\n    }\n    int mLen;\n};\nWidget sGlobal;\n}\n", vec![10]);
        check(&LoggingInIramChecker, "void FL_IRAM isr() {\nRAW\n    FL_WARN(\"x\");\n}\nvoid g() {\n    FL_WARN(\"x\");\n}\n", vec![5]);
        assert!(wrong.is_empty(), "{wrong:#?}");
    }

    #[test]
    fn comment_markers_inside_strings_do_not_open_a_comment() {
        let any = "    put(\"*/*\");\n    put(\"/*\");\n";
        let src = format!("class W {{\n{any}}};\nenum Mode {{ A }};\n");
        assert_eq!(hits(&EnumClassChecker, "src/fl/x.h", &src), vec![5]);
        let src = format!("namespace fl {{\nvoid f() {{\n{any}}}\nvoid set_zzz_probe(int v);\n}}\n");
        assert_eq!(hits(&PublicSettingsPatternChecker, "src/fl/x.h", &src), vec![6]);
        let src = format!("namespace fl {{\nvoid f() {{\n{any}}}\nWidget sGlobal;\n}}\n");
        assert_eq!(hits(&SingletonElisionChecker, "src/fl/x.cpp.hpp", &src), vec![6]);
    }

    #[test]
    fn singleton_elision_sees_globals_initialized_with_a_literal_brace() {
        let src = "namespace fl {\nchar sOpen = '{';\nchar sPlain = 'x';\n}\n";
        assert_eq!(hits(&SingletonElisionChecker, "src/fl/x.cpp.hpp", src), vec![2, 3]);
    }

    #[test]
    fn public_settings_reads_declarations_from_code_only() {
        let src = "namespace fl {\nconst char* s = R\"(\nvoid set_zzz_probe(int v);\n)\";\n}\n";
        assert!(hits(&PublicSettingsPatternChecker, "src/fl/x.h", src).is_empty());
    }
}
