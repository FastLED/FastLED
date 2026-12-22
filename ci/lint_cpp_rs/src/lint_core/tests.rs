#[cfg(test)]
mod tests {
    use super::*;

    fn file(path: &str, content: &str) -> FileContent {
        FileContent {
            path: normalize_path(path),
            content: content.to_string(),
            lines: content.lines().map(str::to_string).collect(),
        }
    }

    #[test]
    fn bare_serial_wait() {
        let path = "examples/Remote/Remote.ino";
        let input = file(path, r#"while (!Serial);
while (!Serial) {}
while (!fl::serial_ready()) { delay(1); }
while (!Serial && millis() < 3000) {}
fl::serial_wait(2000);
// while (!Serial);
puts("while (!Serial);");
while (!Serial); // ok serial-wait - dedicated serial console
while (!Serial); // ok serial-wait -
while (
    !::Serial) {}
"#);
        let lines: Vec<_> = ExampleSerialChecker
            .check_file_content(&input)
            .into_iter()
            .map(|(line, _)| line)
            .collect();
        assert_eq!(lines, vec![1, 2, 3, 9, 10]);
        assert!(ExampleSerialChecker.should_process_file(path, Path::new(".")));
    }

    fn test_main_lines(content: &str) -> Vec<usize> {
        TestMainChecker
            .check_file_content(&file("tests/unit/fl/x.cpp", content))
            .into_iter()
            .map(|(line, _)| line)
            .collect()
    }

    #[test]
    fn test_main_flags_definitions() {
        assert_eq!(test_main_lines("int main() {}\n"), vec![1]);
        assert_eq!(test_main_lines("\nint main(int argc, char** argv) {\n"), vec![2]);
        assert_eq!(test_main_lines("int\nmain() {}\n"), vec![2]);
        assert_eq!(test_main_lines("#else\nvoid main(void) {\n#endif\n"), vec![2]);
        assert_eq!(test_main_lines("static int\nmain() {}\n"), vec![2]);
        assert_eq!(test_main_lines("int __attribute__((used))\nmain() {}\n"), vec![2]);
        assert_eq!(test_main_lines("unsigned main() {}\n"), vec![1]);
        assert_eq!(test_main_lines("extern int main() {}\n"), vec![1]);
        assert_eq!(test_main_lines("signed int main() {}\n"), vec![1]);
        assert_eq!(test_main_lines("int main\n() { return 0; }\n"), vec![1]);
        assert_eq!(test_main_lines("const char* s = \"a\\\nb\";\nint main() {}\n"), vec![3]);
        assert_eq!(test_main_lines("int main() { return run();\n}\n"), vec![1]);
    }

    #[test]
    fn test_main_escape_hatch_requires_reason_and_adjacency() {
        assert!(test_main_lines("int main() {} // allow-test-main: probe\n").is_empty());
        assert!(test_main_lines("// allow-test-main: probe\nint main() {}\n").is_empty());
        assert_eq!(test_main_lines("// allow-test-main:\nint main() {}\n"), vec![1]);
        assert_eq!(test_main_lines("// allow-test-main\nint main() {}\n"), vec![1]);
        assert_eq!(test_main_lines("// allow-test-main: x\n\nint main() {}\n"), vec![1, 3]);
        assert_eq!(test_main_lines("// allow-test-main: x\nint y;\n"), vec![1]);
        assert_eq!(test_main_lines("/* // allow-test-main: x */\nint main() {}\n"), vec![2]);
        assert_eq!(test_main_lines("const char* s = \"// allow-test-main: x\";\nint main() {}\n"), vec![2]);
    }

    #[test]
    fn test_main_ignores_non_definitions() {
        for src in [
            "// int main() {}\n",
            "/*\nint main() {}\n*/\n",
            "const char* s = \"int main() {\";\n",
            "const char* s = R\"(\nint main() {}\n)\";\n",
            "int fl_main(int argc) {}\n",
            "int run_main() {}\n",
            "int (*main)(int);\n",
            "int main();\n",
            "int x = Foo::main(1);\n",
            "main();\n",
        ] {
            assert!(test_main_lines(src).is_empty(), "{src}");
        }
    }

    #[test]
    fn test_main_scope() {
        let root = Path::new(".");
        assert!(TestMainChecker.should_process_file("tests/unit/fl/log/x.cpp", root));
        assert!(!TestMainChecker.should_process_file("tests/profile/audio/x.cpp", root));
        assert!(!TestMainChecker.should_process_file("src/fl/x.cpp", root));
    }

    #[test]
    fn raw_alignas_flags_code_but_not_macros_or_comments() {
        let checker = RawAlignasChecker;
        let src = file(
            "src/fl/x.cpp.hpp",
            "alignas(16) fl::u8 buf[64];\n\
             FL_ALIGN_MAX fl::u8 ok[64];\n\
             // alignas(8) in a comment\n\
             /* alignas(4) */\n\
             struct alignas (8) S {};\n\
             alignas(4) int k; // ok alignas: test fixture\n\
             alignas(16) char dma[64]; /* dma */\n\
             alignas(8) int x; /* start of block\n\
             alignas(2) still in comment */ int y;\n\
             const char* s = \"alignas(2)\";\n\
             alignas(16) int v; /* // ok alignas */\n\
             alignas(16) int w; const char* t = \"// ok alignas\";\n\
             /* x */ alignas(16) char b[8];\n",
        );
        let lines: Vec<usize> = checker
            .check_file_content(&src)
            .into_iter()
            .map(|(line, _)| line)
            .collect();
        assert_eq!(lines, vec![1, 5, 7, 8, 11, 12, 13]);
    }

    #[test]
    fn raw_alignas_skips_align_header_and_non_src() {
        let checker = RawAlignasChecker;
        let root = Path::new("/repo");
        assert!(!checker.should_process_file("/repo/src/fl/stl/align.h", root));
        assert!(!checker.should_process_file("/repo/tests/unit/fl/x.cpp", root));
        assert!(checker.should_process_file("/repo/src/fl/stl/vector.h", root));
    }

    #[test]
    fn tests_relative_path_looks_past_the_tier_directory() {
        // Path checks mirror src/, which has no tier directory (#5374).
        assert_eq!(
            tests_relative_path("tests/unit/fl/stl/vector.cpp").as_deref(),
            Some("fl/stl/vector.cpp")
        );
        assert_eq!(
            tests_relative_path("/repo/tests/integration/misc/table.cpp").as_deref(),
            Some("misc/table.cpp")
        );
        assert_eq!(
            tests_relative_path("/repo/tests/profile/audio/x.cpp").as_deref(),
            Some("profile/audio/x.cpp")
        );
        assert_eq!(tests_relative_path("src/fl/x.h"), None);
    }

    fn legal_header(last_updated: &str, holders: &[&str]) -> String {
        let holders_yaml = if holders.is_empty() {
            "//   holders: []".to_string()
        } else {
            let holder_lines = holders
                .iter()
                .map(|name| {
                    format!(
                        "//     - {{name: {name}, years: {{first: 2020, last: 2026}}}}"
                    )
                })
                .collect::<Vec<_>>()
                .join("\n");
            format!("//   holders:\n{holder_lines}")
        };
        format!(
            "// FASTLED-FILE-LEGAL-BEGIN\n\
// schema: fastled-file-legal/v1\n\
// copyright:\n\
{holders_yaml}\n\
// license:\n\
//   spdx_identifier: MIT\n\
//   notice: |-\n\
//     Distributed under the MIT License.\n\
//     See LICENSE for details.\n\
// audit:\n\
//   created: 2020-01-02\n\
//   last_updated: {last_updated}\n\
//   recheck_after_days: 365\n\
//   body_blake3: {}\n\
// FASTLED-FILE-LEGAL-END\n"
            , blake3::hash(b"").to_hex()
        )
    }

    #[test]
    fn file_legal_requires_header_for_owned_src_but_not_third_party() {
        let checker = FileLegalChecker::for_date("2026-08-25").unwrap();
        assert!(!checker.should_process_file("src/fl/example.h", Path::new(".")));
        assert!(!checker.should_process_file("src/third_party/example.h", Path::new(".")));
        assert!(!checker.should_process_file("tests/example.cpp", Path::new(".")));
        let hits = checker.check_file_content(&file("src/fl/example.h", "#pragma once\n"));
        assert_eq!(hits.len(), 1);
        assert!(hits[0].1.contains("missing FASTLED-FILE-LEGAL block"));
    }

    #[test]
    fn file_legal_accepts_current_mit_yaml_block() {
        let checker = FileLegalChecker::for_date("2026-08-25").unwrap();
        let content = format!("{}#pragma once\n", legal_header("2026-08-25", &["Zach Vorhies"]));
        assert!(checker
            .check_file_content(&file("src/fl/example.h", &content))
            .is_empty());

        let bom_content = format!("\u{feff}{}", legal_header("2026-08-25", &["Zach Vorhies"]));
        assert!(checker
            .check_file_content(&file("src/fl/example.h", &bom_content))
            .is_empty());

        let misplaced_bom = format!("{}\u{feff}#pragma once\n", legal_header("2026-08-25", &["Zach Vorhies"]));
        let hits = checker.check_file_content(&file("src/fl/example.h", &misplaced_bom));
        assert!(hits.iter().any(|hit| hit.1.contains("BOM")));
    }

    #[test]
    fn file_legal_requires_zach_and_current_policy_license() {
        let checker = FileLegalChecker::for_date("2026-08-25").unwrap();
        let missing_owner = legal_header("2026-08-25", &[]);
        let hits = checker.check_file_content(&file("src/fl/example.h", &missing_owner));
        assert!(hits.iter().any(|hit| hit.1.contains("copyright holders")));

        let wrong_license = legal_header("2026-08-25", &["Zach Vorhies"])
            .replace("spdx_identifier: MIT", "spdx_identifier: Apache-2.0");
        let hits = checker.check_file_content(&file("src/fl/example.h", &wrong_license));
        assert!(hits.iter().any(|hit| hit.1.contains("license")));

        let bot_holder = legal_header("2026-08-25", &["Cursor Agent", "Zach Vorhies"]);
        let hits = checker.check_file_content(&file("src/fl/example.h", &bot_holder));
        assert!(hits
            .iter()
            .any(|hit| hit.1.contains("automation identity")));
    }

    #[test]
    fn file_legal_rejects_email_holders_but_excludes_third_party() {
        let checker = FileLegalChecker::for_date("2026-08-25").unwrap();
        let separator = char::from(64);
        let email_name = format!("contributor{separator}ignored");
        let content = legal_header("2026-08-25", &[&email_name, "Zach Vorhies"]);
        let hits = checker.check_file_content(&file("src/fl/example.h", &content));
        assert!(hits.iter().any(|hit| hit.1.contains("email addresses")));
        assert!(!checker.should_process_file("src/third_party/example.h", Path::new(".")));
    }

    #[test]
    fn file_legal_rechecks_only_after_policy_delta() {
        let checker = FileLegalChecker::for_date("2026-08-25").unwrap();
        let fresh = legal_header("2025-08-25", &["Zach Vorhies"]);
        assert!(checker
            .check_file_content(&file("src/fl/example.h", &fresh))
            .is_empty());

        let stale = legal_header("2025-08-24", &["Zach Vorhies"]);
        assert!(checker
            .check_file_content(&file("src/fl/example.h", &stale))
            .is_empty());

        let stale_changed = format!("{stale}#pragma once\n");
        let hits = checker.check_file_content(&file("src/fl/example.h", &stale_changed));
        assert!(hits.iter().any(|hit| hit.1.contains("legal notice audit expired")));
    }

    #[test]
    fn file_legal_rejects_duplicate_or_noncanonical_blocks() {
        let checker = FileLegalChecker::for_date("2026-08-25").unwrap();
        let header = legal_header("2026-08-25", &["Zach Vorhies"]);
        let duplicate = format!("{header}{header}");
        let hits = checker.check_file_content(&file("src/fl/example.h", &duplicate));
        assert!(hits.iter().any(|hit| hit.1.contains("exactly one")));

        let malformed = header.replace("// schema:", "/* schema:");
        let hits = checker.check_file_content(&file("src/fl/example.h", &malformed));
        assert!(hits.iter().any(|hit| hit.1.contains("line-comment YAML")));
    }

    #[test]
    fn file_legal_normalizes_zackees_and_appends_zach_last() {
        let policy = file_legal_policy().unwrap();
        let mut history = FileLegalHistory {
            created: "2020-01-02".to_string(),
            authors: Vec::new(),
        };
        history.touch("Zackees", "2021-02-03", policy);
        history.touch("Another Contributor", "2022-04-05", policy);
        history.touch("zackees", "2026-06-07", policy);
        let rendered = render_file_legal_header(
            &history,
            "2026-08-25",
            policy,
            blake3::hash(b"").to_hex().as_ref(),
        );
        assert_eq!(rendered.matches("name: \"Zach Vorhies\"").count(), 1);
        assert!(rendered.find("Another Contributor").unwrap() < rendered.find("Zach Vorhies").unwrap());
        assert!(rendered.contains("years: {first: 2021, last: 2026}"));
    }

    #[test]
    fn help_parse_exits_without_listing_checkers() {
        let config = CliConfig::parse(vec!["--help".to_string()]).unwrap();
        assert!(config.show_help);
        assert!(!config.list_checkers);
    }

    #[test]
    fn explicit_missing_input_is_an_error() {
        let input =
            std::env::temp_dir().join(format!("fastled_lint_missing_input_{}", std::process::id()));
        let error = collect_input_files(Path::new("."), &[path_to_string(&input)])
            .unwrap_err()
            .to_string();
        assert!(error.contains("input path not found"));
    }

    #[test]
    fn unmatched_input_pattern_is_an_error() {
        let temp_dir = normalize_path(&path_to_string(&std::env::temp_dir()));
        let input = format!(
            "{temp_dir}/fastled_lint_missing_pattern_{}/*.h",
            std::process::id()
        );
        let error = collect_input_files(Path::new("."), &[input])
            .unwrap_err()
            .to_string();
        assert!(error.contains("input pattern matched no files"));
    }

    #[test]
    fn banned_macros_ignores_string_literals() {
        let checker = BannedMacrosChecker;
        let result = checker.check_file_content(&file(
            "src/fl/example.h",
            "FL_WARN(\"use static_assert elsewhere\");",
        ));
        assert!(result.is_empty());
    }

    #[test]
    fn macro_prefix_rejects_new_fastled_name() {
        let checker = MacroPrefixChecker { amnesty: "" };
        let hits = checker.check_file_content(&file(
            "src/fl/example.h",
            "#define FASTLED_NEW_INTERNAL_SETTING 1\n",
        ));
        assert_eq!(hits.len(), 1);
        assert!(hits[0].1.contains("must use the FL_ prefix"));
    }

    #[test]
    fn macro_prefix_accepts_fl_name() {
        let checker = MacroPrefixChecker { amnesty: "" };
        let hits = checker.check_file_content(&file(
            "src/fl/example.h",
            "#define FL_NEW_INTERNAL_SETTING 1\n",
        ));
        assert!(hits.is_empty());
    }

    #[test]
    fn macro_prefix_accepts_explicitly_amnestied_name() {
        let checker = MacroPrefixChecker {
            amnesty: "FASTLED_LEGACY_PUBLIC_SETTING\n",
        };
        let hits = checker.check_file_content(&file(
            "src/fl/example.h",
            "#if FASTLED_LEGACY_PUBLIC_SETTING\n#endif\n",
        ));
        assert!(hits.is_empty());
    }

    #[test]
    fn macro_prefix_removing_amnesty_exposes_violation() {
        let checker = MacroPrefixChecker { amnesty: "" };
        let hits = checker.check_file_content(&file(
            "src/fl/example.h",
            "#if defined(FASTLED_LEGACY_PUBLIC_SETTING)\n#endif\n",
        ));
        assert_eq!(hits.len(), 1);
        assert!(hits[0].1.contains("FASTLED_LEGACY_PUBLIC_SETTING"));
    }

    #[test]
    fn macro_prefix_ignores_line_comments_and_multiline_raw_strings() {
        let checker = MacroPrefixChecker { amnesty: "" };
        let hits = checker.check_file_content(&file(
            "src/fl/example.h",
            "#if 1 // FASTLED_COMMENT_ONLY\n\
             constexpr auto text = R\"tag(\n\
             #define FASTLED_RAW_STRING_ONLY 1\n\
             )tag\";\n",
        ));
        assert!(hits.is_empty());
    }

    #[test]
    fn macro_prefix_detects_name_on_continued_directive() {
        let checker = MacroPrefixChecker { amnesty: "" };
        let hits = checker.check_file_content(&file(
            "src/fl/example.h",
            "#if defined( \\\n                 FASTLED_CONTINUED_SETTING)\n\
             #endif\n",
        ));
        assert_eq!(hits.len(), 1);
        assert!(hits[0].1.contains("FASTLED_CONTINUED_SETTING"));
    }

    #[test]
    fn macro_prefix_splices_before_masking_continued_string() {
        let checker = MacroPrefixChecker { amnesty: "" };
        let hits = checker.check_file_content(&file(
            "src/fl/example.h",
            "#define BANNER \"abc\\\n\
             def\" \\\n                 FASTLED_AFTER_CONTINUED_STRING\n",
        ));
        assert_eq!(hits.len(), 1);
        assert!(hits[0].1.contains("FASTLED_AFTER_CONTINUED_STRING"));
    }

    #[test]
    fn macro_prefix_only_scans_project_root_src() {
        let checker = MacroPrefixChecker::production();
        let root = Path::new("/repo");
        assert!(checker.should_process_file("/repo/src/fl/example.h", root));
        assert!(checker.should_process_file("/repo/src/fl/example.c", root));
        assert!(checker.should_process_file("/repo/src/fl/example.s", root));
        assert!(checker.should_process_file("/repo/src/fl/example.S", root));
        assert!(!checker.should_process_file("/repo/src/third_party/vendor.h", root));
        assert!(!checker.should_process_file("/repo/src/third_party/vendor.S", root));
        assert!(!checker.should_process_file("/repo/examples/Demo/src/helper.cpp", root));
        assert!(!checker.should_process_file("/repo/tests/fixture/src/main.cpp", root));
    }

    #[test]
    fn autoresearch_runtime_output_flags_direct_logging_and_serial_prints() {
        let checker = AutoResearchRuntimeOutputChecker;
        let result = checker.check_file_content(&file(
            "examples/AutoResearch/AutoResearch.ino",
            "FL_WARN(\"boot chatter\");\nFL_WARN_F_ONCE(\"boot chatter\");\nFL_WARN_LIT(\"boot chatter\");\nFL_PRINT_EVERY(1000, \"tick\");\nFL_PRINT_F(\"tick\");\nFL_PRINTLN(\"tick\");\nFL_ERROR(\"boot failure\");\nSerial.println(\"not rpc\");\nSerial.printf(\"not rpc\");\nSerial.printHex(\"not rpc\");\nfl::println(\"nope\");\nfl::write_bytes(bytes, len);\nfl::Serial.println(\"nope\");\nfl::Serial.printHex(\"nope\");\nfl::serial_print(\"nope\");\nfl::serial_println(\"nope\");\nfl::serial_printf(\"nope\");\nfl::serial_write(bytes, len);\nfl::serialPrintln(\"nope\");\nfl::serialWrite(bytes, len);\n",
        ));
        assert_eq!(result.len(), 20);
    }

    #[test]
    fn autoresearch_runtime_output_allows_serial_setup_helpers() {
        let checker = AutoResearchRuntimeOutputChecker;
        let result = checker.check_file_content(&file(
            "examples/AutoResearch/AutoResearch.ino",
            "fl::serial_begin(115200);\nwhile (!fl::serial_ready()) {}\n",
        ));
        assert!(result.is_empty());
    }

    #[test]
    fn autoresearch_runtime_output_marker_scope_can_protect_driver_cpp_hpp() {
        let checker = AutoResearchRuntimeOutputChecker;
        let path = "src/platforms/arm/teensy/teensy4_common/example.cpp.hpp";
        assert!(checker.should_process_file(path, Path::new(".")));
        let result = checker.check_file_content(&file(
            path,
            "// autoresearch-runtime-output-lint: begin\n\
FL_WARN(\"driver chatter\");\n\
FL_PRINT(\"driver chatter\");\n\
Serial.printX(\"driver chatter\");\n\
fl::serialPrintln(\"driver chatter\");\n\
fl::serial_write(bytes, len);\n\
// autoresearch-runtime-output-lint: end\n",
        ));
        assert_eq!(result.len(), 5);
    }

    #[test]
    fn autoresearch_runtime_output_ignores_unmarked_non_autoresearch_files() {
        let checker = AutoResearchRuntimeOutputChecker;
        let result = checker.check_file_content(&file(
            "src/platforms/arm/teensy/teensy4_common/example.cpp.hpp",
            "FL_WARN(\"allowed outside an explicit protected span\");\n",
        ));
        assert!(result.is_empty());
    }

    #[test]
    fn autoresearch_runtime_output_allows_rpc_serial_boundary_only() {
        let checker = AutoResearchRuntimeOutputChecker;
        let result = checker.check_file_content(&file(
            "examples/AutoResearch/AutoResearchRemote.cpp",
            "Serial.println(formatted.c_str());  // ok autoresearch rpc serial - RPC response boundary\n",
        ));
        assert!(result.is_empty());
    }

    #[test]
    fn autoresearch_runtime_output_scope_is_limited() {
        let checker = AutoResearchRuntimeOutputChecker;
        assert!(checker.should_process_file(
            "examples/AutoResearch/AutoResearchRemotePinMethods.cpp",
            Path::new(".")
        ));
        assert!(checker.should_process_file(
            "examples/AutoResearch/AutoResearchTest.cpp",
            Path::new(".")
        ));
        assert!(checker
            .check_file_content(&file(
                "examples/AutoResearch/AutoResearchTest.cpp",
                "FL_WARN(\"diagnostic-only path\");\n",
            ))
            .is_empty());
    }

    #[test]
    fn autoresearch_runtime_output_marker_scope_flags_test_time_sections() {
        let checker = AutoResearchRuntimeOutputChecker;
        let result = checker.check_file_content(&file(
            "examples/AutoResearch/AutoResearchTest.cpp",
            "FL_WARN(\"legacy diagnostic outside guarded section\");\n\
// autoresearch-runtime-output-lint: begin\n\
FL_WARN(\"test-time chatter\");\n\
Serial.println(\"test-time chatter\");\n\
fl::serial_println(\"test-time chatter\");\n\
// autoresearch-runtime-output-lint: end\n\
FL_WARN(\"legacy diagnostic outside guarded section\");\n",
        ));
        assert_eq!(result.len(), 3);
    }

    #[test]
    fn autoresearch_runtime_output_marker_scope_restores_always_checked_files() {
        let checker = AutoResearchRuntimeOutputChecker;
        let result = checker.check_file_content(&file(
            "examples/AutoResearch/AutoResearchRemoteRunSingleTest.cpp",
            "// autoresearch-runtime-output-lint: end\n\
FL_WARN(\"still checked because remote files are always guarded\");\n",
        ));
        assert_eq!(result.len(), 1);
    }

    #[test]
    fn autoresearch_runtime_output_ignores_strings_and_comments() {
        let checker = AutoResearchRuntimeOutputChecker;
        let result = checker.check_file_content(&file(
            "examples/AutoResearch/AutoResearch.ino",
            "// FL_WARN(\"comment\")\nconst char* s = \"Serial.println\";\n",
        ));
        assert!(result.is_empty());
    }

    #[test]
    fn bare_allocation_rejects_malloc_but_not_fl_malloc() {
        let checker = BareAllocationChecker;
        assert_eq!(
            checker
                .check_file_content(&file("src/fl/example.h", "void* p = malloc(4);"))
                .len(),
            1
        );
        assert!(checker
            .check_file_content(&file("src/fl/example.h", "void* p = fl::malloc(4);"))
            .is_empty());
    }

    #[test]
    fn static_in_header_allows_template_static() {
        let checker = StaticInHeaderChecker;
        let content =
            "template<typename T>\nT& get() {\n    static T instance;\n    return instance;\n}";
        assert!(checker
            .check_file_content(&file("src/fl/example.h", content))
            .is_empty());
    }

    #[test]
    fn rust_lint_source_files_stay_under_one_thousand_lines() {
        fn visit(path: &Path, oversized: &mut Vec<(PathBuf, usize)>) {
            for entry in std::fs::read_dir(path).unwrap() {
                let entry = entry.unwrap();
                let path = entry.path();
                if path.is_dir() {
                    visit(&path, oversized);
                    continue;
                }
                if path.extension().and_then(|ext| ext.to_str()) != Some("rs") {
                    continue;
                }
                let line_count = std::fs::read_to_string(&path).unwrap().lines().count();
                if line_count >= 1_000 {
                    oversized.push((path, line_count));
                }
            }
        }

        let src = Path::new(env!("CARGO_MANIFEST_DIR")).join("src");
        let mut oversized = Vec::new();
        visit(&src, &mut oversized);
        assert!(
            oversized.is_empty(),
            "Rust C++ linter source files must stay under 1,000 lines: {oversized:?}"
        );
    }

    #[test]
    fn selected_checker_filter_keeps_registry_targeted() {
        let selected = HashSet::from(["bare_allocation".to_string()]);
        let checkers = create_checkers(Some(&selected)).unwrap();
        let names: Vec<&str> = checkers.iter().map(|checker| checker.name()).collect();
        assert_eq!(names, vec!["BareAllocationChecker"]);
    }

    #[test]
    fn em_asm_without_clang_format_off_in_wasm_triggers_violation() {
        let checker = EmAsmClangFormatChecker;
        let project_root = std::env::current_dir().unwrap();
        let project_root = project_root
            .ancestors()
            .find(|candidate| candidate.join("src").join("platforms").join("wasm").exists())
            .map(|path| path.to_path_buf())
            .unwrap_or(project_root);
        let path = project_root
            .join("src")
            .join("platforms")
            .join("wasm")
            .join("synthetic_em_asm_test.cpp");
        let path_str = normalize_path(&path.to_string_lossy());
        let content = "#include <emscripten.h>\nvoid foo() {\n    EM_ASM_({ console.log($0); }, 42);\n}\n";

        assert!(checker.should_process_file(&path_str, &project_root));
        let violations = checker.check_file_content(&file(&path_str, content));
        assert_eq!(violations.len(), 1);
        assert_eq!(violations[0].0, 1);
        assert!(violations[0].1.contains("Missing clang-format off"));
    }

    #[test]
    fn em_asm_with_clang_format_off_in_wasm_passes() {
        let checker = EmAsmClangFormatChecker;
        let project_root = std::env::current_dir().unwrap();
        let project_root = project_root
            .ancestors()
            .find(|candidate| candidate.join("src").join("platforms").join("wasm").exists())
            .map(|path| path.to_path_buf())
            .unwrap_or(project_root);
        let path = project_root
            .join("src")
            .join("platforms")
            .join("wasm")
            .join("synthetic_em_asm_test.cpp");
        let path_str = normalize_path(&path.to_string_lossy());
        let content = "// clang-format off\n#include <emscripten.h>\nvoid foo() {\n    EM_ASM_({ console.log($0); }, 42);\n}\n";

        assert!(checker.should_process_file(&path_str, &project_root));
        let violations = checker.check_file_content(&file(&path_str, content));
        assert!(violations.is_empty());
    }

    #[test]
    fn em_asm_outside_wasm_scope_is_ignored() {
        let checker = EmAsmClangFormatChecker;
        let project_root = std::env::current_dir().unwrap();
        let project_root = project_root
            .ancestors()
            .find(|candidate| candidate.join("src").join("fl").exists())
            .map(|path| path.to_path_buf())
            .unwrap_or(project_root);
        let path = project_root
            .join("src")
            .join("fl")
            .join("synthetic_em_asm_test.cpp");
        let path_str = normalize_path(&path.to_string_lossy());
        let content = "void foo() {\n    EM_ASM_({ console.log($0); }, 42);\n}\n";

        // Out of scope: should_process_file must reject src/fl/* paths even
        // though the file contains EM_ASM_ without a clang-format-off marker.
        assert!(!checker.should_process_file(&path_str, &project_root));
        // Defensive: even if a caller invoked check_file_content directly, the
        // checker would still report the violation — guard scoping is enforced
        // by should_process_file alone, which is the contract we just verified.
        assert_eq!(
            checker
                .check_file_content(&file(&path_str, content))
                .len(),
            1
        );
    }

    #[test]
    fn bare_digit_separator_flags_cpp14_literal() {
        let checker = BareDigitSeparatorChecker;
        let project_root = std::env::current_dir().unwrap();
        let path_str = normalize_path("src/fl/synthetic.cpp");
        let content = "u32 x = 999'999'999ULL;\n";
        let violations = checker.check_file_content(&file(&path_str, content));
        assert_eq!(violations.len(), 1);
        assert_eq!(violations[0].0, 1);
        assert!(violations[0].1.contains("digit separator"));
        let _ = project_root; // touch to keep the binding live
    }

    #[test]
    fn bare_digit_separator_skips_comments() {
        let checker = BareDigitSeparatorChecker;
        let path_str = normalize_path("src/fl/synthetic.cpp");
        // Single-line `//` comment + doxygen `///<` comment + block comment all
        // mention `999'999'999` as documentation — none should fire.
        let content = "// Using: (ns * hz + 999'999'999) / 1'000'000'000\n\
                       u32 y = 0; ///< base 80'000'000 Hz\n\
                       /* documenting 9'9 */ u32 z = 1;\n";
        let violations = checker.check_file_content(&file(&path_str, content));
        assert!(violations.is_empty(), "comments must not trigger: {violations:?}");
    }

    #[test]
    fn bare_digit_separator_skips_string_literals_and_suppression() {
        let checker = BareDigitSeparatorChecker;
        let path_str = normalize_path("src/fl/synthetic.cpp");
        // 1) `"don't 9'9"` is inside a string literal — must not fire.
        // 2) Trailing `// ok digit-separator` opts a line out explicitly.
        let content = "const char* s = \"don't 9'9\";\n\
                       u32 q = 1'234ULL; // ok digit-separator\n";
        let violations = checker.check_file_content(&file(&path_str, content));
        assert!(violations.is_empty(), "string + suppression must pass: {violations:?}");
    }

    #[test]
    fn strip_string_literals_keeps_code_after_digit_separator() {
        // `0xCAFE'BEEF` is a C++14 digit separator, not a char
        // literal. Everything after it must survive so downstream checkers
        // still see the rest of the line.
        let code = "u32 v = 0xCAFE'BEEF; thread_local int t;";
        assert_eq!(strip_string_literals(code), code);
    }

    #[test]
    fn strip_string_literals_still_blanks_char_literals() {
        assert_eq!(
            strip_string_literals("char c = 'a';"),
            "char c = ' ';"
        );
    }

    #[test]
    fn thread_local_still_flagged_after_digit_separator() {
        // Regression: a digit separator earlier on the line used to mask the
        // remainder of that line from the checker.
        let checker = ThreadLocalKeywordChecker;
        let path_str = normalize_path("src/fl/synthetic.cpp");
        let content = "u32 mask = 0xCAFE'BEEF; thread_local int t;\n";
        let violations = checker.check_file_content(&file(&path_str, content));
        assert_eq!(violations.len(), 1, "digit separator masked the line: {violations:?}");
    }

    #[test]
    fn bare_digit_separator_scope_excludes_third_party() {
        let checker = BareDigitSeparatorChecker;
        let project_root = std::env::current_dir().unwrap();
        let third_party_path = normalize_path("src/third_party/foo/bar.cpp");
        assert!(!checker.should_process_file(&third_party_path, &project_root));
        let in_scope = normalize_path("src/fl/example.cpp");
        assert!(checker.should_process_file(&in_scope, &project_root));
    }

    #[test]
    fn lint_violation_json_shape_stays_stable() {
        let violation = LintViolation {
            checker: "ExampleChecker".to_string(),
            path: "src/example.h".to_string(),
            line: 7,
            message: "example message".to_string(),
        };
        let json = serde_json::to_value(&violation).unwrap();
        assert_eq!(json["checker"], "ExampleChecker");
        assert_eq!(json["path"], "src/example.h");
        assert_eq!(json["line"], 7);
        assert_eq!(json["message"], "example message");
    }

    // ---- SingletonElisionChecker (FastLED#3486) ----

    fn singleton_elision_violations(src: &str) -> Vec<(usize, String)> {
        SingletonElisionChecker.check_file_content(&file("src/fl/probe.cpp.hpp", src))
    }

    #[test]
    fn singleton_elision_ignores_annotated_multiline_function_declarations() {
        let src = "namespace fl {\n\
                   u8 bilinearInterpolate(u8 v00, u8 v10,\n\
                       u16 dx, u16 dy) FL_NO_EXCEPT;\n\
                   u8 otherInterpolate(u8 v00,\n\
                       u8 dy) noexcept;\n\
                   static Table global_state;\n\
                   }\n";
        let hits = singleton_elision_violations(src);
        assert_eq!(hits.len(), 1, "function declarations must not become storage");
        assert_eq!(hits[0].0, 6);
        assert!(hits[0].1.contains("global_state"));
    }

    #[test]
    fn singleton_elision_accepts_suffixed_and_prefixed_literals() {
        // Rust's numeric parsers reject BOTH the `0x`/`0b` prefixes and the
        // C++ `u`/`l`/`f` suffixes, so a parse-based triviality test
        // misreports register masks as non-literal. Cases mirror
        // TRIVIAL_RHS_RE in ci/scan_singleton_elision.py.
        for rhs in [
            "100.0f", "10000.0f", "64u", "1uLL", "64", "-3",
            "0x80000000u", "0xFF", "0b1010", "0x8000uL",
            "nullptr", "NULL", "true", "false",
            "\"text\"", "'c'", "MAX_LEDS", "(1u << 3)", "(0x1u << 12)",
            // Exponent / trailing-dot / long-double float spellings. FastLED
            // timing and gamma tables use these freely; missing them keeps
            // the warn-only stream noisy and #3492 (hard-fail at zero)
            // unreachable.
            "1e-6f", "2.5e3f", "10.f", "1.5L", "1E9",
        ] {
            let src = format!("namespace fl {{\nconstexpr auto kX = {rhs};\n}}\n");
            assert!(
                singleton_elision_violations(&src).is_empty(),
                "expected `{rhs}` to be treated as a trivial literal",
            );
        }
    }

    #[test]
    fn singleton_elision_still_flags_non_literal_constexpr() {
        // Suffix/prefix tolerance must not swallow real initializers.
        // Only expression RHS forms are pinned here. `compute()` and
        // `Table{1, 2, 3}` are deliberately absent: the checker skips lines
        // containing `(` as probable function declarations, and `{` opens a
        // brace depth so the decl no longer reads as namespace-scope. Both
        // predate this change and are not what these cases pin down.
        for rhs in ["kMin * 2.0f", "kOther + 1", "0xFF + 1"] {
            let src = format!("namespace fl {{\nconstexpr auto kX = {rhs};\n}}\n");
            assert_eq!(
                singleton_elision_violations(&src).len(),
                1,
                "expected `{rhs}` to stay flagged",
            );
        }
    }

    #[test]
    fn singleton_elision_skips_integral_constexpr_expressions() {
        // FastLED#4557: an integral `constexpr` folds away whatever its RHS
        // looks like; only non-integral (`auto`, tables, classes) stay flagged.
        for decl in [
            "constexpr i32 kX = 4 << 16;",
            "constexpr u32 kX = kIn * kPer;",
            "static constexpr fl::u32 kX = kOther / 2;",
        ] {
            let src = format!("namespace fl {{\n{decl}\n}}\n");
            assert!(
                singleton_elision_violations(&src).is_empty(),
                "expected `{decl}` to be skipped",
            );
        }
    }

    #[test]
    fn singleton_elision_honors_allow_global_marker() {
        let src = "namespace fl {\n\
                   // FL_LINT_ALLOW_GLOBAL(deliberate)\n\
                   static int sCounter = 0;\n\
                   }\n";
        assert!(singleton_elision_violations(src).is_empty());
        assert!(prefer_constexpr_violations(src).is_empty());

        // Unannotated, this sample is an integral type bound to a literal, so
        // after FastLED#3483 it belongs to PreferConstexprChecker rather than
        // SingletonElisionChecker. Assert the partition directly: exactly one
        // rule owns it, never both and never neither.
        let unannotated = "namespace fl {\nstatic int sCounter = 0;\n}\n";
        let singleton_hits = singleton_elision_violations(unannotated).len();
        let constexpr_hits = prefer_constexpr_violations(unannotated).len();
        assert_eq!(
            singleton_hits + constexpr_hits,
            1,
            "expected exactly one rule to claim the declaration \
             (singleton={singleton_hits}, constexpr={constexpr_hits})"
        );
        assert_eq!(
            constexpr_hits, 1,
            "an integer constant belongs to PreferConstexpr"
        );
    }

    // ---- PreferConstexprChecker (FastLED#3483) ----
    //
    // The tree currently has ZERO instances of this pattern -- every case the
    // issue cited (`int PRIORITY_*`, `const int kBassStart`) had already been
    // converted to `constexpr` by the time the rule was written. So these
    // tests are the whole evidence that the rule fires at all, and that it
    // partitions cleanly against SingletonElisionChecker rather than
    // shadowing it.

    fn prefer_constexpr_violations(src: &str) -> Vec<(usize, String)> {
        PreferConstexprChecker.check_file_content(&file("src/fl/probe.cpp.hpp", src))
    }

    #[test]
    fn prefer_constexpr_flags_plain_integer_constant() {
        // The motivating shape from FastLED#3483.
        let src = "namespace fl {
int PRIORITY_PARLIO = 3;
}
";
        let hits = prefer_constexpr_violations(src);
        assert_eq!(hits.len(), 1, "expected the integer constant to be flagged");
        assert!(
            hits[0].1.contains("constexpr"),
            "message must name the fix, got: {}",
            hits[0].1
        );
        // ...and the Singleton rule must NOT also claim it, or one
        // declaration carries two contradictory fixes.
        assert!(
            singleton_elision_violations(src).is_empty(),
            "PreferConstexpr candidates must be excluded from SingletonElision"
        );
    }

