Hi USFP team,

I play Starfield in Japanese. Because USFP is not localized, every vanilla record it touches shows English text in non-English games, even where USFP did not change the text. Today that means separate translated copies of USFP for each language and each update.

I wrote a small SFSE plugin, **Localized Text Restorer**, that fixes this at runtime without any translation files:

- After data load it compares each inline English string in a non-localized plugin with the master's English string for the same record.
- If they are identical, it shows the master's official translation for the current game language. If USFP changed the text, it leaves it alone. Later overrides win.
- Covers names (FULL), descriptions (DESC), quest objectives (NNAM) and quest log entries (CNAM). With USFP 1.1.0 in Japanese that is 476 strings; 17 strings USFP intentionally changed stay English.
- Nothing is written to plugins or saves. On runtimes other than 1.16.244 it does nothing.

It is MIT-licensed. You are welcome to recommend it, bundle it, fork it or fold the idea into your own tooling. Source and RE notes: https://github.com/sivaDog/LocalizedTextRestorer

Feedback is very welcome, especially if you would prefer it to behave differently for USFP.
