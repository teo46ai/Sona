<p align="center">
  <img src="client/assets/sona.png" alt="Sona logo" width="96">
</p>

<p align="center">
  <img src="docs/assets/hero.svg" alt="Sona: native, self-hosted voice chat, messaging and real-time screen sharing" width="960">
</p>

<p align="center">
  <b>A lightweight, native, self-hosted communication platform for voice, messaging and real-time screen sharing.</b>
</p>

<p align="center">
  <b>English</b> · <a href="README.tr.md">Türkçe</a>
</p>

<p align="center">
  <img src="docs/assets/badge-cpp.svg" alt="C++20">
  <img src="docs/assets/badge-qt.svg" alt="Qt 6 Quick">
  <img src="docs/assets/badge-client.svg" alt="Client license: GPL-3.0-or-later">
  <img src="docs/assets/badge-server.svg" alt="Server license: AGPL-3.0-or-later">
  <img src="docs/assets/badge-status.svg" alt="Status: source only, pre-release">
</p>

<p align="center">
  <a href="#why-sona">Why Sona</a> ·
  <a href="#features">Features</a> ·
  <a href="#getting-started">Getting started</a> ·
  <a href="docs/en/README.md">Documentation</a> ·
  <a href="#contributing">Contributing</a>
</p>

> **Project status: in development.** The source code is public. There is **no released binary** yet;
> you build Sona yourself. Binary distribution is blocked by open licensing items
> ([release blockers](docs/RELEASE_BLOCKERS.md)).

![Sona chat view with sample data](docs/assets/screenshot-chat.png)

<sub>Real application window, filled with synthetic test data.</sub>

## Why Sona

- **Native, not a browser.** C++20 and Qt Quick. No Electron or Chromium shell.
- **Your server, your data.** One small Linux server that you run. No accounts with a third party.
- **Built for screen sharing.** H.264 with hardware encoders and a software fallback.
- **Small media stack.** FFmpeg is built with only the H.264 paths Sona uses.
- **Open to extension.** Small shared activities run on top of the Activity SDK.

## Features

| | |
|---|---|
| **Voice** | Opus at 48 kHz, jitter buffer with packet loss concealment, echo cancellation (SpeexDSP), noise suppression (RNNoise, optional at build time), voice activation or push-to-talk, per-user volume, device selection and recovery |
| **Screen sharing** | Screen or window, 720p, 1080p, 1440p or source resolution (up to 4K) at 30 or 60 FPS, system audio, a short highlight around what you share (Windows), several viewers and streams, adaptive bitrate and frame rate, NACK retransmission and decoder recovery |
| **Messaging** | Room chat, direct messages, history, file transfer with pause and resume, link previews, notifications; long messages (up to 256 KiB of UTF-8 text) and source code sharing as one message, with fenced code blocks, copy, collapse and light syntax colors (needs server and client 2.14.1 or later) |
| **Self-hosting** | Linux server, admin panel, users, rooms, roles and permissions, flat-file storage (SQLite experimental) |
| **Activities** | Built-in shared whiteboard, plus an experimental Activity SDK |
| **Languages** | 30 interface languages, right-to-left layouts, Unicode and IME input, themes |
| **Reliability** | Reconnection, resource limits, performance panel, signed update verification with rollback (implemented, **not enabled**) |

### Video encoders and decoders

| Path | State |
|---|---|
| NVIDIA NVENC | Tested with synthetic frames |
| AMD AMF | Tested with synthetic frames |
| x264 (software) | Tested with synthetic frames and packet loss tests |
| D3D11VA / DXVA2 decoding | Tested with synthetic streams |
| Intel Quick Sync, Media Foundation | **Compiled, not verified on hardware** |

| Connect screen | Settings |
|---|---|
| ![Connect screen](docs/assets/screenshot-connect.png) | ![Settings](docs/assets/screenshot-settings.png) |

## Performance-oriented design

- Separate threads for audio, capture, encoding, pacing and network receive.
- Optional GPU capture-to-encoder path (experimental, NVENC).
- A minimal FFmpeg build keeps the Windows package small. Method, hardware and limits:
  [performance notes](docs/en/performance-notes.md).

No comparison with other products has been measured, and none is claimed.

## Self-hosting and data ownership

<p align="center">
  <img src="docs/assets/architecture.svg" alt="Sona clients connect to one Sona Server over TLS 1.3 and encrypted UDP" width="960">
</p>

The server forwards voice and video between participants and stores messages and files on your
machine. Some technical names (service, folders, settings) still use the historic identifier
`telsiz`, so that existing installations keep working.

