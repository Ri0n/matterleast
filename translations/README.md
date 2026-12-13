# MatterLeast translations

Qt Linguist TS catalogs live here. The source language is English; both the
desktop Widgets and mobile Quick frontends use the same catalog, including
shared C++ code, Designer forms and bundled native plugins.

## Update or create catalogs

Install Qt Linguist Tools (prefer Qt 6), then run from the repository root:

```sh
python3 scripts/update-translations.py
python3 scripts/update-translations.py de pl zh_CN
# For a specific Qt installation:
python3 scripts/update-translations.py --lupdate /path/to/Qt/bin/lupdate ru
```

The first command updates all existing catalogs, or creates English and Russian
catalogs on an empty checkout. Explicit locale codes create or update only those
catalogs. The script uses the tracked application/plugin source files, including
QML and .ui, independently of the configured build target. It excludes tests,
third-party code and generated build output. Existing translations and obsolete
entries are retained by lupdate. Paths in TS location elements are relative to
the catalog, with absolute source line numbers for Qt Linguist.

Open a `matterleast_<locale>.ts` file in Qt Linguist to translate it. Keep source
strings, contexts, placeholders and plural forms intact. The English catalog is
the source inventory, not a completed translation.

This is the extraction stage only. Compiling QM files, loading them at runtime,
language selection, packaging and translation-service integration are separate
follow-up tasks. Android Java/XML platform resources are outside this Qt catalog.

The initial Russian catalog is fully translated (1961 messages, including 13
plural messages with three Russian forms each). Qt Linguist review in the
running UI is still needed. The read-only translations CI compiles the catalogs
with lrelease; it does not modify source files or publish translations.
