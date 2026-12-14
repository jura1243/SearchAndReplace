# SearchAndReplace — a search-and-replace-in-files plugin for far2l

*Русская версия: [README.md](README.md)*

**Version:** 1.3

Search for text in files and replace it with another: plain text or regular
expressions, case-insensitive matching, `.bak` backups, match-count preview
before writing.

## Features

- Invoked from the plugins menu: **F11 → "Search and replace..."**
- Processes the **selected files** of the active panel; if nothing is
  selected — the file under the cursor. **Selected directories** (or the
  directory under the cursor) are traversed **recursively** — all files
  inside are processed, including nested subdirectories; `..` and `.` are
  skipped
- **All matches** in each file are replaced; a file is rewritten only if its
  content actually changed
- Dialog checkboxes:
  - **Case insensitive** — Latin, all Cyrillic (including `ё`/`Ё`,
    Ukrainian/Belarusian/Serbian letters), Latin-1; works regardless of
    the locale, in UTF-8 and in CP1251/CP866/KOI8-R
  - **Regular expression** — regex search (ECMAScript); the replacement
    supports `$1`, `$2` (capture groups) and `$&` (whole match)
  - **Backup copy .bak** — the original file is saved as `name.bak` before
    replacing; an existing copy is **never overwritten** (the file is skipped
    with an error)
  - **Subdirectories** — recursive traversal of selected directories;
    **on by default**, when off directories are skipped. The
    "Files to process" counter updates when the checkbox is toggled
- The **"Preview"** button shows the match count for each file **without
  writing**, so you can check the result in advance
- The fields and checkboxes are remembered between runs
  (`~/.config/far2l/plugins/searchandreplace/config.ini`); the fields have a history
- After the work the panel is updated and a summary is shown: files changed,
  replacements made, files without matches, errors

## Encodings

| Codepage | Plain text | Case insensitive | Regex |
|---|---|---|---|
| UTF-8 | yes | Latin, all Cyrillic (U+0400–U+052F), Latin-1 | yes |
| CP1251 | yes, incl. Cyrillic | Latin + Russian А-Я, Ё/ё | no |
| CP866 | yes, incl. Cyrillic | Latin + Russian А-Я, Ё/ё | no |
| KOI8-R | yes, incl. Cyrillic | Latin + Russian А-Я, Ё/ё | no |

- **UTF-8** — fully supported: plain text and regex, case-insensitive
  matching for Latin and all Cyrillic (Russian, Ukrainian, Belarusian,
  Serbian letters).
- **Other encodings** — byte-wise processing without regex. Cyrillic is
  supported in **CP1251**, **CP866** and **KOI8-R**: the search and
  replacement are encoded into the file's codepage. The codepage is
  detected by the first match: CP1251 → CP866 → KOI8-R. Characters missing
  from all of these codepages are not found.
- In byte-wise mode "Case insensitive" folds Latin and **Russian** letters
  (А-Я, Ё/ё) according to each codepage's layout. Other Cyrillic letters
  (e.g. Ukrainian `і`, `є`, `ї` in CP1251) are matched case-sensitively.
- Regex is unavailable for non-UTF-8 files (the file is skipped with a
  "not UTF-8" error).

## Regex

With the "Regular expression" checkbox the "Search for" field is a regular
expression (ECMAScript syntax, `std::wregex`), and the "Replace with" field is
a replacement string with `$1`, `$2`, `$&` substitutions. Without the checkbox
both fields are plain text; `$` and `\` are not special.

A `std::wregex` limitation: the `\w`, `\d`, `\b` classes work with ASCII;
for Cyrillic specify ranges explicitly: `[а-яА-ЯёЁ]`.

| Search (regex) | Replacement | Before | After |
|---|---|---|---|
| `\d+` | `N` | `abc123def45` | `abcNdefN` |
| `(foo) (bar)` | `$2-$1` | `foo bar` | `bar-foo` |
| `\s+` | `_` | `my file` | `my_file` |
| `привет` (case insensitive) | `бонжур` | `ПРИВЕТ мир` | `бонжур мир` |

## Localization

The plugin interface is translated into English and Russian. The translation
files live in `configs/plug/` and are copied next to the plugin module at
build time (`Plugins/SearchAndReplace/plug/`):

| File | Language |
|---|---|
| `SearchAndReplaceEng.lng` | English (fallback if the far2l language is not supported) |
| `SearchAndReplaceRus.lng` | Russian |

The language is chosen automatically by the current far2l interface language
(Settings → Main settings → Language). The `.lng` strings follow the order of
the `M*` enum in `src/SearchAndReplace.cpp` — when adding new strings the
order must match in both files and in the enum.

**Help (F1):** press **F1** in the plugin dialog — the built-in far2l help
opens with a description of the dialog, encodings and regex. Help files:
`configs/plug/SearchAndReplaceEng.hlf` and `SearchAndReplaceRus.hlf`
(topic `Contents`, the language is chosen by the far2l help language).

## Building

From the far2l repository root:

```bash
cmake -B _build -DCMAKE_BUILD_TYPE=Release
cmake --build _build --target SearchAndReplace
```

If the build directory is already configured (like `_build` in this
repository), the second command is enough (after reconfiguring with
`cmake -B _build` when the plugin is added for the first time).

Build result:

```
_build/install/Plugins/SearchAndReplace/plug/SearchAndReplace.far-plug-wide
```

Disable the plugin at build time: `-DSEARCHANDREPLACE=no`.

## Installation and launching

far2l looks for plugins **relative to its own location**: the `Plugins`
directory next to far2l is scanned recursively (`*.far-plug-*` files).

### Option 1: run the built far2l (the easiest)

The build already puts the plugin where it belongs:

```bash
cd /path/to/far2l/_build/install
./far2l
```

Then **F11 → "Search and replace..."**.

### Option 2: install into an existing far2l

```bash
# system-wide installation (root required)
sudo cp -r _build/install/Plugins/SearchAndReplace /usr/lib/far2l/Plugins/