    #[test]
    fn prefer_constexpr_flags_const_int() {
        let src = "namespace fl {
const int kBassStart = 20;
}
";
        assert_eq!(prefer_constexpr_violations(src).len(), 1);
        assert!(singleton_elision_violations(src).is_empty());
    }

    #[test]
    fn prefer_constexpr_accepts_hex_and_shift_literals() {
        // No parenthesised forms here: the shared scanner skips any line with
        // `(` before `;` as a probable function declaration, so `(1u << 3)`
        // never reaches either rule. Pre-existing caveat, same one noted in
        // singleton_elision_still_flags_non_literal_constexpr.
        for rhs in ["0xFF", "0b1010", "64u", "-3", "true"] {
            let src = format!("namespace fl {{
int kX = {rhs};
}}
");
            assert_eq!(
                prefer_constexpr_violations(&src).len(),
                1,
                "expected `{rhs}` to read as an integer literal",
            );
        }
    }

    #[test]
    fn prefer_constexpr_ignores_mutable_state_that_merely_starts_at_a_literal() {
        // `bool sInitialized = false;` matches "integral type bound to an
        // integer literal" exactly like a real constant does. Advising
        // `constexpr` here does not compile -- and it would also steal the
        // declaration from SingletonElisionChecker, where mutable driver
        // state belongs. This case is why the rule scans for assignments.
        let src = "namespace fl {
                   bool sInitialized = false;
                   void init() { sInitialized = true; }
                   }
";
        assert!(
            prefer_constexpr_violations(src).is_empty(),
            "assigned-later state must not be called a constant"
        );
        // It stays with the Singleton rule -- not dropped by both.
        assert_eq!(singleton_elision_violations(src).len(), 1);
    }

    // Split out to keep every Rust linter source under the 1,000-line
    // ceiling enforced by `rust_lint_source_files_stay_under_one_thousand_lines`.
    // Included inside `mod tests` so both halves share the helpers above.
    include!("tests_checkers.rs");
}
