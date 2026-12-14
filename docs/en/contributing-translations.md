# Contributing translations

See [the localization guide](../LOCALIZATION_GUIDE.md) for the architecture and the glossary.

Fixing English: edit `client/i18n/sona_en.ts` in Qt Linguist, rebuild, and run
`python tools/check_translations.py`.

Adding a language (example `de`):

1. Add `client/i18n/sona_de.ts` to `TS_FILES` in `client/CMakeLists.txt`.
2. Add `de` to the supported list in `client/src/app/LanguageManager.cpp`, and a locale there.
3. Add the language to the selector in `client/qml/SettingsDialog.qml`.
4. Add it to `CATALOGS` in `tools/check_translations.py` with its number of plural forms.
5. Run `.\scripts\i18n-update.ps1`, translate, rebuild and check screens at a small window size.

Never translate protocol constants, setting keys, file names or user content. Keep `%1`, `%n` and
markup tags.

## Submitting

Report a wrong or missing text with the *Translation issue* template, or open a pull request with the
`.ts` change and the result of `python tools/check_translations.py`. State whether you checked the
screen in the running application.
