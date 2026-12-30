import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path


SCRIPT = Path(__file__).resolve().parents[1] / "localize.py"
sys.path.insert(0, str(SCRIPT.parent))
import localize  # noqa: E402

sys.path.pop(0)

BASE_C = """void Show(void)
{
    PhSetDialogItemText(hwnd, IDC_TYPE, L"Type");
    AddNode(tree, PhCreateString(L"Type"));
    PhAddListViewGroup(list, 1, L"Energy (uJ)");
}
"""


class ReconcileTests(unittest.TestCase):
    def make_repository(self, items, files):
        temporary = tempfile.TemporaryDirectory()
        self.addCleanup(temporary.cleanup)
        root = Path(temporary.name)
        for name, text in files.items():
            (root / name).write_bytes(text.encode("utf-8"))
        groups = [
            {"id": name.replace(".", "-"), "path": name, "context": context, "items": entries}
            for name, context, entries in items
        ]
        catalog = root / "catalog.json"
        data = {"schema": 1, "locale": "zh-CN", "translations": [], "groups": groups}
        catalog.write_bytes(localize.dump_catalog(data).encode("utf-8"))
        self.git(root, "init", "-q")
        self.git(root, "add", ".")
        self.git(
            root, "-c", "user.name=test", "-c", "user.email=test@example.invalid",
            "-c", "commit.gpgsign=false", "commit", "-q", "-m", "base",
        )
        return root, catalog

    def git(self, root, *arguments):
        subprocess.run(["git", "-C", str(root), "-c", "core.autocrlf=false", *arguments], check=True)

    def run_cli(self, root, catalog, *arguments):
        return subprocess.run(
            [sys.executable, "-X", "utf8", str(SCRIPT), *arguments, "--root", str(root), "--catalog", str(catalog)],
            capture_output=True, check=False, encoding="utf-8",
        )

    def make_default(self):
        return self.make_repository(
            [("demo.c", 'L"{text}"', [
                {"id": "type", "source": "Type", "translation": "类型", "expected": 2},
                {"id": "energy", "source": "Energy (uJ)", "translation": "能耗（μJ）"},
            ])],
            {"demo.c": BASE_C},
        )

    def items(self, catalog):
        data = json.loads(catalog.read_text(encoding="utf-8"))
        return {item["id"]: item for group in data["groups"] for item in group["items"]}

    def test_unchanged_tree_leaves_catalog_untouched(self):
        root, catalog = self.make_default()
        before = catalog.read_bytes()
        result = self.run_cli(root, catalog, "reconcile")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(catalog.read_bytes(), before)

    def test_translates_known_and_display_uses_but_keeps_program_logic(self):
        root, catalog = self.make_default()
        source = root / "demo.c"
        source.write_bytes(
            BASE_C.replace(
                "}\n",
                '    AddNode(tree, PhCreateString(L"Type"));\n'
                '    PhAddListViewColumn(list, 0, 0, 0, LVCFMT_LEFT, 100, L"Type");\n'
                '    if (PhEqualString2(item->TypeName, L"Type", TRUE)) return;\n'
                '    PhShowError(hwnd, L"%s", PhFindEntry(table, L"Type"));\n'
                '    Mystery(L"Type");\n}\n',
            ).encode("utf-8")
        )
        self.assertNotEqual(self.run_cli(root, catalog, "check").returncode, 0)

        result = self.run_cli(root, catalog, "reconcile")
        self.assertEqual(result.returncode, 0, result.stderr)
        item = self.items(catalog)["type"]
        self.assertEqual(item["expected"], 4)
        self.assertEqual(
            item["keep"],
            ["PhEqualString2#1", "PhShowError#2 > PhFindEntry#1", "Mystery#0"],
        )
        self.assertIn("demo.c:10", result.stdout)

        original = source.read_bytes()
        self.assertEqual(self.run_cli(root, catalog, "check", "--state", "source").returncode, 0)
        self.assertEqual(self.run_cli(root, catalog, "apply").returncode, 0)
        translated = source.read_text(encoding="utf-8")
        self.assertEqual(translated.count('L"类型"'), 4)
        self.assertIn('PhEqualString2(item->TypeName, L"Type", TRUE)', translated)
        self.assertIn('Mystery(L"Type")', translated)
        self.assertEqual(self.run_cli(root, catalog, "check", "--state", "translated").returncode, 0)
        self.assertEqual(self.run_cli(root, catalog, "revert").returncode, 0)
        self.assertEqual(source.read_bytes(), original)

    def test_logic_use_replacing_a_display_use_is_kept(self):
        root, catalog = self.make_default()
        (root / "demo.c").write_bytes(
            BASE_C.replace(
                'PhSetDialogItemText(hwnd, IDC_TYPE, L"Type");',
                'if (PhEqualString2(name, L"Type", TRUE)) return;',
            ).encode("utf-8")
        )
        self.assertEqual(self.run_cli(root, catalog, "reconcile").returncode, 0)
        item = self.items(catalog)["type"]
        self.assertNotIn("expected", item)
        self.assertEqual(item["keep"], ["PhEqualString2#1"])

    def test_lowers_count_and_drops_vanished_text(self):
        root, catalog = self.make_default()
        (root / "demo.c").write_bytes(
            BASE_C.replace('    AddNode(tree, PhCreateString(L"Type"));\n', "")
            .replace("Energy (uJ)", "Energy").encode("utf-8")
        )
        report = root / "report.md"
        result = self.run_cli(root, catalog, "reconcile", "--report", str(report))
        self.assertEqual(result.returncode, 0, result.stderr)
        items = self.items(catalog)
        self.assertEqual(list(items), ["type"])
        self.assertNotIn("expected", items["type"])
        self.assertIn("能耗（μJ）", report.read_text(encoding="utf-8"))
        self.assertEqual(self.run_cli(root, catalog, "check", "--state", "source").returncode, 0)

    def test_resource_scripts_are_always_display_text(self):
        root, catalog = self.make_repository(
            [("demo.rc", '"{text}"', [{"id": "name", "source": "Name:", "translation": "名称："}])],
            {"demo.rc": '    LTEXT "Name:",IDC_A,0,0,1,1\n'},
        )
        (root / "demo.rc").write_bytes(b'    LTEXT "Name:",IDC_A,0,0,1,1\n    LTEXT "Name:",IDC_B,0,9,1,1\n')
        self.assertEqual(self.run_cli(root, catalog, "reconcile").returncode, 0)
        self.assertEqual(self.items(catalog)["name"]["expected"], 2)

    def test_refuses_to_drop_a_large_part_of_the_catalog(self):
        count = localize.MAX_DROPPED_RULES + 1
        root, catalog = self.make_repository(
            [("demo.c", 'L"{text}"', [
                {"id": f"n{i}", "source": f"Name {i}", "translation": f"名称 {i}"} for i in range(count)
            ])],
            {"demo.c": "".join(f'    Add(L"Name {i}");\n' for i in range(count))},
        )
        before = catalog.read_bytes()
        (root / "demo.c").unlink()
        result = self.run_cli(root, catalog, "reconcile")
        self.assertEqual(result.returncode, 1)
        self.assertIn("moved or renamed", result.stderr)
        self.assertEqual(catalog.read_bytes(), before)

    def test_usage_key_ignores_string_contents_comments_and_nesting(self):
        def key(text, literal='L"X"'):
            return localize.usage_key(localize.mask_code(text), text.index(literal) + 1)

        self.assertEqual(key('a(); Outer(b, Inner(c[1], L"),(", L"X"), 2);'), "Outer#1 > Inner#2")
        self.assertEqual(key('{ value = flag ? L"X" : L"Y"; }'), "=value")
        self.assertEqual(key('if (a) { b(); }\n return L"X";'), "return")
        self.assertEqual(key('PCWSTR Names[] = { { 1, L"A" }, { 2, L"X" } };'), "Names[]")
        self.assertEqual(key('// Call(L"X");\n'), "comment")
        self.assertEqual(key('a == L"X";'), "unknown")


if __name__ == "__main__":
    unittest.main()
