struct PlatformPragmaChecker;

impl FileContentChecker for PlatformPragmaChecker {
    fn name(&self) -> &'static str {
        "PlatformPragmaChecker"
    }

    fn should_process_file(&self, file_path: &str, _project_root: &Path) -> bool {
        if !ends_with_any(file_path, &[".cpp", ".h", ".hpp", ".ino", ".cpp.hpp"]) {
            return false;
        }
        let normalized = normalize_path(file_path);
        !is_under_dir(&normalized, "third_party")
            && !is_under_dir(&normalized, "platforms")
            && !normalized.ends_with("compiler_control.h")
    }

    fn check_file_content(&self, file_content: &FileContent) -> Vec<(usize, String)> {
        let mut violations = Vec::new();
        let mut in_multiline_comment = false;

        for (index, line) in file_content.lines.iter().enumerate() {
            let stripped = line.trim();

            if line.contains("/*") {
                in_multiline_comment = true;
            }
            if line.contains("*/") {
                in_multiline_comment = false;
                continue;
            }
            if in_multiline_comment || stripped.starts_with("//") {
                continue;
            }

            if index >= 1 && file_content.lines[index - 1].contains("FL_ALLOW_PLATFORM_PRAGMA") {
                continue;
            }
            if line.contains("FL_ALLOW_PLATFORM_PRAGMA") {
                continue;
            }
            if regex_platform_pragma().is_match(line) {
                violations.push((
                    index + 1,
                    format!(
                        "Raw platform-specific pragma: {stripped}\n      Use FL_DISABLE_WARNING_PUSH / FL_DISABLE_WARNING(<name>) / FL_DISABLE_WARNING_POP from fl/stl/compiler_control.h.\n      If the FL macros cannot express this pragma, place FL_ALLOW_PLATFORM_PRAGMA on the preceding line as an escape hatch."
                    ),
                ));
            }
        }

        violations
    }
}

struct RawPragmaChecker;

impl FileContentChecker for RawPragmaChecker {
    fn name(&self) -> &'static str {
        "RawPragmaChecker"
    }

    fn should_process_file(&self, file_path: &str, _project_root: &Path) -> bool {
        if !ends_with_any(file_path, &[".cpp", ".h", ".hpp", ".ino", ".cpp.hpp"]) {
            return false;
        }
        let normalized = normalize_path(file_path);
        !normalized.ends_with("compiler_control.h") && !is_under_dir(&normalized, "third_party")
    }

    fn check_file_content(&self, file_content: &FileContent) -> Vec<(usize, String)> {
        let mut violations = Vec::new();
        let mut in_multiline_comment = false;

        for (index, line) in file_content.lines.iter().enumerate() {
            let stripped = line.trim();

            if line.contains("/*") {
                in_multiline_comment = true;
            }
            if line.contains("*/") {
                in_multiline_comment = false;
                continue;
            }
            if in_multiline_comment || stripped.starts_with("//") {
                continue;
            }

            if regex_raw_pragma().is_match(line) {
                violations.push((
                    index + 1,
                    format!(
                        "Raw _Pragma() usage: {stripped}\n      Use FL_DISABLE_WARNING_PUSH / FL_DISABLE_WARNING_* / FL_DISABLE_WARNING_POP from fl/stl/compiler_control.h instead.\n      _Pragma() is not portable across all target compilers."
                    ),
                ));
            }
        }

        violations
    }
}

struct RawNoexceptChecker;

