"""Read-only C++ reachability audit. See README.md for the conservative root policy."""
import argparse
import json
import os
import re
import shlex
import sys
import xml.etree.ElementTree as ET
from collections import defaultdict
from functools import lru_cache
from pathlib import Path

from clang import cindex as clang

K = clang.CursorKind
FUNCTIONS = {K.FUNCTION_DECL, K.CXX_METHOD, K.CONSTRUCTOR, K.DESTRUCTOR, K.CONVERSION_FUNCTION}
REFERENCES = {K.CALL_EXPR, K.DECL_REF_EXPR, K.MEMBER_REF_EXPR, K.MEMBER_REF, K.TYPE_REF}
CLASSES = {K.CLASS_DECL, K.STRUCT_DECL}
EMPLACEMENT = {"emplace", "emplace_back", "emplace_front", "emplace_hint", "try_emplace"}
TEST = re.compile(r"(^|/)(tests?|testing)/")
SUPPORT = re.compile(r"^\s*///?\s*@test-support\b(.*)$")
DYNAMIC = re.compile(r'\b(?:Q_PROPERTY|SIGNAL|SLOT)\s*\(([^)]*)\)|"([a-zA-Z_]\w*)"')


def reachable(edges, roots):
    seen = set(roots)
    pending = list(seen)
    while pending:
        for target in edges.get(pending.pop(), ()):
            if target not in seen:
                seen.add(target)
                pending.append(target)
    return seen


def cycles(edges, nodes):
    """Kosaraju restricted to candidates, without a recursion depth limit."""
    reverse = defaultdict(set)
    order, seen = [], set()
    for start in sorted(nodes):
        stack = [(start, False)]
        while stack:
            node, done = stack.pop()
            if done:
                order.append(node)
            elif node not in seen:
                seen.add(node)
                stack.append((node, True))
                for target in edges.get(node, ()):
                    if target in nodes:
                        reverse[target].add(node)
                        stack.append((target, False))
    groups = {}
    while order:
        node = order.pop()
        if node in seen:
            group = reachable(reverse, [node]) & seen
            seen -= group
            if len(group) > 1 or node in reverse[node]:
                members = sorted(group)
                for member in group:
                    groups[member] = members
            for member in group:
                reverse.pop(member, None)
    return groups


def arguments(row):
    args = iter(row.get("arguments") or shlex.split(row["command"]))
    if Path(next(args)).name in ("ccache", "sccache"):
        next(args)
    for arg in args:
        if arg in ("-o", "-MF", "-MT", "-MQ"):
            next(args)
        elif arg not in ("-c", "-MD", "-MMD", row["file"]):
            yield arg


def qualified(cursor):
    parts = [cursor.displayname]
    parent = cursor.semantic_parent
    while parent and parent.kind != K.TRANSLATION_UNIT:
        parts.append(parent.spelling or "(anonymous)")
        parent = parent.semantic_parent
    return "::".join(reversed(parts))


def cppcheck_row(row, root):
    """Keep project includes. Use Cppcheck's Qt model for external headers."""
    directory = Path(row["directory"])
    command = ["c++"]
    args = iter(arguments(row))
    for arg in args:
        if arg in ("-I", "-isystem"):
            include = next(args)
        elif arg.startswith("-I"):
            include = arg[2:]
        elif arg.startswith("-isystem"):
            include = arg[len("-isystem"):]
        else:
            command.append(arg)
            continue
        if (directory / include).resolve().is_relative_to(root):
            command.append("-I" + include)
    return dict(directory=str(directory), file=row["file"],
                command=shlex.join(command + ["-c", row["file"]]))


