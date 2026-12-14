# Build on Linux

## Server

```bash
sudo apt install build-essential cmake libasio-dev libssl-dev
cmake -S server -B build-server -DCMAKE_BUILD_TYPE=Release
cmake --build build-server -j"$(nproc)"
```

OpenSSL 3.0 or newer is required. To install it as a service use `sudo bash server/install.sh`.
Ubuntu 22.04 compatibility is **not verified** for the current release.

## Client

The Linux client is **not verified for the current version**.

It needs **Qt 6.7 or newer**. The Qt packages of Ubuntu 22.04 and 24.04 are older, so install Qt with
the Qt online installer (with Qt Multimedia) or use a distribution that ships a new enough Qt.

```bash
sudo apt install build-essential cmake ninja-build pkg-config \
  libavcodec-dev libavutil-dev libswscale-dev libopus-dev libspeexdsp-dev libssl-dev \
  libx11-dev libxext-dev libxfixes-dev libxrandr-dev

cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release \
  -DCMAKE_PREFIX_PATH=<Qt>/6.8.3/gcc_64 \
  -DTELSIZ_BUILD_SERVER=OFF -DTELSIZ_BUILD_TESTS=OFF
cmake --build build
./build/client/sona-desktop
```

`libspeexdsp-dev` is optional (echo cancellation). Screen capture uses X11; under Wayland only XWayland
windows are visible. System audio sharing is Windows only. There is no updater on Linux.

## Tests

Linux test scripts are in `scripts/` (`test-server-linux.sh`, `test-audio-linux.sh`,
`test-presentation-linux.sh`). Details (Turkish): `docs/BUILD_AND_TEST.md` section 7.
