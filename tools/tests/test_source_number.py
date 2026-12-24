import os
import tempfile
import unittest
from pathlib import Path

import source_number


class SourceNumberTest(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self._tmp.cleanup)
        self.tmp = Path(self._tmp.name)

    def tree(self, name, files):
        for file_name, data in files.items():
            path = self.tmp / name / file_name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
        return [("runtime", self.tmp / name)]

    def test_the_place_of_the_folder_and_line_ends_do_not_count(self):
        first = self.tree("first", {"a.cpp": b"int a;\nint b;\n", "sub/b.h": b"#pragma once\n"})
        second = self.tree("second", {"sub/b.h": b"#pragma once\r\n", "a.cpp": b"int a;\r\nint b;\r\n"})
        self.assertEqual(source_number.source_number(first), source_number.source_number(second))

    def test_contents_and_names_count(self):
        numbers = {source_number.source_number(self.tree(str(i), files)) for i, files in enumerate((
            {"a.cpp": b"int a;", "b.cpp": b"int b;"},
            {"a.cpp": b"int a;", "b.cpp": b"int c;"},
            {"a.cpp": b"int a;", "c.cpp": b"int b;"},
            # The same bytes in the same order, with the border between the files at another place.
            {"a.cpp": b"int a;int", "b.cpp": b" b;"},
            {"a.cpp": b"int a;"},
        ))}
        self.assertEqual(len(numbers), 5)

    def test_other_files_do_not_count(self):
        plain = self.tree("plain", {"a.cpp": b"int a;"})
        full = self.tree("full", {"a.cpp": b"int a;", "a.cpp.orig": b"int b;", "sources.cmake": b"C:/somewhere"})
        self.assertEqual(source_number.source_number(plain), source_number.source_number(full))

    def test_an_empty_folder_is_an_error(self):
        (self.tmp / "empty").mkdir()
        with self.assertRaises(FileNotFoundError):
            source_number.source_number([("runtime", self.tmp / "empty")])

    def test_the_file_is_only_written_when_the_number_changes(self):
        out = self.tmp / "made" / "source_number.cpp"
        generated = self.tree("generated", {"chunk.c": b"void f(void) {}\n"})[0][1]
        arguments = ["--out", str(out), "--generated", str(generated)]
        self.assertEqual(source_number.main(arguments), 0)
        text = out.read_text(encoding="utf-8")
        self.assertRegex(text, r"kSourceNumber = 0x[0-9a-f]{16}ull;")
        os.utime(out, (1, 1))
        self.assertEqual(source_number.main(arguments), 0)
        self.assertEqual(out.stat().st_mtime, 1)
        (generated / "chunk.c").write_bytes(b"void g(void) {}\n")
        self.assertEqual(source_number.main(arguments), 0)
        self.assertNotEqual(out.read_text(encoding="utf-8"), text)

    def test_every_source_of_the_runtime_is_of_a_known_kind(self):
        # A new kind of source that is not in KINDS would let two different programs pass for the same one.
        for name in source_number.FOLDERS:
            others = {path.suffix for path in (source_number.ROOT / name).rglob("*") if path.is_file()}
            self.assertEqual(others - source_number.KINDS, set())


if __name__ == "__main__":
    unittest.main()
