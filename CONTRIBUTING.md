# Contributing to ScaleBridge32

Thanks for your interest! Bug reports, test reports with other scales/boards and pull requests are welcome.

## Development environment

See [docs/development-setup.md](docs/development-setup.md) (`./scripts/setup-dev.sh`).

```bash
pio test -e native          # unit tests (protocol parser, merger, payload)
pio run                     # build esp32, esp32c3, esp32s3
node scripts/ui_mock.js     # web UI against a mock API: http://localhost:8080/ (password "password")
```

## Guidelines

- Code style: `.clang-format` (Google based, 4 spaces, 120 columns) and `.editorconfig`.
  Run `clang-format -i` on changed C++ files.
- Keep protocol and payload logic hardware-independent (`src/scale/`, `src/runalyze/payload.*`) and
  add native unit tests for it.
- Never log tokens or passwords. Never commit `include/secrets.h`, real MAC addresses, Wi-Fi data or
  tokens; check `git diff --staged` before committing.
- Watch the memory budget, especially on the ESP32-C3 (see [docs/heap.md](docs/heap.md)), and the
  IRAM limit on the classic ESP32 (avoid `strftime`/`strptime`).
- UI strings go into `web/i18n.js`; the UI has no build step and no framework.
- Commit messages follow [Conventional Commits](https://www.conventionalcommits.org/)
  (`feat:`, `fix:`, `docs:`, `chore:` …). Update `CHANGELOG.md` under *Unreleased*.
- Protocol facts need a source. Do not copy code from GPL projects (e.g. openScale) into this
  MIT-licensed project.

## Releases

1. Update `VERSION` and move the *Unreleased* entries in `CHANGELOG.md` to the new version.
2. Commit, tag `vX.Y.Z` (must match `VERSION`) and push the tag.
3. GitHub Actions builds all chips, creates the release with app and factory images and updates the
   web installer on GitHub Pages.