class Audit:
    def __init__(self, root, builds, public):
        self.root, self.builds, self.public = root, builds, public
        self.symbols = {}
        self.support = {}
        self.marked_files = set()
        self.bindings = defaultdict(set)
        self.edges = [defaultdict(set), defaultdict(set)]
        self.roots = [defaultdict(set), defaultdict(set)]
        self.dynamic = [set(), set()]
        self.errors = []
        self.parsed = set()
        self.units = [0, 0]

    @lru_cache(None)
    def local(self, filename):
        path = Path(filename).resolve()
        if not path.is_relative_to(self.root) or any(path.is_relative_to(b) for b in self.builds):
            return None
        rel = path.relative_to(self.root).as_posix()
        if rel != "third_party" and not rel.startswith("third_party/"):
            return rel

    @lru_cache(None)
    def lines(self, path):
        text = (self.root / path).read_text(errors="replace")
        self.parsed.add(path)
        lines = text.splitlines()
        names = self.dynamic[bool(TEST.search(path))]
        if "@test-support" in text and not TEST.search(path):
            for number, line in enumerate(lines, 1):
                marker = SUPPORT.match(line)
                if marker:
                    self.marked_files.add(path)
                    self.support[path, number] = marker[1].strip()
                    # A rationale can mention Qt macros or quoted method names.
                    lines[number - 1] = ""
            text = "\n".join(lines)
        for match in DYNAMIC.finditer(text):
            names.update(re.findall(r"\w+", match[1] or match[2]))
        return lines

    @lru_cache(None)
    def sections(self, path):
        current = ""
        result = {}
        for number, line in enumerate(self.lines(path), 1):
            if re.match(r"^\s*(?:public|private|protected|signals|Q_SIGNALS)\b[^;{}]*:", line):
                current = line
            elif re.match(r"^\s*};", line):
                current = ""
            result[number] = current
        return result

    def targets(self, cursor):
        ref = cursor.referenced
        if not ref or not ref.location.file:
            return
        if self.local(ref.location.file.name):
            yield ref.get_usr()
            return
        if (cursor.kind != K.CALL_EXPR or ref.spelling not in EMPLACEMENT
                or not ref.location.is_in_system_header):
            return

        # Follow instantiated library calls only until they re-enter project code.
        # Keep the original caller so an unused factory cannot root a constructor.
        pending, seen = [ref], set()
        while pending:
            method = pending.pop()
            key = method.get_usr()
            if not key or key in seen:
                continue
            seen.add(key)
            body = method.get_definition()
            if not body:
                continue
            for node in body.walk_preorder():
                if node.kind != K.CALL_EXPR:
                    continue
                callee = node.referenced
                if not callee or not callee.location.file:
                    continue
                if self.local(callee.location.file.name):
                    yield callee.get_usr()
                elif callee.location.is_in_system_header:
                    pending.append(callee)

    def walk(self, cursor, test, owner=None):
        location = cursor.location
        path = self.local(location.file.name) if location.file else None
        if location.file and not path:
            return
        kind = cursor.kind
        if path and kind in FUNCTIONS | CLASSES | {K.FIELD_DECL}:
            key = cursor.get_usr()
            if not key:
                return
            lines = self.lines(path)
            line = location.line
            # Bind before skipping forward declarations. The USR identifies
            # the same overload across headers, definitions and repeated TUs.
            if kind in FUNCTIONS and not test and path in self.marked_files:
                marker = (path, cursor.extent.start.line - 1)
                if marker in self.support:
                    self.bindings[marker].add(key)
            if (kind == K.STRUCT_DECL and cursor.spelling == "QPrivateSignal"
                    and re.match(r"Q_OBJECT\b", lines[line-1][location.column-1:])):
                return
            prefix = "\n".join(lines[max(0, line-2):line])
            section = self.sections(path).get(line, "")
            signal = kind == K.CXX_METHOD and ("Q_SIGNAL " in prefix or
                                                re.search(r"\b(?:signals|Q_SIGNALS)\s*:", section))
            if self.public.search(path) or re.search(r"\w+_EXPORT\b", prefix):
                self.roots[test][key].add("public/export")
            if kind in CLASSES and any("Q_PLUGIN_METADATA" in s or "QML_ELEMENT" in s
                                       for s in lines[line-1:cursor.extent.end.line]):
                self.roots[test][key].add("plugin/QML registration")
            if not cursor.is_definition() and not signal:
                if re.search(r"\bQ_(?:INVOKABLE|SLOT)\b", prefix) or re.search(r"\b(?:slots|Q_SLOTS)\s*:", section):
                    self.roots[test][key].add("meta-object")
                return
            if kind in FUNCTIONS:
                owner = key
                if cursor.spelling in ("main", "qMain", "WinMain") or TEST.search(path):
                    self.roots[test][key].add("entry/test")
                if (kind == K.DESTRUCTOR or cursor.is_virtual_method()
                        or re.search(r"\bQ_(?:INVOKABLE|SLOT)\b|\w+_EXPORT\b", prefix)
                        or re.search(r"\b(?:slots|Q_SLOTS)\s*:", section)):
                    self.roots[test][key].add("virtual/lifetime/meta-object")
                parent = cursor.semantic_parent
                if parent.kind in CLASSES:
                    self.edges[test][key].add(parent.get_usr())
            if kind == K.FIELD_DECL:
                self.edges[test][key].add(cursor.semantic_parent.get_usr())
            if not test and not TEST.search(path):
                self.symbols[key] = dict(name=qualified(cursor), spelling=cursor.spelling,
                    kind="signal" if signal else kind.name.lower(), path=path, line=line,
                    loc=cursor.extent.end.line - cursor.extent.start.line + 1)

        elif kind in REFERENCES:
            for target in self.targets(cursor):
                if target:
                    if owner:
                        self.edges[test][owner].add(target)
                    else:
                        self.roots[test][target].add("global or implicit reference")
        for child in cursor.get_children():
            self.walk(child, test, owner)

    def scan(self, database, output):
        index = clang.Index.create()
        production = []
        rows = json.loads(database.read_text())
        for number, row in enumerate(rows, 1):
            if number % 25 == 0:
                print(f"Command {number}/{len(rows)}, errors {len(self.errors)}", flush=True)
            directory = Path(row["directory"])
            source = (directory / row["file"]).resolve()
            path = self.local(str(source))
            if not path or source.suffix not in (".cpp", ".cc", ".cxx", ".c", ".mm"):
                continue
            test = bool(TEST.search(path) or TEST.search(row.get("output", "")))
            if not test and "output" not in row:
                args = row.get("arguments") or shlex.split(row["command"])
                test = "-o" in args and bool(TEST.search(args[args.index("-o") + 1]))
            if not test:
                production.append(cppcheck_row(row, self.root))
            os.chdir(directory)
            try:
                unit = index.parse(str(source), args=list(arguments(row)))
                errors = [str(d) for d in unit.diagnostics if d.severity >= clang.Diagnostic.Error]
                if errors:
                    self.errors.append([path, errors[:3]])
                    continue
                self.lines(path)
                self.walk(unit.cursor, test)
                self.units[test] += 1
            except clang.TranslationUnitLoadError as error:
                self.errors.append([path, [str(error)]])
            finally:
                os.chdir(self.root)
        (output / "production.json").write_text(json.dumps(production, indent=2))

    def assets(self):
        """Textual hints only. Registration and packaging do not prove runtime use."""
        files, resources, hints = {}, [], defaultdict(list)
        names = {s["spelling"] for s in self.symbols.values()}
        for folder, dirs, entries in os.walk(self.root):
            dirs[:] = sorted(d for d in dirs if not d.startswith(".") and self.local(os.path.join(folder, d)))
            for name in sorted(entries):
                path = Path(folder) / name
                rel = path.relative_to(self.root).as_posix()
                if path.suffix == ".qrc" and not TEST.search(rel):
                    for group in ET.parse(path).findall("qresource"):
                        for item in group.findall("file"):
                            alias = item.get("alias", item.text)
                            url = group.get("prefix", "").rstrip("/") + "/" + alias
                            resources.append((rel, url))
                if path.suffix not in {".qml", ".js", ".ui", ".cpp", ".cc", ".cxx", ".h", ".hpp", ".mm"}:
                    continue
                text = path.read_text(errors="replace")
                test = bool(TEST.search(rel))
                if path.suffix in {".qml", ".js", ".ui"}:
                    self.dynamic[test].update(re.findall(r"\w+", text))
                if not test:
                    files[rel] = text
                    if rel not in self.parsed:
                        for token in names.intersection(re.findall(r"\w+", text)):
                            hints[token].append(rel)
        assets = []
        for path, text in files.items():
            if path.endswith(".qml"):
                stem = Path(path).stem
                if not any(stem in other for key, other in files.items() if key != path):
                    assets.append(dict(kind="qml", path=path, name=stem, confidence="low"))
        corpus = "\n".join(files.values())
        for path, url in resources:
            if url not in corpus and f'"{Path(url).name}"' not in corpus:
                assets.append(dict(kind="resource", path=path, name=url, confidence="low"))
        return assets, hints

    def support_status(self, live, tested):
        """Classify annotations only after computing both reachability graphs."""
        accepted, issues = {}, []
        for (path, line), reason in sorted(self.support.items()):
            keys = self.bindings[path, line]
            entry = dict(path=path, line=line, reason=reason)
            if not reason:
                problem = "missing-reason"
            elif len(keys) != 1:
                problem = "ambiguous" if keys else "unbound"
            else:
                key, = keys
                entry["id"] = key
                if key not in self.symbols:
                    problem = "no-definition"
                elif key in live:
                    problem = "production-reachable"
                elif key not in tested:
                    problem = "no-test-path"
                elif key in accepted:
                    problem = "duplicate"
                else:
                    accepted[key] = entry
                    continue
            issues.append(dict(entry, problem=problem))
        return accepted, issues

    def report(self, exceptions):
        assets, hints = self.assets()
        for key, symbol in self.symbols.items():
            for test in (False, True):
                if symbol["spelling"] in self.dynamic[test]:
                    self.roots[test][key].add("dynamic name")
            if key in exceptions:
                self.roots[0][key].add(exceptions[key])
        prod = self.edges[0]
        live = reachable(prod, self.roots[0])
        combined = defaultdict(set)
        consumers = [defaultdict(set), defaultdict(set)]
        for i, graph in enumerate(self.edges):
            for caller, targets in graph.items():
                combined[caller].update(targets)
                for target in targets:
                    consumers[i][target].add(caller)
        tested = reachable(combined, self.roots[1])
        candidates = self.symbols.keys() - live
        groups = cycles(prod, candidates)
        accepted, issues = self.support_status(live, tested)
        rows, support = [], []
        for key in sorted(candidates):
            symbol = self.symbols[key]
            row = dict(symbol, id=key, status="test-only" if key in tested else "unreached",
                other_files=hints[symbol["spelling"]],
                confidence="low" if self.errors or hints[symbol["spelling"]] or not self.units[1]
                or symbol["kind"] != "function_decl" else "medium",
                production_callers=sorted(consumers[0][key]), test_callers=sorted(consumers[1][key]),
                cycle=groups.get(key, []))
            if key in accepted:
                support.append(dict(row, status="test-support", annotation=accepted[key]))
            else:
                rows.append(row)
        return dict(assets=assets, units=self.units, errors=self.errors, symbols=len(self.symbols),
                    roots=[{k: sorted(v) for k, v in g.items()} for g in self.roots],
                    test_support=support, test_support_issues=issues,
                    unmatched_exceptions=sorted(exceptions.keys() - self.symbols.keys()), candidates=rows)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("database", type=Path)
    parser.add_argument("--output", type=Path, required=True)
    parser.add_argument("--public", default=r"(^|/)(include|api|sdk)/")
    parser.add_argument("--exceptions", type=Path)
    args = parser.parse_args()
    exceptions = json.loads(args.exceptions.read_text()) if args.exceptions else {}
    if not isinstance(exceptions, dict) or not all(isinstance(v, str) and v.strip() for v in exceptions.values()):
        parser.error("exceptions must map symbol IDs to nonempty reasons")
    database, output = args.database.resolve(), args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    builds = [p for p in (database.parent, output) if p.is_relative_to(Path.cwd()) and p != Path.cwd()]
    audit = Audit(Path.cwd(), builds, re.compile(args.public))
    audit.scan(database, output)
    report = audit.report(exceptions)
    (output / "report.json").write_text(json.dumps(report, indent=2, sort_keys=True) + "\n")
    summary = [f"Production/test units {audit.units}, failed {len(audit.errors)}, "
               f"symbols {report['symbols']}, review candidates {len(report['candidates'])}"]
    summary[0] += (f", test support {len(report['test_support'])}, "
                   f"annotation issues {len(report['test_support_issues'])}")
    for issue in report["test_support_issues"]:
        summary.append("{path}:{line} @test-support {problem} {reason}".format(**issue))
    for row in report["test_support"]:
        summary.append("{path}:{line} test-support {name} — {annotation[reason]}".format(**row))
    for row in report["candidates"]:
        summary.append("{path}:{line} {status} {kind} {name} (~{loc} lines, {confidence})".format(**row)
                       + (" [cycle]" if row["cycle"] else ""))
        if row["other_files"]:
            summary.append("  Also mentioned outside the scan in " + ", ".join(row["other_files"][:3]))
    for asset in report["assets"]:
        summary.append("{path} no literal use found for {kind} {name} (low)".format(**asset))
    (output / "summary.txt").write_text("\n".join(summary) + "\n")
    print(summary[0])
    return int(bool(audit.errors) or not audit.units[0])


if __name__ == "__main__":
    sys.exit(main())
