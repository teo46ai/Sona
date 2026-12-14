# Performance notes

Short, limited measurements. They are not capacity figures or guarantees, and no other product was
measured.

| | |
|---|---|
| Date | December 2026 |
| Code | 2.13.0 development build |
| Machine | AMD Ryzen 7 9800X3D, NVIDIA RTX 5070 Ti, Windows 11 |
| Data | Synthetic frames and synthetic audio; no real screen, microphone or network |

## Effect of the minimal FFmpeg build

| | Full vcpkg FFmpeg | Minimal |
|---|---|---|
| Unpacked package | 110.0 MB | 97.6 MB |
| ZIP | 46.8 MB | 41.3 MB |
| `avcodec` DLL | 14.3 MB | 1.9 MB |
| Decoders / encoders | 513 / 190 | 1 / 5 |
| Private memory at startup (offscreen, login screen) | 51 MB | 45 MB |

Encoder and decoder throughput was similar with both builds. Sizes were measured on two packages that
differ only in the media libraries and the executables built against them; later builds differ slightly.

## Limits

Offscreen software rendering was used for the memory figure. Real games, real displays, real networks
and many simultaneous viewers were not measured.
