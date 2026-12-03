# Localized Text Restorer (Starfield SFSE plugin)

Restores the game's own translated text when a **non-localized** plugin overrides a vanilla
record but keeps the vanilla **English** text unchanged.

No translation files, no per-mod patches, works for every game language.

## The problem

Bethesda's master files (`Starfield.esm`, DLC, Creations) are *localized*: text fields such as
`FULL` hold a 4-byte string ID that the game resolves through
`Strings\<plugin>_<language>.strings`. Most community plugins — including the
Unofficial Starfield Patch — are *non-localized*: the TES4 header flag `0x80` is not set and
their text is stored inline, in English.

When such a plugin overrides a vanilla record to fix something unrelated (stats, keywords,
scripts…), it has to copy the record's text fields as well, and they end up as inline English.
In a German, French, Japanese, … game the item, NPC, quest or location then suddenly shows its
English name. For USFP 1.1.0 this affects ~750 strings that are *identical* to vanilla English.

The usual workaround is a separate translated copy of every patch, which has to be rebuilt for
every update and every language.

## The approach

The plugin runs once, after the game has finished loading data (`kPostDataLoad`):

1. Read the game language (`sLanguage:General`; if the engine does not expose it, the language Steam
   recorded in `appmanifest_1716740.acf`; or `Language=` in the ini). Do nothing for `en`.
2. For every loaded plugin **without** the localized flag, read the file from `Data\` and
   collect the inline `FULL` text of every record that overrides a master's record.
3. For each such record, find the same record in the plugin's **localized** masters (the last one
   in that plugin's master list that contains it — so DLC overrides of `Starfield.esm` are
   respected) and take its string ID.
4. Look the ID up in the master's **English** string table.
   * Inline text **identical** to the English master text → the patch did not mean to change the
     text, so it is safe to show the master's string in the current language.
   * Inline text **different** → the patch author changed the text on purpose (typo fix, new
     name). It is left alone.
5. Before writing, check that the form still shows exactly this plugin's text at runtime. If a
   later plugin (localized or not) replaced it, nothing is touched, so load order is respected.
6. Replace the runtime `TESFullName` of the form with the string from
   `<master>_<language>.strings`.

String tables are read from loose `Data\Strings\` files first, then from the master's
`"<plugin> - *.ba2"` archives (GNRL, zlib). Nothing is written to disk and no plugin file is
modified, so it is entirely save-game neutral: uninstalling the DLL brings the English text
back.

A summary per plugin is written to `Documents\My Games\Starfield\SFSE\Logs\LocalizedTextRestorer.log`:

```
unofficial starfield patch.esm: 165 overrides | 151 restored | 14 intentionally changed | 0 overridden by a later plugin | ...
```

Set `VerboseLog=1` in `LocalizedTextRestorer.ini` to list every string.

### Why not translate the patch instead?

* Works for every language at once, with the game's official translation.
* Nothing to rebuild when the patch updates.
* Text the patch *does* change stays English (correct: there is no official translation for it);
  those few strings can still be covered by a normal translation plugin.

## Scope of version 0.1

| Field | Status |
| --- | --- |
| `FULL` names of WEAP ARMO NPC_ PERK QUST LCTN CELL WRLD BOOK MISC CONT SPEL ALCH ACTI FLOR FURN DOOR TERM KEYM AMMO GBFM MGEF PNDT IRES PROJ FLST TMLM DIAL FACT RACE OMOD | done (list configurable) |
| `DESC` (perk/book/item descriptions) | planned – loaded lazily by the engine, needs a hook on the description getter |
| Quest objectives (`NNAM`) and log entries (`CNAM`) | planned – stored in quest sub-structures, need separate RE |
| Other text (`SHRT`, `WABB`, `ATTX`, `ITXT`, INFO `NAM1`, MESG) | planned |

For USFP 1.1.0 the remaining planned fields account for roughly 450 of the ~750 identical
strings (mainly 171 quest objectives, 148 log entries and 87 perk descriptions).

## Requirements

* Starfield 1.16.244 (Steam)
* [SFSE](https://sfse.silverlock.org/) 0.2.21+
* [Address Library for SFSE Plugins](https://www.nexusmods.com/starfield/mods/3256)

## Installation

Copy `SFSE\Plugins\LocalizedTextRestorer.dll` (and optionally the `.ini`) into `Starfield\Data\`
or install the archive with a mod manager.

## Building

Requirements: Visual Studio 2022 (or Build Tools) with the C++ workload, and
[xmake](https://xmake.io) 3.0+.

```bat
git clone --recurse-submodules <this repository>
cd LocalizedTextRestorer
xmake config -m releasedbg
xmake build
```

The DLL ends up in `build\windows\x64\releasedbg\`. Set `XSE_SF_MODS_PATH` or
`XSE_SF_GAME_PATH` to have it copied automatically.

### Source layout

| File | Purpose |
| --- | --- |
| `src/PluginFile.*` | Minimal reader for plugin files: TES4 header, group walking, compressed records, first `FULL` per record |
| `src/StringTables.*` | Loads `.strings` tables from loose files or BA2 (GNRL) archives |
| `src/Restorer.*` | The algorithm above |
| `src/main.cpp` | SFSE entry point |

## Credits & license

* Runtime structures from [CommonLibSF](https://github.com/libxse/commonlibsf)
  (GPL-3.0 with modding exception, used as a library).
* Idea of replacing strings at runtime after data load inspired by
  [Dynamic String Distributor](https://github.com/SkyHorizon3/SSE-Dynamic-String-Distributor)
  for Skyrim / Fallout 4. No code was copied from it.
* This project's own code is released under the MIT license (see `LICENSE`). The Unofficial
  Starfield Patch team and anyone else are welcome to adopt, fork or bundle it.