## Security model

- TLS 1.3 for control and file traffic.
- AES-256-GCM protection for voice and video packets, with replay protection.
- Signed update manifests (ECDSA P-256) with rollback. Disabled until a production key exists.

Know the limits before you deploy:

- **No end-to-end encryption.** The server operator can read messages, files, voice and video. Data on
  disk is not encrypted.
- **No independent security audit**, including of the custom media encryption design.
- **Activities are not sandboxed.** An untrusted activity is untrusted code.
- On Linux the saved password is only obfuscated.

## Supported platforms

| Component | Platform | State |
|---|---|---|
| Client | Windows 10/11 x64 | Main target |
| Client | Linux (X11) | Code exists; **not built or verified for the current version** |
| Server | Ubuntu Linux | Tested mainly under WSL; **Ubuntu 22.04 is not verified** for the current version |

## Getting started

| You want to | Start here |
|---|---|
| Use the app | Build the client (no download yet), then [connect](docs/en/getting-started.md) |
| Run a server | [Run a server](#run-a-server) |
| Build from source | [Windows](docs/en/build-windows.md) · [Linux](docs/en/build-linux.md) |
| Contribute | [Developer onboarding](docs/en/developer-onboarding.md) · [CONTRIBUTING](CONTRIBUTING.md) |
| Write an activity | [Activity SDK](docs/en/activity-sdk.md) |

### Build from source

Windows needs Visual Studio 2022 or newer, Qt 6.8.3 (MSVC) and vcpkg:

```powershell
.\scripts\build-windows.ps1 -QtDir <Qt>\6.8.3\msvc2022_64 -VcpkgRoot <vcpkg> -BuildDir <build>
```

See [Build on Windows](docs/en/build-windows.md) for the FFmpeg profile and RNNoise options.

> **RNNoise model license.** By default the client build downloads RNNoise 0.2, including its model
> weights. Upstream states no license for the weights. Configure with `-DTELSIZ_RNNOISE=OFF` to leave
> RNNoise out. Details: [SOURCE_CODE.md](SOURCE_CODE.md).

### Run a server

On an Ubuntu machine:

1. Get the source of this repository onto the server.
2. Run `sudo bash server/install.sh`.
3. Answer the questions: server name and address, port, server access password, and the name and
   password of the first administrator.
4. Copy the `.sona` [connection file](docs/en/connection-files.md) that the installer writes to your
   computer.
5. Open it with Sona, enter the server access password and connect. The administrator panel is inside
   the app.

The server access password lets people connect; the administrator password manages the server. The
connection file contains neither. With the default self-signed certificate the file carries the
certificate fingerprint, so send it over a channel you trust. Default port: 7777 (TCP and UDP).
Commands: `sudo sona-admin help`. Details: [server setup](docs/en/server-setup.md).

## Documentation

[Architecture](docs/en/architecture.md) ·
[Server setup](docs/en/server-setup.md) ·
[Connection files](docs/en/connection-files.md) ·
[Configuration](docs/en/configuration.md) ·
[Voice and screen sharing](docs/en/voice-and-screen-sharing.md) ·
[Administration](docs/en/administration.md) ·
[Activity SDK](docs/en/activity-sdk.md) ·
[Security](SECURITY.md) ·
[Known limitations](docs/en/known-limitations.md) ·
[Translations](docs/en/contributing-translations.md)

Most detailed engineering documents are in Turkish, under `docs/`.

## Roadmap and project status

Before a first binary release: resolve the [release blockers](docs/RELEASE_BLOCKERS.md), verify the
Linux client and Ubuntu 22.04, test more hardware, and run long-duration tests. There are no dates.

## Contributing

Bug reports and ideas are welcome in [Issues](https://github.com/teo46ai/Sona/issues). Contributions
use the [Developer Certificate of Origin](CONTRIBUTING.md). Do not report security problems in public
issues; see [SECURITY.md](SECURITY.md).

## Licensing

| Part | License |
|---|---|
| Client and updater | GPL-3.0-or-later |
| Server | AGPL-3.0-or-later |
| Shared code and SDK | MIT |
| Notification sounds | CC0-1.0 |
| Lucide/Feather icons | ISC / MIT |
| Noto fonts | OFL-1.1 |

The full map is in [LICENSE](LICENSE). See also [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md) and
[SOURCE_CODE.md](SOURCE_CODE.md).

## Contact

Questions and support: [GitHub Issues](https://github.com/teo46ai/Sona/issues). Private security or
conduct reports: **sona.opensource@gmail.com**. "Sona Project" is the name of this open-source
project; it is not a company.
