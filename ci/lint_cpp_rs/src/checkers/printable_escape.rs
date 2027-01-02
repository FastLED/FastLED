/// Files that must spell printable ASCII directly in literals.
const PRINTABLE_ESCAPE_FILES: &[&str] = &["src/fl/net/wifi_portal/protocol.cpp.hpp"];

/// Bans numeric escapes (`\x7d`, `\175`, `\u007d`) that denote a printable
/// ASCII character inside a character or string literal: `'}'` says what
/// `'\x7d'` hides. Control bytes, 0x7f and above, simple escapes (`\n`, `\\`),
/// raw strings and comments are left alone. Suppress with `// nolint`.
struct PrintableEscapeChecker;

impl FileContentChecker for PrintableEscapeChecker {
    fn name(&self) -> &'static str {
        "PrintableEscapeChecker"
    }

    fn should_process_file(&self, file_path: &str, project_root: &Path) -> bool {
        PRINTABLE_ESCAPE_FILES
            .iter()
            .any(|file| is_under_project_subpath(file_path, project_root, file))
    }

    fn check_file_content(&self, file_content: &FileContent) -> Vec<(usize, String)> {
        let mut violations = printable_escape_scan(&file_content.content);
        violations.retain(|(line, _)| {
            !file_content
                .lines
                .get(line - 1)
                .is_some_and(|text| text.contains("// nolint"))
        });
        violations
    }
}

/// A numeric escape: its value and length, including the backslash.
struct NumericEscape {
    value: u32,
    len: usize,
    /// Largest digit count the escape may have; `None` for greedy `\x`.
    max_digits: Option<usize>,
    digits: usize,
    radix: u32,
}

impl NumericEscape {
    /// Would `ch`, written right after this escape, be read as part of it?
    fn absorbs(&self, ch: char) -> bool {
        ch.is_digit(self.radix) && self.max_digits.is_none_or(|max| self.digits < max)
    }
}

/// Parse the numeric escape whose backslash is at `bytes[0]`.
fn parse_numeric_escape(bytes: &[u8]) -> Option<NumericEscape> {
    let (prefix, radix, max_digits) = match bytes.get(1)? {
        b'x' => (2, 16, None), // Greedy: takes every hex digit that follows.
        b'u' => (2, 16, Some(4)),
        b'U' => (2, 16, Some(8)),
        b'0'..=b'7' => (1, 8, Some(3)),
        _ => return None,
    };
    let mut value = 0u32;
    let mut digits = 0;
    while max_digits.is_none_or(|max| digits < max) {
        let Some(digit) = bytes
            .get(prefix + digits)
            .and_then(|byte| (*byte as char).to_digit(radix))
        else {
            break;
        };
        value = value.saturating_mul(radix).saturating_add(digit);
        digits += 1;
    }
    (digits > 0).then_some(NumericEscape {
        value,
        len: prefix + digits,
        max_digits,
        digits,
        radix,
    })
}

/// Index just past the line break at `at`, if there is one.
fn skip_line_break(bytes: &[u8], at: usize) -> Option<usize> {
    if bytes[at..].starts_with(b"\r\n") {
        Some(at + 2)
    } else {
        (bytes.get(at) == Some(&b'\n')).then_some(at + 1)
    }
}

