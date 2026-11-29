# SPDX-License-Identifier: MIT
# Copyright (c) 2026 Sergei Ilinykh
"""Verify the explicit production source manifest without requiring Qt."""

import pathlib
import subprocess
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[1]
MODULE = ROOT / "cmake" / "MatterLeastDesktopSources.cmake"


class SourceOwnershipTest(unittest.TestCase):
    def cmake(self, script, success=True):
        with tempfile.TemporaryDirectory() as directory:
            path = pathlib.Path(directory) / "test.cmake"
            path.write_text(
                'cmake_minimum_required(VERSION 3.16)\n'
                f'include("{MODULE.as_posix()}")\n' + script,
                encoding="utf-8",
            )
            result = subprocess.run(
                ["cmake", "-P", str(path)], capture_output=True, text=True
            )
        self.assertEqual(result.returncode == 0, success, result.stdout + result.stderr)
        return result.stdout + result.stderr

    def test_full_manifest_and_legacy_selection(self):
        models = (ROOT / "cmake" / "MatterLeastModels.cmake").read_text()
        # Read only the source-list declaration; the rest creates Qt targets.
        declaration = models.split("add_library(", 1)[0]
        declaration = declaration.replace(
            "${CMAKE_CURRENT_SOURCE_DIR}", ROOT.as_posix()
        )
        self.cmake(declaration + f'''
set(root "{ROOT.as_posix()}")
matterleast_validate_desktop_source_ownership("${{root}}")
file(GLOB_RECURSE original RELATIVE "${{root}}" "${{root}}/sources/*.cpp")
list(FILTER original EXCLUDE REGEX "(^|/)deprecated/")
list(FILTER original EXCLUDE REGEX "(^|/)update/win/")
list(FILTER original EXCLUDE REGEX "(^|/)spellcheck/")
list(REMOVE_ITEM original sources/main.cpp sources/ai/McpStdioBridge.cpp)
foreach(model IN LISTS MATTERLEAST_MODEL_SOURCES)
    file(RELATIVE_PATH relative "${{root}}" "${{model}}")
    list(REMOVE_ITEM original "${{relative}}")
endforeach()
foreach(ai OFF ON)
    foreach(update OFF ON)
        set(expected ${{original}})
        if(NOT ai)
            list(FILTER expected EXCLUDE REGEX "(^|/)ai/")
        endif()
        if(NOT update)
            list(REMOVE_ITEM expected sources/update/WindowsUpdateController.cpp)
        endif()
        matterleast_select_desktop_mixed_sources(actual "${{ai}}" "${{update}}")
        list(SORT expected)
        list(SORT actual)
        if(NOT "${{actual}}" STREQUAL "${{expected}}")
            message(FATAL_ERROR "Source selection differs: AI=${{ai}} update=${{update}}")
        endif()
    endforeach()
endforeach()
''')

    def test_coverage_and_duplicate_detection(self):
        with tempfile.TemporaryDirectory() as directory:
            root = pathlib.Path(directory)
            (root / "sources" / "deprecated").mkdir(parents=True)
            (root / "sources" / "a.cpp").touch()
            (root / "sources" / "deprecated" / "old.cpp").touch()
            prefix = f'matterleast_check_source_ownership("{root.as_posix()}" '
            self.cmake(prefix + 'sources/a.cpp)')
            self.assertIn(
                "Duplicate production source ownership",
                self.cmake(prefix + "sources/a.cpp sources/a.cpp)", False),
            )
            self.assertIn(
                "sources/missing.cpp",
                self.cmake(prefix + "sources/a.cpp sources/missing.cpp)", False),
            )
            (root / "sources" / "new.cpp").touch()
            self.assertIn(
                "sources/new.cpp",
                self.cmake(prefix + "sources/a.cpp)", False),
            )


if __name__ == "__main__":
    unittest.main()