impl FileContentChecker for RawNoexceptChecker {
    fn name(&self) -> &'static str {
        "RawNoexceptChecker"
    }

    fn should_process_file(&self, file_path: &str, project_root: &Path) -> bool {
        if !is_under_project_subpath(file_path, project_root, "src") {
            return false;
        }
        if !ends_with_any(file_path, &[".h", ".hpp", ".cpp", ".cpp.hpp"]) {
            return false;
        }
        let normalized = normalize_path(file_path);
        !normalized.ends_with("fl/stl/noexcept.h") && !is_under_dir(&normalized, "third_party")
    }

    fn check_file_content(&self, file_content: &FileContent) -> Vec<(usize, String)> {
        if !file_content.content.contains("noexcept") {
            return Vec::new();
        }

        let mut violations = Vec::new();
        let mut in_multiline_comment = false;

        for (index, line) in file_content.lines.iter().enumerate() {
            let stripped = line.trim();

            if line.contains("/*") {
                in_multiline_comment = true;
            }
            if line.contains("*/") {
                in_multiline_comment = false;
                continue;
            }
            if in_multiline_comment || stripped.starts_with("//") {
                continue;
            }

            let code = split_line_comment(stripped).trim();
            if code.is_empty()
                || regex_preprocessor_include().is_match(code)
                || regex_define_fl_noexcept().is_match(code)
                || !regex_raw_noexcept().is_match(code)
            {
                continue;
            }

            let temp = code.replace("FL_NO_EXCEPT", "");
            let remaining: Vec<_> = regex_raw_noexcept().find_iter(&temp).collect();
            let all_operator_form = remaining
                .iter()
                .all(|m| temp[m.end()..].trim_start().starts_with('('));
            if !remaining.is_empty() && all_operator_form {
                continue;
            }
            if regex_noexcept_suppression().is_match(line) {
                continue;
            }

            violations.push((
                index + 1,
                format!(
                    "Raw 'noexcept' keyword — use FL_NO_EXCEPT macro instead (defined in fl/stl/noexcept.h, currently a noop everywhere for cross-platform compatibility): {stripped}"
                ),
            ));
        }

        violations
    }
}

/// Bans raw `alignas(...)` in `src/`; use the macros in `fl/stl/align.h`.
///
/// Raw `alignas` has broken real builds: GCC 4.8.3 (Roger Clark STM32 core)
/// mishandles it, ESP8266 over-aligned types call a missing `memalign()` at
/// link time, and AVR pays RAM for alignment it never needs. `FL_ALIGNAS(N)`,
/// `FL_ALIGN_AS(T)`, `FL_ALIGN_AS_T(expr)` and `FL_ALIGN_MAX` encode those
/// per-platform workarounds.
struct RawAlignasChecker;

impl FileContentChecker for RawAlignasChecker {
    fn name(&self) -> &'static str {
        "RawAlignasChecker"
    }

    fn should_process_file(&self, file_path: &str, project_root: &Path) -> bool {
        if !is_under_project_subpath(file_path, project_root, "src") {
            return false;
        }
        if !ends_with_any(file_path, &[".h", ".hpp", ".cpp", ".cpp.hpp"]) {
            return false;
        }
        let normalized = normalize_path(file_path);
        !normalized.ends_with("fl/stl/align.h") && !is_under_dir(&normalized, "third_party")
    }

    fn check_file_content(&self, file_content: &FileContent) -> Vec<(usize, String)> {
        if !file_content.content.contains("alignas") {
            return Vec::new();
        }

        let mut violations = Vec::new();
        let mut lexical_state = CommentScanState::default();

        for (index, line) in file_content.lines.iter().enumerate() {
            let stripped = line.trim();
            // Mask comments and string/char literals so code before or after a
            // `/* ... */` on the same line is still checked (and text inside
            // comments or literals never is).
            let line_start_state = lexical_state.clone();
            let visible = mask_macro_prefix_literals_and_comments(line, &mut lexical_state);
            if !regex_raw_alignas().is_match(&visible) {
                continue;
            }
            if alignas_suppressed_by_line_comment(line, &line_start_state) {
                continue;
            }

            violations.push((
                index + 1,
                format!(
                    "Raw 'alignas' -- use FL_ALIGNAS(N), FL_ALIGN_AS(T), FL_ALIGN_AS_T(expr) or FL_ALIGN_MAX from fl/stl/align.h (raw alignas breaks GCC 4.8 STM32, ESP8266 memalign and wastes AVR RAM); suppress with '// ok alignas' only with a reason: {stripped}"
                ),
            ));
        }

        violations
    }
}

