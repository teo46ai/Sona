# Sona Activity SDK: API reference (version 4, experimental)

Your root `Item` is sized to the activity area. Two context objects exist: `activity` (below) and
`app` (`avatarFor(name)`, `profileUrl(name, kind, descriptor, revision)`, `imagesRevision`).

## Properties

| Name | Meaning |
|---|---|
| `id`, `name`, `version` | package identity (`version` is the server's content tag) |
| `me`, `host`, `isHost`, `starter` | user names; `host` moves when the current host leaves |
| `participants`, `maxPlayers` | people currently in the session |
| `store` | the shared state as an object; bindings update when it changes |
| `apiVersion`, `capabilities` | host API version; capabilities granted to this package |
| `visible` | false while the activity is in the background — stop animations and timers |
| `testMode` | true when run from a local folder |
| `baseUrl` | `file:` URL of the package folder |

## Shared state (capability `state`)

| Call | Result |
|---|---|
| `get(key, fallback)`, `keys(prefix)` | read (no capability needed) |
| `set(key, value)` | `bool` |
| `remove(key)`, `removePrefix(prefix)` | `bool` |

Values are JSON. The server holds the state for the session and sends it to late joiners and after a
reconnect. Writes are applied in the order the server receives them; **the last write wins**. There
is no compare-and-swap, so give concurrent writers separate keys.

Your own write is visible only after the server echoes it back (`storeChanged` / `stateChanged`).

Keys starting with `_` are reserved. Keys starting with `kalici/` survive the end of the session.

## Events (capability `events`)

`send(type, data, to)` → `bool`. `to` empty: every participant, including you. Events are not stored.

## Signals

`storeChanged()`, `stateChanged(key, value, by)`, `eventReceived(from, type, data)`,
`participantsChanged()`, `participantJoined(name)`, `participantLeft(name)`, `hostChanged()`,
`visibleChanged()`, `limited()`, and the file signals below.

## Files (capability `files`)

| Call | Signals |
|---|---|
| `pickAndUpload({title, filters, convert})` → tag (0 = refused) | `uploadProgress`, `uploadFinished(tag, fileId)`, `uploadFailed`, `uploadCanceled` |
| `downloadFile(fileId)`, `localFileUrl(fileId)` | `downloadProgress`, `fileReady(fileId, url)`, `downloadFailed` |
| `deleteFile(fileId)` | state key `_dosya/<id>` is removed |

The user chooses the file in a system dialog; the activity never supplies a path. Downloaded files
keep their extension only for `png jpg jpeg webp gif bmp pdf txt json mp3 wav ogg mp4`.

## Local storage (capability `storage`)

`saveLocal(key, value)` → `bool`, `loadLocal(key, fallback)`. Per activity id, on this computer.
Quota: 256 keys and 256 KB.

## Notifications (capability `notify`)

`toast(text)`: at most 3 per 3 seconds, prefixed with the activity name.

## Always available

`leave()`, `now()` (server-synchronised milliseconds), `isMe(name)`, `avatarFor(name)`,
`readText(path)`, `readJson(path)`, `fileUrl(path)` (package files), `playSound(path)` (`.wav` in the
package, up to 16 distinct files), `log(text)`.

## Capabilities

`capabilities` in `activity.conf` limits what the package may call. **Without the key, all
capabilities are granted** (packages written before version 4). Unknown names are ignored with a
warning. The user sees the list in the confirmation prompt.

| Rule | Enforced by |
|---|---|
| capability list | the client only |
| session membership for state, events, files | the server |
| file deletion by uploader, starter or host | the server |
| "only the presenter/host may change X" | **nobody** — it is your client code; a modified client can ignore it |

## Limits and errors

| Limit | Value | On excess |
|---|---|---|
| `set` / `remove` / `removePrefix` / `send` | 60 per second together | returns `false`, emits `limited()` |
| value or event payload | 60 000 bytes | returns `false` |
| key / event type length | 128 / 64 | returns `false` |
| shared state | 1024 keys, 2 MB | server drops the write |
| session files | 200 MB per file, 512 MB per session, 128 documents | upload fails |

A call without the capability, or while not joined, returns `false`/`0` and is logged once in the
activity console. A `true` result means the message was sent, not that the server accepted it.

QML load errors are shown in the activity area and the console.

## Lifecycle

Download and verify → confirmation → create → run → destroy. Leaving, ending the session, reloading
or disconnecting destroys the whole QML engine: timers and callbacks stop, pending transfers are
cancelled. Save anything you need in shared state or with `saveLocal` as it happens.

## Versioning

`api = N` means "needs at least version N"; older hosts refuse to run the package. Packages written
for versions 1–3 keep working, with two differences in version 4: `QtMultimedia` can no longer be
imported, and rate-limited calls now return `false`.
