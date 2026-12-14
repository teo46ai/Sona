# Architecture map

The detailed Turkish version is `docs/ARCHITECTURE.md`.

```
[Sona client] ── TCP 7777, TLS 1.3 (control) ──► [server]
              ── TCP 7777, TLS 1.3 (files)   ──►
              ── UDP 7777, AES-256-GCM (voice, video) ──►
```

The server is a relay (SFU). It decrypts traffic, so this is not end-to-end encryption.

## Client

| Layer | Location | Role |
|---|---|---|
| UI | `client/qml/` | Qt Quick screens; `Theme.qml` holds the colors |
| Bridge | `client/src/app/AppController` | Session state, QML API |
| Network | `client/src/net/` | Control, UDP media, file transfer |
| Audio | `client/src/audio/` | Capture, DSP, Opus, jitter buffer, mixing |
| Video | `client/src/video/` | Screen capture, encode, FEC, decode |
| Updates | `client/src/update/`, `common/update/`, `updater/` | Signed updates |

## Threads

- **Main thread**: UI, `AppController`, control and file networking.
- **Media receive thread**: UDP packets to the audio engine and stream receivers.
- **Audio**: miniaudio callbacks exchange data with a processing thread through lock-free ring buffers.
- **Video**: capture, encoder, pacer and one decoder thread per watched stream.

Do not wait on locks in real-time audio or render paths.

## Server

`server/src/Server.cpp` runs on one Asio loop, so state needs no locks. Persistence is flat files
(`Storage.h`); an experimental SQLite back end is off by default. The optional presentation conversion runs on a
separate thread and in a sandboxed child process.

## Protocol

`common/Protocol.h` is shared by both sides; version 5. See `docs/PROTOCOL.md`.