/// True when `// ok alignas` begins a real line comment, not text inside a
/// block comment or a string literal. A sentinel appended just before the
/// marker survives masking only if that position is code.
fn alignas_suppressed_by_line_comment(line: &str, start_state: &CommentScanState) -> bool {
    const MARKER: &str = "// ok alignas";
    let mut search_from = 0;
    while let Some(rel) = line[search_from..].find(MARKER) {
        let idx = search_from + rel;
        let probe = format!("{}\u{1}", &line[..idx]);
        let mut state = start_state.clone();
        let masked = mask_macro_prefix_literals_and_comments(&probe, &mut state);
        if masked.ends_with('\u{1}') {
            return true;
        }
        search_from = idx + MARKER.len();
    }
    false
}

struct SingletonInHeadersChecker;

impl FileContentChecker for SingletonInHeadersChecker {
    fn name(&self) -> &'static str {
        "SingletonInHeadersChecker"
    }

    fn should_process_file(&self, file_path: &str, _project_root: &Path) -> bool {
        if !ends_with_any(file_path, &[".h", ".hpp"]) {
            return false;
        }
        let normalized = normalize_path(file_path);
        if normalized.ends_with("fl/stl/singleton.h") {
            return false;
        }
        if normalized.ends_with(".hpp") {
            return false;
        }
        !is_excluded_file(&normalized)
    }

    fn check_file_content(&self, file_content: &FileContent) -> Vec<(usize, String)> {
        let is_cpp_hpp = file_content.path.ends_with(".cpp.hpp");
        let is_private_header = file_content
            .lines
            .iter()
            .take(50)
            .any(|line| line.contains("IWYU pragma: private"));
        if is_cpp_hpp || is_private_header {
            return Vec::new();
        }

        let mut violations = Vec::new();
        let mut in_multiline_comment = false;

        for (index, line) in file_content.lines.iter().enumerate() {
            let stripped = line.trim();

            if line.contains("/*") {
                in_multiline_comment = true;
            }
            if line.contains("*/") {
                in_multiline_comment = false;
                continue;
            }
            if in_multiline_comment || stripped.starts_with("//") {
                continue;
            }

            let code_part = split_line_comment(line);
            if !code_part.contains("Singleton") {
                continue;
            }
            if is_cpp_hpp {
                if regex_singleton_shared().is_match(code_part) {
                    violations.push((
                        index + 1,
                        format!("Use Singleton<T> instead of SingletonShared<T> in .cpp.hpp: {stripped}"),
                    ));
                }
            } else if regex_singleton().is_match(code_part) {
                if regex_friend_class().is_match(code_part) {
                    continue;
                }
                violations.push((
                    index + 1,
                    format!(
                        "Use SingletonShared<T> instead of Singleton<T> in headers: {stripped}"
                    ),
                ));
            }
        }

        violations
    }
}

struct StdNamespaceChecker;

