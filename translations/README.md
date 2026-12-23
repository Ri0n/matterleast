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
third-party code, generated build output and the separate terminal frontend.
Maintain TUI translations in `translations/terminal/<locale>.ts`. TUI builds
combine this catalog with the shared one at compile time. Existing translations and obsolete
entries are retained by lupdate. Paths in TS location elements are relative to
the catalog, with absolute source line numbers for Qt Linguist.

Open a `matterleast_<locale>.ts` file in Qt Linguist to translate it. Keep source
strings, contexts, placeholders and plural forms intact. The English catalog is
the source inventory, not a completed translation.

## Building and loading translations

Client builds require the matching Qt LinguistTools CMake component (Debian/Ubuntu:
`qttools5-dev` or `qt6-tools-dev`; Fedora Qt 6: `qt6-qttools-devel`).
`lrelease -nounfinished` compiles each non-English TS as a build dependency;
the English source inventory is not shipped as a translation. Headless builds
need no LinguistTools. Android uses the host Qt tools, not an Android executable.

Linux desktop packages install the compiled catalogs in the GNUInstallDirs
locale directory, for example `/usr/share/locale/ru/LC_MESSAGES/matterleast.qm`.
The loader resolves it relative to the executable so custom prefixes and
AppImages work too; the build tree uses `locale/<language>/LC_MESSAGES/`.
Windows and the Quick frontend embed the same compiled catalogs in Qt resources
under `:/matterleast/locale/`, including in the Android APK. The resource is
not compressed by host rcc, avoiding a Zstd dependency on Android Qt builds
without Zstd support. No separate files or storage permissions are needed there.

The shared QtCore loader installs one application translator before runtime and
UI construction, follows the OS UI language preferences at startup, and falls
back to English if no preferred catalog is available. Settings → Appearance →
Language (after restart) is shared by Widgets and Quick: System (default), English,
or Русский. The setting is persisted on Save/OK; reopening the process applies
it before UI construction. System restores OS UI-language preference order;
an explicit language bypasses that order without changing regional formatting.
Use `--debug-log` or `QT_LOGGING_RULES=mattermost.translations.info=true` to inspect
the locale, UI language list, requested preference and loaded catalog or fallback.
Native Android Java/XML resource localization and Qt-provided standard dialog
translations remain outside the MatterLeast catalog.

The initial Russian catalog is fully translated (1961 messages, including 13
plural messages with three Russian forms each). Qt Linguist review in the
running UI is still needed. The read-only translations CI compiles the catalogs
with lrelease; it does not modify source files or publish translations.

## Contextual translation review

Translate each Qt context independently. In Russian, sidebar mute is
«Заглушённые» / «Заглушить разговор», not an audio state; call mute refers to
microphone state. Navigation Forward is «Вперёд», message Forward is
«Переслать». Media Remote means «На сервере», not deleted media. Prefer explicit
`QCoreApplication::translate` for settings choices: nesting
`QT_TRANSLATE_NOOP` in a helper call may hide entries from lupdate. Verify both
catalog coverage and the actual localized UI; a finished TS is not proof of
semantic correctness.