fn printable_escape_scan(content: &str) -> Vec<(usize, String)> {
    let bytes = content.as_bytes();
    let line_of = |at: usize| bytes[..at].iter().filter(|byte| **byte == b'\n').count() + 1;
    let mut violations = Vec::new();
    let mut i = 0;
    while i < bytes.len() {
        let rest = &bytes[i..];
        if rest.starts_with(b"//") {
            while i < bytes.len() && bytes[i] != b'\n' {
                // A trailing backslash continues the comment.
                i = match bytes[i] {
                    b'\\' => skip_line_break(bytes, i + 1).unwrap_or(i + 1),
                    _ => i + 1,
                };
            }
        } else if rest.starts_with(b"/*") {
            i = find_subslice(&rest[2..], b"*/").map_or(bytes.len(), |end| i + end + 4);
        } else if is_ascii_identifier_byte(bytes[i]) {
            // Whole identifier or number, so that the `'` in `1'000` is not
            // taken for a literal while the one in `u8'a'` is.
            let number = bytes[i].is_ascii_digit();
            while i < bytes.len()
                && (is_ascii_identifier_byte(bytes[i])
                    || (number
                        && bytes[i] == b'\''
                        && bytes.get(i + 1).copied().is_some_and(is_ascii_identifier_byte)))
            {
                i += 1;
            }
        } else if bytes[i] == b'"' && is_raw_string_open(bytes, i) {
            i = match raw_string_delimiter(bytes, i) {
                Some((delim, body)) => {
                    let close = format!("){delim}\"");
                    find_subslice(&bytes[body..], close.as_bytes())
                        .map_or(bytes.len(), |end| body + end + close.len())
                }
                None => i + 1,
            };
        } else if bytes[i] == b'"' || bytes[i] == b'\'' {
            let quote = bytes[i];
            i += 1;
            // The escape directly before `i`, if it stays an escape.
            let mut previous: Option<NumericEscape> = None;
            while i < bytes.len() && bytes[i] != quote && bytes[i] != b'\n' {
                if bytes[i] != b'\\' {
                    previous = None;
                    i += 1;
                } else if let Some(next) = skip_line_break(bytes, i + 1) {
                    i = next;
                } else if let Some(escape) = parse_numeric_escape(&bytes[i..]) {
                    let end = i + escape.len;
                    if (0x20..=0x7e).contains(&escape.value) {
                        let plain = escape.value as u8 as char;
                        let merges = previous.as_ref().is_some_and(|prev| prev.absorbs(plain));
                        let fix = printable_escape_fix(plain, quote, merges);
                        violations.push((
                            line_of(i),
                            format!(
                                "Numeric escape `{}` is the printable character `{plain}`; {fix}. Escape only control and non-ASCII bytes, or suppress with '// nolint'",
                                &content[i..end]
                            ),
                        ));
                        previous = None;
                    } else {
                        previous = Some(escape);
                    }
                    i = end;
                } else {
                    previous = None;
                    i = (i + 2).min(bytes.len());
                }
            }
            i += 1; // Closing quote, or the newline of an unterminated literal.
        } else {
            i += 1;
        }
    }
    violations
}

/// How to spell `plain` inside a literal delimited by `quote`.
fn printable_escape_fix(plain: char, quote: u8, merges_with_previous: bool) -> String {
    let spelling = if plain == '\\' || plain as u32 == u32::from(quote) {
        format!("\\{plain}")
    } else {
        plain.to_string()
    };
    if quote == b'\'' {
        format!("write '{spelling}'")
    } else if merges_with_previous {
        // "\x01\x42" -> "\x01" "B": a bare B would join the escape before it.
        format!("end the string after the previous escape and continue with \"{spelling}\"")
    } else {
        format!("write `{spelling}` in the string")
    }
}

#[cfg(test)]
mod printable_escape_tests {
    use super::*;

    const PATH: &str = "src/fl/net/wifi_portal/protocol.cpp.hpp";

    fn hits(content: &str) -> Vec<(usize, String)> {
        PrintableEscapeChecker.check_file_content(&FileContent {
            path: PATH.to_string(),
            content: content.to_string(),
            lines: content.lines().map(str::to_string).collect(),
        })
    }

    fn assert_fix(content: &str, escape: &str, fix: &str) {
        let found = hits(content);
        assert_eq!(found.len(), 1, "{content}: {found:?}");
        assert!(found[0].1.contains(&format!("`{escape}`")), "{found:?}");
        assert!(found[0].1.contains(fix), "{found:?}");
    }