impl FileContentChecker for StdNamespaceChecker {
    fn name(&self) -> &'static str {
        "StdNamespaceChecker"
    }

    fn should_process_file(&self, file_path: &str, project_root: &Path) -> bool {
        if !ends_with_any(file_path, &[".cpp", ".h", ".hpp", ".ino"]) {
            return false;
        }
        if !is_under_project_subpath(file_path, project_root, "src")
            && !is_under_project_subpath(file_path, project_root, "tests")
        {
            return false;
        }
        if is_excluded_file(file_path) {
            return false;
        }
        let normalized = normalize_path(file_path);
        if normalized.contains("third_party") || normalized.contains("thirdparty") {
            return false;
        }
        !is_std_bridge_file(&normalized)
    }

    fn check_file_content(&self, file_content: &FileContent) -> Vec<(usize, String)> {
        let mut violations = Vec::new();
        let mut in_multiline_comment = false;

        for (index, line) in file_content.lines.iter().enumerate() {
            let stripped = line.trim();

            if line.contains("/*") {
                in_multiline_comment = true;
            }
            if line.contains("*/") {
                in_multiline_comment = false;
                continue;
            }
            if in_multiline_comment || stripped.starts_with("//") {
                continue;
            }

            let code_part = split_line_comment(line);
            if !code_part.contains("std::")
                || line.contains("// okay std namespace")
                || line_has_only_allowed_std_symbols(line)
            {
                continue;
            }
            violations.push((index + 1, stripped.to_string()));
        }

        violations
    }
}

struct ExampleSerialChecker;

impl FileContentChecker for ExampleSerialChecker {
    fn name(&self) -> &'static str {
        "ExampleSerialChecker"
    }

    fn should_process_file(&self, file_path: &str, _project_root: &Path) -> bool {
        if !ends_with_any(file_path, &[".cpp", ".h", ".hpp", ".ino"]) {
            return false;
        }
        normalize_path(file_path).contains("examples/AutoResearch/")
    }

    fn check_file_content(&self, file_content: &FileContent) -> Vec<(usize, String)> {
        let mut violations = Vec::new();
        let mut in_multiline_comment = false;

        for (index, line) in file_content.lines.iter().enumerate() {
            let stripped = line.trim();

            if line.contains("/*") {
                in_multiline_comment = true;
            }
            if line.contains("*/") {
                in_multiline_comment = false;
                continue;
            }
            if in_multiline_comment || stripped.starts_with("//") {
                continue;
            }

            let (code_part, comment_part) = line
                .split_once("//")
                .map_or((line.as_str(), ""), |(code, comment)| (code, comment));
            if !code_part.contains("Serial.") {
                continue;
            }
            let Some(capture) = regex_serial_method().captures(code_part) else {
                continue;
            };
            let method = capture.get(1).unwrap().as_str();
            if ALLOWED_SERIAL_METHODS.contains(&method)
                || !FORBIDDEN_SERIAL_METHODS.contains(&method)
            {
                continue;
            }
            if comment_part.to_ascii_lowercase().contains("ok serial") {
                continue;
            }

            let replacement = serial_replacement(method);
            violations.push((
                index + 1,
                format!(
                    "Avoid `Serial.{method}(...)` in enforced examples — use `{replacement}` instead.\n      Rationale: fl:: wrappers carry the non-blocking HWCDC fixes from FastLED #2669 (setTxTimeoutMs=0, guarded flush, host-presence skip). Raw `Serial.{method}` bypasses them.\n      Line: {stripped}\n      If this call is genuinely required (platform-specific config with no fl:: equivalent), suppress with `// ok serial - <reason>` on the same line."
                ),
            ));
        }

        violations
    }
}

struct ExampleSerialWaitChecker;

