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
    fn blank_literal_contents_keeps_only_real_braces() {
        assert!(!blank_literal_contents(r#"f('}', "{{", R"({")", '\'', '{');"#).contains(['{', '}']));
        assert_eq!(blank_literal_contents("if (c == '}') {").matches('{').count(), 1);
        assert_eq!(blank_literal_contents("x = 1'000; }").matches('}').count(), 1);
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
}