    #[test]
    fn flags_every_numeric_form_and_names_the_plain_spelling() {
        assert_fix(r"f('\x7d');", r"\x7d", "write '}'");
        assert_fix(r"f('\x7B');", r"\x7B", "write '{'");
        assert_fix(r"f('\175');", r"\175", "write '}'");
        assert_fix(r"f('\u007d');", r"\u007d", "write '}'");
        assert_fix(r"f('\U0000007d');", r"\U0000007d", "write '}'");
        assert_fix(r"f(u8'\x7d');", r"\x7d", "write '}'");
        assert_fix(r#"f(L"a\x7e");"#, r"\x7e", "write `~` in");
        assert_fix(r"f('\x20');", r"\x20", "write ' '");
        assert_fix(r"f('\x27');", r"\x27", r"write '\''");
        assert_fix(r"f('\x5c');", r"\x5c", r"write '\\'");
        assert_fix(r#"f("\x22");"#, r"\x22", r#"write `\"` in"#);
        assert_eq!(hits("a('\\x7b');\n\nb('\\x7d', \"\\x7d\");\n").iter().map(|h| h.0).collect::<Vec<_>>(), vec![1, 3, 3]);
    }

    #[test]
    fn keeps_legitimate_escapes() {
        for src in [
            r#"f("\n\r\t\\\"\'\0");"#,
            r"f('\0', '\x00', '\x1f', '\x7f', '\x80', '\xff', '\177', '\37', '\377');",
            r#"f("\u00e9\U0001F600");"#,
            r#"f("\\x7d \\u007d \\175");"#, // Escaped backslash, then text.
            r"f('}', 0x7d, 1'000'000, 0x7'd);",
        ] {
            assert!(hits(src).is_empty(), "{src}: {:?}", hits(src));
        }
    }

    #[test]
    fn hex_escapes_are_greedy_and_octal_ones_are_not() {
        // "\x7dA" is the single value 0x7da, not `}` followed by `A`.
        assert!(hits(r#"f("\x7dA");"#).is_empty());
        assert_fix(r#"f("\x7d" "A");"#, r"\x7d", "write `}` in");
        assert_fix(r#"f("\x7dg");"#, r"\x7d", "write `}` in");
        assert_fix(r#"f("\x00007d");"#, r"\x00007d", "write `}` in");
        assert_fix(r#"f("\1751");"#, r"\175", "write `}` in");
        assert_fix(r#"f("\u007dA");"#, r"\u007d", "write `}` in");
    }

    #[test]
    fn warns_when_the_plain_character_would_join_the_previous_escape() {
        assert_fix(r#"f("\x01\x42");"#, r"\x42", "continue with \"B\"");
        assert_fix(r#"f("\1\060");"#, r"\060", "continue with \"0\"");
        assert_fix(r#"f("\001\060");"#, r"\060", "write `0` in");
        assert_fix(r#"f("\x01\x7d");"#, r"\x7d", "write `}` in");
    }

    #[test]
    fn ignores_comments_raw_strings_and_suppressed_lines() {
        for src in [
            "// don't use '\\x7d'\n",
            "// continued \\\n '\\x7d'\n",
            "/* '\\x7d'\n \"\\x7d\" */\n",
            "auto s = R\"(\\x7d \")\";\n",
            "auto s = u8R\"js(\n\"\\x7d\" )\" '\n)js\";\n",
            "f('\\x7d'); // nolint\n",
        ] {
            assert!(hits(src).is_empty(), "{src}: {:?}", hits(src));
        }
    }

    #[test]
    fn resumes_after_comments_raw_strings_and_continued_literals() {
        assert_eq!(hits("auto s = R\"(\n\")\"; f('\\x7d');\n")[0].0, 2);
        assert_eq!(hits("/* ' */ f('\\x7d');\n").len(), 1);
        assert_eq!(hits("f(\"a // \\\n\\x7d\");\n")[0].0, 2);
        assert_eq!(hits("f(\"a\\\r\n\\x7d\");\r\n")[0].0, 2);
        assert_eq!(hits("f(u8'a', 1'000, '\\x7d');\n").len(), 1);
    }

    #[test]
    fn applies_to_the_portal_protocol_file_only() {
        let root = Path::new("/repo");
        assert!(PrintableEscapeChecker.should_process_file(PATH, root));
        assert!(PrintableEscapeChecker.should_process_file(&format!("/repo/{PATH}"), root));
        assert!(!PrintableEscapeChecker
            .should_process_file("/repo/src/fl/net/wifi_portal/protocol.h", root));
        assert!(!PrintableEscapeChecker.should_process_file("/repo/src/fl/net/http.cpp.hpp", root));
    }
}
