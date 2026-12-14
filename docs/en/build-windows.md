# Build on Windows

## Requirements

- Visual Studio 2022 or newer with "Desktop development with C++"
- CMake 3.21 or newer
- Qt 6.8.3 MSVC 2022 64-bit with Qt Multimedia (the code requires 6.7+; other versions are unverified)
- [vcpkg](https://github.com/microsoft/vcpkg)
- Internet access on the first configure (miniaudio, RNNoise and miniz are downloaded with pinned
  versions; vcpkg builds FFmpeg, x264, Opus and SpeexDSP)

## Media profile

The build uses a minimal FFmpeg (overlay port in `cmake/vcpkg-ports/ffmpeg`): H.264 decoding, the
x264, NVENC, AMF, Quick Sync and Media Foundation encoders, and D3D11VA/DXVA2. To use vcpkg's full
FFmpeg instead, configure with `-DSONA_FFMPEG_FULL=ON`.

RNNoise 0.2 is on by default; `-DTELSIZ_RNNOISE=OFF` builds without it and does not download its model
weights. The weights have no stated license, see [SOURCE_CODE.md](../../SOURCE_CODE.md).

## One command

In a Developer PowerShell:

```powershell
Set-ExecutionPolicy -Scope Process Bypass
.\scripts\build-windows.ps1 -QtDir <Qt>\6.8.3\msvc2022_64 -VcpkgRoot <vcpkg> -BuildDir <build>
```

All parameters are optional; the defaults are `C:\Qt\6.8.3\msvc2022_64`, `C:\vcpkg` and
`C:\telsiz-build`. Add `-Clean` for a fresh build. Use a build folder outside synced folders such as
OneDrive.

Output:

- `<build>\dist\Sona\Sona.exe` (portable folder)
- `<build>\dist\Sona-Windows-x64.zip`

The script removes the previous `dist` folder and closes a Sona instance running from it.

The package contains `NOT-FOR-PUBLIC-DISTRIBUTION.txt` while license questions in
`licenses/PENDING.md` are open.

In-app updates are off unless `-UpdateRepo` and `-UpdatePubKeys` are both given. See the
[release guide](../FIRST_GITHUB_RELEASE.md).

## Tests

```powershell
ctest --test-dir <build> -C Release --output-on-failure -E test_audio_engine
```

`test_audio_engine` takes about ten minutes, so the command above skips it. Run it when you change the
audio engine. Some tests need a GPU or a real `Sona.exe`; update tests need the Python `cryptography`
package and a test-key build (`-DTELSIZ_UPDATE_TEST_KEYS=ON`, never for distribution).
