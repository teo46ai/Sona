# Contributing to Sona

Thank you for your interest. Issues and pull requests may be written in English or Turkish.

## Licensing and sign-off

Sona is multi-licensed: client and updater GPL-3.0-or-later, server AGPL-3.0-or-later, `common/` and
`sdk/` MIT. The full map is in [LICENSE](LICENSE). Your contribution is published under the license of
the directory it lives in.

Contributions are accepted under the [Developer Certificate of Origin 1.1](licenses/DCO-1.1.txt): add a
`Signed-off-by: Name <email>` line to every commit (`git commit -s`). Your identity stays in the public
history; a GitHub `noreply` address is fine. If you add third-party code or assets, state the source,
license and copyright holder in the pull request.

## Before you start

- Read the [developer onboarding guide](docs/en/developer-onboarding.md).
- For anything larger than a small fix, open an [issue](https://github.com/teo46ai/Sona/issues) first and describe the plan.
- Report security problems privately: see [SECURITY.md](SECURITY.md).

## Rules for changes

1. **Protocol compatibility.** `common/Protocol.h` is the single source of truth. Adding messages is
   fine; changing the order of existing fields is not. A new message also needs client, server,
   `tools/mock_server.py` and `tests/server_smoke.py` changes.
2. Keep changes small. Do not rewrite working components; keep the existing threading design.
3. Do not block audio or render threads with locks.
4. User-visible text goes through `qsTr()` / `tr()`. Source strings are Turkish; add the English
   translation and run `python tools/check_translations.py`.
5. Code comments are written in Turkish. English comments are accepted and may be translated.
6. New QML files must be listed in `client/CMakeLists.txt`. Colors come from the `Theme` singleton.
7. Update only the documents affected by your change.
8. Never commit secrets, keys, certificates, real server addresses, user data or personal paths.

## Testing

Run the tests that cover what you changed and say in the pull request what you ran, on which platform,
and what you did **not** verify. A test that passes in an offscreen or WSL environment does not verify
real hardware behaviour. See [build on Windows](docs/en/build-windows.md) and
[build on Linux](docs/en/build-linux.md).

## Third-party code and assets

State the origin, license and copyright holder in the pull request, and update
`THIRD_PARTY_NOTICES.md`, `licenses/` and the SBOM in `docs/sbom/`. Do not add assets (sounds, icons,
images, fonts) whose license you cannot show.

## AI-assisted contributions (proposed rules)

Using AI tools is allowed. You remain responsible for the result:

- Understand every line you submit and be able to explain it in review.
- Verify behaviour yourself. Do not report tests you did not run.
- Check that the output does not reproduce third-party code under an incompatible license.
- Do not paste secrets, private data or non-public code into external tools.
- Say in the pull request if a substantial part was generated.

## Contact

Use [Issues](https://github.com/teo46ai/Sona/issues) for bugs and ideas. For private security or conduct reports write to
sona.opensource@gmail.com. See [SECURITY.md](SECURITY.md).
