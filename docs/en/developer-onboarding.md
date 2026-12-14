# Developer onboarding

## 1. Get oriented

| Folder | Content |
|---|---|
| `common/` | Protocol, crypto and update verification shared by client and server (no Qt) |
| `client/` | Qt Quick desktop client (`src/`, `qml/`, `i18n/`) |
| `server/` | Linux SFU server and install script |
| `updater/` | Standalone Windows updater |
| `sdk/` | Activity (plugin) API and examples |
| `tests/` | CTest and Python tests |
| `tools/`, `scripts/` | Mock server, release, lint and build helpers |
| `docs/` | Design documents (mostly Turkish) |

Read [architecture](architecture.md) next. To find which file implements a feature, use
`docs/CODE_MAP.md`.

## 2. Build

- [Windows](build-windows.md)
- [Linux](build-linux.md)

## 3. Run without a real server

```bash
python3 tools/mock_server.py --video     # port 7777, password "test"
```

The mock server implements an older protocol level: activities, read receipts, room metadata and
profile images are missing. Use a real server for those.

Useful client environment variables:

| Variable | Effect |
|---|---|
| `TELSIZ_AUTOCONNECT="host\|user\|password"` | Connect at start-up |
| `TELSIZ_MULTI=1` | Allow a second client instance |
| `TELSIZ_NULL_AUDIO=1` | Do not open audio devices |
| `TELSIZ_SCREENSHOT=file.png` | Save a window screenshot |

Use only test servers and made-up data. An offscreen Qt platform does **not** isolate the real screen,
microphone or speakers.

## 4. Make a change

1. Search first, then read only the relevant part.
2. Follow the rules in [CONTRIBUTING.md](../../CONTRIBUTING.md).
3. Build, run the tests for the area, and open a pull request with the template filled in.

## 5. Common tasks

| Task | Where |
|---|---|
| New TCP message | `common/Protocol.h`, `ControlClient`, `Server::handleReady`, `AppController`, mock server, smoke test |
| New setting | `client/src/app/Settings.cpp` `defaults()` and the code that reads it |
| New QML screen | `client/qml/`, then `TELSIZ_QML_FILES` in `client/CMakeLists.txt` |
| New activity | No C++ needed, see [plugin SDK](activity-sdk.md) |
| New translation | See [contributing translations](contributing-translations.md) |