impl FileContentChecker for ExampleSerialWaitChecker {
    fn name(&self) -> &'static str {
        "ExampleSerialWaitChecker"
    }

    fn should_process_file(&self, file_path: &str, project_root: &Path) -> bool {
        if !ends_with_any(file_path, &[".ino", ".cpp", ".h", ".hpp", ".cpp.hpp"]) {
            return false;
        }
        let normalized = normalize_path(file_path);
        is_under_project_subpath(&normalized, project_root, "examples")
    }

    fn check_file_content(&self, file_content: &FileContent) -> Vec<(usize, String)> {
        if !file_content.content.contains("while") {
            return Vec::new();
        }
        let mut violations = Vec::new();
        let mut comment_state = CommentScanState::default();
        let mut line_start_states: Vec<CommentScanState> =
            Vec::with_capacity(file_content.lines.len());
        let mut line_offsets: Vec<usize> = Vec::with_capacity(file_content.lines.len());
        let mut masked_source = String::with_capacity(file_content.content.len());

        for line in &file_content.lines {
            line_start_states.push(comment_state.clone());
            line_offsets.push(masked_source.len());
            let masked = mask_macro_prefix_literals_and_comments(line, &mut comment_state);
            masked_source.push_str(&masked);
            masked_source.push('\n');
        }

        for m in regex_while_head().find_iter(&masked_source) {
            let open_paren = m.end() - 1;
            let Some(close_paren) = find_serial_wait_matching_paren(&masked_source, open_paren) else {
                continue;
            };
            let raw_cond = &masked_source[open_paren + 1..close_paren];
            if !is_bare_serial_wait_condition(raw_cond) {
                continue;
            }
            let start_line_idx = line_offsets
                .partition_point(|&offset| offset <= m.start())
                .saturating_sub(1);
            let end_line_idx = line_offsets
                .partition_point(|&offset| offset <= close_paren)
                .saturating_sub(1);
            let suppressed = (start_line_idx..=end_line_idx).any(|idx| {
                serial_wait_suppressed_by_line_comment(
                    &file_content.lines[idx],
                    &line_start_states[idx],
                )
            });
            if suppressed {
                continue;
            }
            let stripped = file_content.lines[start_line_idx].trim();
            violations.push((
                start_line_idx + 1,
                format!(
                    "Unbounded serial wait `{stripped}` hangs forever on power-only USB (USB-CDC on boot, FastLED #5677/#5680).\n      Use `fl::serial_wait(2000);` or a bounded timeout (e.g. `while (!Serial && millis() < 3000)`) instead.\n      If an unbounded wait is genuinely required, suppress with `// ok serial-wait - <reason>` on the same line."
                ),
            ));
        }

        violations
    }
}

fn find_serial_wait_matching_paren(source: &str, open_paren: usize) -> Option<usize> {
    let mut depth: usize = 0;
    for (offset, ch) in source[open_paren..].char_indices() {
        match ch {
            '(' => depth += 1,
            ')' => {
                depth -= 1;
                if depth == 0 {
                    return Some(open_paren + offset);
                }
            }
            _ => {}
        }
    }
    None
}

fn strip_enclosing_parens(mut expr: &str) -> &str {
    loop {
        let trimmed = expr.trim();
        if trimmed.starts_with('(')
            && trimmed.ends_with(')')
            && find_serial_wait_matching_paren(trimmed, 0) == Some(trimmed.len() - 1)
        {
            expr = &trimmed[1..trimmed.len() - 1];
        } else {
            return trimmed;
        }
    }
}

fn is_bare_serial_wait_condition(raw_cond: &str) -> bool {
    let outer = strip_enclosing_parens(raw_cond);
    if regex_bare_serial_wait_cond().is_match(outer) {
        return true;
    }
    if let Some(after_bang) = outer.strip_prefix('!') {
        let inner = strip_enclosing_parens(after_bang);
        let reconstructed = format!("!{inner}");
        return regex_bare_serial_wait_cond().is_match(&reconstructed);
    }
    false
}

fn serial_wait_suppressed_by_line_comment(line: &str, start_state: &CommentScanState) -> bool {
    let mut search_from = 0;
    while let Some(rel) = line[search_from..].find("//") {
        let idx = search_from + rel;
        let probe = format!("{}\u{1}", &line[..idx]);
        let mut state = start_state.clone();
        let masked = mask_macro_prefix_literals_and_comments(&probe, &mut state);
        if masked.ends_with('\u{1}') && regex_ok_serial_wait().is_match(&line[idx..]) {
            return true;
        }
        search_from = idx + 2;
    }
    false
}

#[cfg(test)]
mod example_serial_wait_tests {
    use super::*;

