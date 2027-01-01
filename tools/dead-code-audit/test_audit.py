"""End-to-end synthetic compilation databases, no project or Qt SDK required."""
import json
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

SCRIPT = Path(__file__).with_name("audit.py").resolve()


class AuditTest(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        for path in ("build", "tests", "api"):
            (self.root / path).mkdir()
        (self.root / "api/public.h").write_text("inline void exported() {}\n")
        (self.root / "app.cpp").write_text("""
#include "api/public.h"
#define Q_INVOKABLE
#define Q_PROPERTY(...)
#define signals public
#define slots
void first();
void second() { first(); }
void first() { second(); }
void isolated() {}
void helper() {}
void tested() { helper(); }
void live() {}
void live(int) {}
class View {
    Q_PROPERTY(int value READ current NOTIFY changed)
public:
    Q_INVOKABLE void refresh() {}
    void fromQml() {}
    void fromString() {}
    int current() { return 1; }
    virtual void paint() {}
signals:
    void changed();
    void orphan();
private slots:
    void onEvent() {}
};
int main() { live(); const char *method = "fromString"; }
""")
        (self.root / "tests/check.cpp").write_text("""
void tested();
int main() { tested(); }
""")
        (self.root / "Panel.qml").write_text("Item { Component.onCompleted: model.fromQml() }")
        rows = [dict(directory=str(self.root), file=path, arguments=["c++", "-c", path])
                for path in ("app.cpp", "tests/check.cpp")]
        (self.root / "build/compile_commands.json").write_text(json.dumps(rows))

    def audit(self, *extra, code=0):
        result = subprocess.run([sys.executable, SCRIPT, "build/compile_commands.json",
                                 "--output", "out", *extra], cwd=self.root, capture_output=True, text=True)
        self.assertEqual(result.returncode, code, result.stderr)
        return json.loads((self.root / "out/report.json").read_text())

    def test_graph(self):
        report = self.audit()
        self.assertEqual(report["units"], [1, 1])
        rows = {r["name"]: r for r in report["candidates"]}
        self.assertEqual(set(rows), {"first()", "second()", "isolated()", "tested()", "helper()",
                                     "live(int)", "View::orphan()"})
        self.assertEqual(rows["View::orphan()"]["kind"], "signal")
        self.assertEqual(rows["tested()"]["status"], "test-only")
        self.assertEqual(rows["helper()"]["status"], "test-only")
        self.assertEqual(rows["first()"]["status"], "unreached")
        self.assertEqual(len(rows["first()"]["cycle"]), 2)
        self.assertEqual(rows["first()"]["cycle"], rows["second()"]["cycle"])
        (self.root / "keep.json").write_text(json.dumps({rows["first()"]["id"]: "External callback"}))
        kept = self.audit("--exceptions", "keep.json")
        self.assertEqual([r["name"] for r in kept["candidates"] if r["cycle"]], [])

    def test_qobject_marker(self):
        (self.root / "app.cpp").write_text("""
#define Q_OBJECT struct QPrivateSignal {};
struct Generated { Q_OBJECT };
struct Written { struct QPrivateSignal {}; };
int main() {}
""")
        names = {row["name"] for row in self.audit()["candidates"]}
        self.assertNotIn("Generated::QPrivateSignal", names)
        self.assertIn("Written::QPrivateSignal", names)

    def test_emplacement(self):
        # Keep the fixture independent of the installed C++ library and sysroot.
        (self.root / "build/container.h").write_text("""
#pragma clang system_header
template<class T> struct Container {
    template<class V> void construct(V value) { T item(value); }
    template<class V> void emplace(V value) { construct(value); }
};
""")
        (self.root / "item.h").write_text("""
#include "build/container.h"
struct Record {
    explicit Record(int) {}
    explicit Record(double) {}
    explicit Record(char) {}
};
""")
        (self.root / "app.cpp").write_text("""
#include "item.h"
void unused() { Container<Record>().emplace('a'); }
int main() { Container<Record>().emplace(1); }
""")
        (self.root / "tests/check.cpp").write_text("""
#include "../item.h"
int main() { Container<Record>().emplace(1.5); }
""")
        rows = {row["name"]: row for row in self.audit()["candidates"]}
        self.assertNotIn("Record::Record(int)", rows)
        self.assertEqual(rows["Record::Record(double)"]["status"], "test-only")
        self.assertEqual(rows["Record::Record(char)"]["status"], "unreached")
        self.assertIn(rows["unused()"]["id"], rows["Record::Record(char)"]["production_callers"])

    def test_assets_and_unscanned_platform(self):
        (self.root / "platform.cpp").write_text("void callback() { isolated(); }")
        (self.root / "assets.qrc").write_text(
            '<RCC><qresource prefix="/ui"><file alias="icon">shape.svg</file>'
            '<file alias="old">unused.svg</file></qresource></RCC>')
        (self.root / "Main.qml").write_text('Panel { property url image: "qrc:/ui/icon" }')
        report = self.audit()
        self.assertEqual({a["name"] for a in report["assets"]}, {"Main", "/ui/old"})
        row = next(r for r in report["candidates"] if r["name"] == "isolated()")
        self.assertEqual(row["other_files"], ["platform.cpp"])
        self.assertEqual(row["confidence"], "low")

    def test_incomplete(self):
        (self.root / "tests/check.cpp").write_text('#include "missing.h"')
        report = self.audit(code=1)
        self.assertEqual(report["errors"][0][0], "tests/check.cpp")
        self.assertTrue(all(r["confidence"] == "low" for r in report["candidates"]))


if __name__ == "__main__":
    unittest.main()
