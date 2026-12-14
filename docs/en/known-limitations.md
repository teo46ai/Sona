# Known limitations

- **Not end-to-end encrypted.** The server can read messages, files, voice and video. Data on the
  server disk is not encrypted.
- **No independent professional security audit** has been done.
- Intel Quick Sync and Media Foundation encoding are compiled but not verified on hardware.
- **Activity (QML plugin) isolation is not a real sandbox**, and packages are not signed.
- Performance numbers in this repository come from synthetic benchmarks, many of them under WSL. They
  are **not** the capacity of a production VPS.
- **Long-duration soak tests have not been run.**
- **Ubuntu 22.04 compatibility has not been verified** for this release.
- The Linux client build is not verified for this release.
- Some server-originated texts and the built-in whiteboard are Turkish only.
- The share highlight is Windows only. Capture exclusion is requested from Windows and the request
  succeeds in tests, but absence of the frame from real video frames has not been verified. It has
  not been checked on multi-monitor or mixed-DPI hardware.
- The guided installer has been tested under WSL, not on a real VPS.
- Older servers without TLS require an explicit opt-in and are unencrypted.

The full list, in Turkish, is in `docs/KNOWN_ISSUES.md`.