    fn check(path: &str, content: &str) -> Vec<usize> {
        let fc = FileContent {
            path: normalize_path(path),
            content: content.to_string(),
            lines: content.lines().map(str::to_string).collect(),
        };
        ExampleSerialWaitChecker
            .check_file_content(&fc)
            .into_iter()
            .map(|(line, _)| line)
            .collect()
    }

    #[test]
    fn flags_bare_unbounded_serial_wait_forms() {
        let src = "\
while (!Serial);\n\
while (!Serial) {}\n\
while (!Serial) {\n\
    delay(10);\n\
}\n\
while (!::Serial);\n\
while (!fl::Serial) {}\n\
while (!fl::fl_serial);\n\
while (!fl::serial_ready());\n\
while (!fl::serial_ready()) { delay(1); }\n\
while ((!Serial));\n\
while (!(Serial));\n\
while (!(fl::serial_ready()));\n\
while (\n\
    !Serial\n\
);\n";
        assert_eq!(
            check("examples/Demo/Demo.ino", src),
            vec![1, 2, 3, 6, 7, 8, 9, 10, 11, 12, 13, 14]
        );
    }

    #[test]
    fn allows_bounded_waits_and_other_serial_loops() {
        let src = "\
fl::serial_wait(2000);\n\
fl::Serial.wait(2000);\n\
while (!Serial && millis() < 3000) {}\n\
while ((!Serial) && millis() < 3000) {}\n\
while ((!(Serial)) && millis() < 3000) {}\n\
while (!Serial && (millis() - start) < timeout) {}\n\
while (!fl::serial_ready() && (millis() - t0) < 2000) { delay(10); }\n\
while (!Serial.available()) { delay(1); }\n\
// while (!Serial);\n\
/* while (!Serial) {} */\n\
const char* msg = \"while (!Serial);\";\n\
while (!Serial); // ok serial-wait - interactive bench fixture\n\
while (!fl::serial_ready()) {} // ok serial-wait: waits for host debugger\n\
while (\n\
    !Serial\n\
); // ok serial-wait - multiline suppressed\n";
        assert!(check("examples/Demo/Demo.ino", src).is_empty());
    }

    #[test]
    fn bare_suppression_without_reason_still_flags() {
        let src = "\
while (!Serial); // ok serial-wait\n\
while (!Serial); // ok serial-wait -\n\
while (!Serial); /* // ok serial-wait - fake */\n\
while (!Serial); const char* s = \"// ok serial-wait - fake\";\n";
        assert_eq!(check("examples/Demo/Demo.ino", src), vec![1, 2, 3, 4]);
    }

    #[test]
    fn scope_is_restricted_to_examples() {
        let root = Path::new("/repo");
        assert!(ExampleSerialWaitChecker.should_process_file("/repo/examples/Remote/Remote.ino", root));
        assert!(ExampleSerialWaitChecker.should_process_file("examples/Demo/helper.h", root));
        assert!(ExampleSerialWaitChecker.should_process_file(
            r"C:\repo\examples\Remote\Remote.ino",
            Path::new(r"C:\repo")
        ));
        assert!(!ExampleSerialWaitChecker.should_process_file("/repo/src/platforms/arduino/io_arduino.hpp", root));
        assert!(!ExampleSerialWaitChecker.should_process_file("/repo/tests/unit/fl/stl/cstdio.cpp", root));
    }
}

struct AutoResearchRuntimeOutputChecker;

