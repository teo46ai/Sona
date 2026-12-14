# Sona Activity SDK (experimental)

A Sona **plugin** is an **activity**: a folder of QML/JavaScript that the server hosts and every
participant's client downloads and runs. There is no separate plugin system and no native (DLL) API.

**Status: experimental.** The API may change; there is no stability guarantee.

Writing or updating an activity does **not** require rebuilding Sona. Adding a new host feature does.

## Trust model — read this first

Activities run **inside the Sona process with your user's privileges. This is not a sandbox.**
The host narrows what activity code can reach (see below), but only install packages whose code you
have read or whose author you trust. Running untrusted third-party code is **not supported**.

- The client asks the user before running a server package, and asks again when its content changes.
- Packages are unsigned. The connection is protected by TLS, but whoever controls the server controls the
  package. The prompt shows a content hash; it does not identify an author.

What the host blocks: network access (`XMLHttpRequest`, remote images), reading files outside the
package and the session's shared files, reaching the application's objects or main window, opening
links or files with the operating system, opening separate windows, and every QML module that is not
listed below.

What it cannot block: reading the clipboard through a `TextInput.paste()`, writing image files to
arbitrary paths (`grabToImage().saveToFile()`, `Canvas.save()`), and freezing or crashing Sona with
an endless loop or unbounded memory use.

Available imports: `QtQuick`, `QtQuick.Controls`, `QtQuick.Templates`, `QtQuick.Layouts`,
`QtQuick.Shapes`, `QtQuick.Particles`, `QtQuick.Effects`, `QtQuick.Window`, `QtQml`, `QtQml.Models`,
`QtQml.WorkerScript`, `Telsiz` (theme and shared controls). `QtMultimedia` is **not** available; use
`activity.playSound()`.

## Getting started

1. Create a folder whose name is your activity id (`a-z 0-9 - _`), with `activity.conf` and `main.qml`.
2. In Sona open the activities menu and choose **Klasör seç** (select folder). Local test mode runs
   the folder without a server, reloads on save, and does not ask for confirmation.
3. Check the package: `python tools/activity_lint.py path/to/my-activity`
4. Install on the server: `sona-admin install-activity my-activity.zip`. No restart needed.
   Or, as the server owner, in Sona: **Admin Paneli > Etkinlikler > Eklenti Yükle** (the `.zip` or the folder).
   The server validates the package, shows a summary, installs it **disabled** after you confirm, and you
   enable it separately. Only QML/JS, images, audio, fonts and data files are accepted; no native code.

## Package

```
my-activity/
├── activity.conf
├── main.qml          # root object must be an Item
└── ...               # more QML/JS, images, .wav files, data
```

Limits: 256 files, 8 MB per file, 32 MB in total.

```ini
name = My Activity
description = One line shown in the list.
icon = grid
entry = main.qml
min_players = 1
max_players = 16
api = 4                       # lowest API version required (alias: sdk)
version = 1.0.0               # your package version
author = You
min_host = 2.13.0             # lowest Sona client version, optional
capabilities = state, events  # see API.md
```

## Example

The shared whiteboard in [`server/activities/cizim/`](../server/activities/cizim/) is a complete, working
activity: live events, a logical coordinate system and history for late joiners.

See [API.md](API.md) for the reference.