# or a portable build
cp -r _build/install/Plugins/SearchAndReplace /path/to/far2l/Plugins/
```

Restart far2l — plugins are loaded at startup.

### Option 3: personal plugins directory (no root)

In far2l: **F9 → Settings → External module manager settings →
"Personal plugins path"** — point it to a directory, e.g.
`~/.config/far2l/Plugins`, and copy `SearchAndReplace` there:

```bash
mkdir -p ~/.config/far2l/Plugins
cp -r _build/install/Plugins/SearchAndReplace ~/.config/far2l/Plugins/
```

The same without a dialog, via a startup switch:

```bash
far2l -set:System.PersonalPluginsPath=$HOME/.config/far2l/Plugins
```

## Usage

1. Open the directory with your files in far2l.
2. Select the files to process (Insert / Ctrl+T etc.).
   Without a selection only the file under the cursor is processed.
3. **F11 → "Search and replace..."**
4. In the dialog:
   - **Search for** — text or regex to search for (must not be empty);
   - **Replace with** — replacement text (empty — the matches are removed);
   - checkboxes **Case insensitive**, **Regular expression**,
     **Backup copy .bak**, **Subdirectories**;
   - the **"Preview"** button — match count per file without writing
     (close it to return to the dialog);
   - the **"Replace"** button (Enter) — perform, **"Cancel"** (Esc) — exit.
5. A summary message appears, the panel is updated.

### Limitations

- The plugin works only with a file panel (not a plugin panel, not the tree).
- A file is read into memory whole; the size limit is **64 MiB**, larger
  files are skipped with an error.
- Non-UTF-8 files: text without regex; Cyrillic — CP1251/CP866/KOI8-R
  (see "Encodings").
- An existing `.bak` copy is never overwritten — the file is skipped with an error.
- Directory symlinks are not traversed (cycle protection); broken symlinks
  and devices are skipped.

## Internals

A single file `src/SearchAndReplace.cpp`, four far2l API exports:

| Export | Purpose |
|---|---|
| `SetStartupInfoW` | stores `PluginStartupInfo`/`FSF`, reads settings from the ini |
| `GetPluginInfoW` | the F11 menu item "Search and replace..." |
| `OpenPluginW` | the search/replace dialog, file processing, panel update |
| `GetMinFarVersionW` | minimum far2l version |

The file list is taken via `FCTL_GETSELECTEDPANELITEM`
(or `FCTL_GETCURRENTPANELITEM` without a selection), the directory —
`FCTL_GETPANELDIR`, the panel update — `FCTL_UPDATEPANEL` + `FCTL_REDRAWPANEL`.
Recursive directory traversal — `FindFirstFile`/`FindNextFile` (WinPort);
directory symlinks (the `FILE_ATTRIBUTE_REPARSE_POINT` attribute) are not
traversed.

Reading/writing — `CreateFile`/`ReadFile`/`WriteFile` (WinPort). Replacement
in an existing file truncates it to the new size
(`SetFilePointerEx` + `SetEndOfFile`), permissions and owner are preserved.
The `.bak` copy is created with `CREATE_NEW` — an existing file is never
overwritten.

UTF-8 is decoded via `MultiByteToWideChar` with `MB_ERR_INVALID_CHARS`;
invalid UTF-8 switches the file into byte-wise mode. Case ignoring in
UTF-8 is implemented with custom `std::regex_traits` (`translate_nocase`,
`FoldChar` covering all Cyrillic U+0400–U+052F): the stock `std::wregex`
`icase` does not fold Cyrillic even under C.UTF-8.

In byte-wise mode the search/replacement strings are encoded into
CP1251/CP866/KOI8-R via `WideCharToMultiByte` (wine tables in WinPort)
with a round-trip check (`EncodeToCodepage`); the first codepage that
produces matches wins. Byte folding (`FoldByteCp`) follows each codepage's
layout, including CP866 where Р-Я (`90-9F`) fold to р-я (`E0-EF`) across
the box-drawing range.