impl FileContentChecker for AutoResearchRuntimeOutputChecker {
    fn name(&self) -> &'static str {
        "AutoResearchRuntimeOutputChecker"
    }

    fn should_process_file(&self, file_path: &str, _project_root: &Path) -> bool {
        ends_with_any(file_path, &[".cpp", ".h", ".hpp", ".ino", ".cpp.hpp"])
    }

    fn check_file_content(&self, file_content: &FileContent) -> Vec<(usize, String)> {
        if !self.should_process_file(&file_content.path, Path::new(".")) {
            return Vec::new();
        }

        let normalized_path = normalize_path(&file_content.path);
        let is_autoresearch_file = normalized_path.contains("examples/AutoResearch/");
        let has_marker = file_content
            .content
            .to_ascii_lowercase()
            .contains("autoresearch-runtime-output-lint:");
        if !is_autoresearch_file && !has_marker {
            return Vec::new();
        }
        let always_enforced =
            normalized_path.ends_with("examples/AutoResearch/AutoResearch.ino")
                || normalized_path.contains("examples/AutoResearch/AutoResearchRemote");
        let mut violations = Vec::new();
        let mut in_multiline_comment = false;
        let mut lint_active = always_enforced;

        for (index, line) in file_content.lines.iter().enumerate() {
            let stripped = line.trim();
            let lower_line = line.to_ascii_lowercase();

            if lower_line.contains("autoresearch-runtime-output-lint: begin") {
                lint_active = true;
                continue;
            }
            if lower_line.contains("autoresearch-runtime-output-lint: end") {
                lint_active = always_enforced;
                continue;
            }
            if !lint_active {
                continue;
            }

            if line.contains("/*") {
                in_multiline_comment = true;
            }
            if line.contains("*/") {
                in_multiline_comment = false;
                continue;
            }
            if in_multiline_comment || stripped.starts_with("//") {
                continue;
            }

            let (code_part, comment_part) = line
                .split_once("//")
                .map_or((line.as_str(), ""), |(code, comment)| (code, comment));
            let code_without_strings =
                regex_string_literal().replace_all(code_part, "\"\"").to_string();
            if !regex_autoresearch_forbidden_runtime_output().is_match(&code_without_strings) {
                continue;
            }
            if comment_part
                .to_ascii_lowercase()
                .contains("ok autoresearch rpc serial")
            {
                continue;
            }

            violations.push((
                index + 1,
                format!(
                    "AutoResearch runtime output must use JSON-RPC result fields, not direct logging/serial output.\n      Line: {stripped}\n      Boot/RPC files are always checked; other AutoResearch files can protect critical test sections with `// autoresearch-runtime-output-lint: begin` and `// autoresearch-runtime-output-lint: end`.\n      If this is the RPC transport boundary itself, suppress with `// ok autoresearch rpc serial - <reason>`."
                ),
            ));
        }

        violations
    }
}

struct IncludeAfterNamespaceChecker;

impl FileContentChecker for IncludeAfterNamespaceChecker {
    fn name(&self) -> &'static str {
        "IncludeAfterNamespaceChecker"
    }

    fn should_process_file(&self, file_path: &str, _project_root: &Path) -> bool {
        if INCLUDE_AFTER_NAMESPACE_SKIP_PATTERNS
            .iter()
            .any(|pattern| file_path.contains(pattern))
        {
            return false;
        }
        ends_with_any(file_path, &[".cpp", ".h", ".hpp", ".cc", ".ino"])
    }

    fn check_file_content(&self, file_content: &FileContent) -> Vec<(usize, String)> {
        if file_content
            .lines
            .iter()
            .any(|line| regex_allow_include_after_namespace().is_match(line))
        {
            return Vec::new();
        }

        let mut namespace_started = false;
        let mut violations = Vec::new();

        for (index, line) in file_content.lines.iter().enumerate() {
            if regex_namespace_declaration().is_match(line) {
                namespace_started = true;
                continue;
            }
            if namespace_started && regex_any_include().is_match(line) {
                if regex_nolint().is_match(line) {
                    continue;
                }
                violations.push((index + 1, line.trim_end_matches('\n').to_string()));
            }
        }

        violations
    }
}

struct NamespaceFlDeclarationChecker;

