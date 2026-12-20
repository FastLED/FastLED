"""Opt-in regression for the scalar video source guard.

Run with: uv run --no-sync python -m unittest tools.test_scale8_video
"""

import re
import unittest

from tools.scale8_video import HELPERS, PLATFORMS, TARGETS, check_source


class ActiveScalarSourceTest(unittest.TestCase):
    def test_inactive_unsigned_definition_cannot_hide_signed_body(self) -> None:
        for header, prefix, _bits in TARGETS:
            source = (PLATFORMS / header).read_text(encoding="utf-8")
            for name in HELPERS:
                check_source(source, prefix, name)
                pattern = rf"{prefix}\s+(?:u8|void)\s+{name}\s*\([^)]*\)\s*FL_NO_EXCEPT\s*\{{[^{{}}]*\}}"
                match = re.search(pattern, source)
                self.assertIsNotNone(match, (header, name))
                assert match is not None
                definition = match.group()
                signed = definition.replace("(unsigned)i", "(int)i")
                self.assertNotEqual(definition, signed)
                for opening, closing in (
                    ("#if 0\n", "\n#endif"),
                    ("/*\n", "\n*/"),
                    ('const char *old = R"(\n', '\n)";'),
                ):
                    with self.subTest(header=header, name=name, inactive=opening):
                        replacement = opening + definition + closing + "\n" + signed
                        mutated = (
                            source[: match.start()]
                            + replacement
                            + source[match.end() :]
                        )
                        with self.assertRaises(ValueError):
                            check_source(mutated, prefix, name)


if __name__ == "__main__":
    unittest.main()
