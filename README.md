# Localized Text Restorer

An SFSE plugin for Starfield. When a non-localized plugin (such as the Unofficial Starfield
Patch) overrides a vanilla record without changing its text, the game shows that text in English.
This plugin shows the game's own translation instead. No translation files needed, works for
every game language.

Restores names, descriptions, quest objectives, quest log entries, dialogue (subtitles),
terminal menu items, NPC short names, slate sender/subject lines and map marker names.

## How it decides

- The patch's text is **identical** to the master's English text → the official translation is shown.
  Differences only in surrounding whitespace or letter case count as identical.
- The text is **different** (changed on purpose by the patch author) → left as is.
- A later plugin overrides the same record → that plugin wins.

Nothing is written to plugins or saves.

## Requirements

- Starfield (Steam), tested on 1.16.244. Newer versions need matching SFSE and Address Library updates; each feature checks itself at start-up and turns off (with a log line) if the game changed in a way it does not expect.
- [SFSE](https://sfse.silverlock.org/) 0.2.21+
- [Address Library for SFSE Plugins](https://www.nexusmods.com/starfield/mods/3256)

## Installation

Install with a mod manager, or copy `SFSE\Plugins\` into `Starfield\Data\`.

## Building

Visual Studio 2022 (C++ workload) and [xmake](https://xmake.io) 3.0+.

```bat
git clone --recurse-submodules https://github.com/sivaDog/LocalizedTextRestorer
cd LocalizedTextRestorer
xmake build
```

## License

MIT. Patch authors, including the USFP team, are welcome to bundle or fork it.
Uses [CommonLibSF](https://github.com/libxse/commonlibsf). Inspired by
[Dynamic String Distributor](https://github.com/SkyHorizon3/SSE-Dynamic-String-Distributor).