impl FileContentChecker for NamespaceFlDeclarationChecker {
    fn name(&self) -> &'static str {
        "NamespaceFlDeclarationChecker"
    }

    fn should_process_file(&self, file_path: &str, project_root: &Path) -> bool {
        let path = Path::new(file_path);
        if path
            .parent()
            .and_then(Path::file_name)
            .and_then(|name| name.to_str())
            != Some("src")
        {
            return false;
        }
        let Ok(src_root) = project_root.join("src").canonicalize() else {
            return false;
        };
        let Ok(parent) = path
            .parent()
            .unwrap_or_else(|| Path::new(""))
            .canonicalize()
        else {
            return false;
        };
        if parent != src_root {
            return false;
        }
        matches!(
            path.extension().and_then(|value| value.to_str()),
            Some("h" | "cpp")
        )
    }

    fn check_file_content(&self, file_content: &FileContent) -> Vec<(usize, String)> {
        let mut violations = Vec::new();
        for (index, line) in file_content.lines.iter().enumerate() {
            if line.trim().starts_with("//") {
                continue;
            }
            if regex_namespace_fl_declaration().is_match(line) {
                violations.push((index + 1, line.trim().to_string()));
            }
        }
        violations
    }
}

struct UsingNamespaceFlChecker;

impl FileContentChecker for UsingNamespaceFlChecker {
    fn name(&self) -> &'static str {
        "UsingNamespaceFlChecker"
    }

    fn should_process_file(&self, file_path: &str, project_root: &Path) -> bool {
        let normalized = normalize_path(file_path);
        if !is_under_project_subpath(&normalized, project_root, "src") {
            return false;
        }
        if normalized.contains("/examples/") || normalized.contains("/tests/") {
            return false;
        }
        if normalized.contains("FastLED.h") {
            return false;
        }
        ends_with_any(&normalized, &[".h", ".hpp", ".cpp", ".cpp.hpp"])
    }

    fn check_file_content(&self, file_content: &FileContent) -> Vec<(usize, String)> {
        let mut violations = Vec::new();
        for (index, line) in file_content.lines.iter().enumerate() {
            if line.starts_with("//") {
                continue;
            }
            if line.contains("using namespace fl;") {
                violations.push((index + 1, line.trim().to_string()));
            }
        }
        violations
    }
}

struct UsingNamespaceChecker;

impl FileContentChecker for UsingNamespaceChecker {
    fn name(&self) -> &'static str {
        "UsingNamespaceChecker"
    }

    fn should_process_file(&self, file_path: &str, project_root: &Path) -> bool {
        let normalized = normalize_path(file_path);
        if !is_under_project_subpath(&normalized, project_root, "src/fl") {
            return false;
        }
        if normalized.contains("/examples/") || normalized.contains("/tests/") {
            return false;
        }
        ends_with_any(&normalized, &[".h", ".hpp", ".hxx", ".hh"])
    }

    fn check_file_content(&self, file_content: &FileContent) -> Vec<(usize, String)> {
        let mut violations = Vec::new();
        for (index, line) in file_content.lines.iter().enumerate() {
            let without_line_comment = split_line_comment(line);
            let line_clean = strip_inline_block_comments(without_line_comment);
            if !regex_using_namespace().is_match(&line_clean) {
                continue;
            }
            if regex_define_using_namespace().is_match(&line_clean) {
                continue;
            }
            // fl/stl/adl_barrier.h: this directive hides fl's generic templates
            // from ADL while keeping them reachable as fl::name (FastLED#4827).
            if line_clean.trim() == "using namespace adl_barrier;"
                && normalize_path(&file_content.path).ends_with("src/fl/stl/adl_barrier.h")
            {
                continue;
            }

            let mut is_conditional = false;
            for previous_index in index.saturating_sub(5)..index {
                if regex_force_use_namespace().is_match(file_content.lines[previous_index].trim()) {
                    is_conditional = true;
                    break;
                }
            }
            if !is_conditional {
                violations.push((index + 1, line.trim().to_string()));
            }
        }
        violations
    }
}
