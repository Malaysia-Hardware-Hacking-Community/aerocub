# Contributing

This is a hackathon repo with a fixed deadline (28 Nov 2026, submission at 16:30). These rules exist to keep `main` flashable and demo-ready at all times.

## Setup

1. Install and export ESP-IDF using the [bring-up guide](docs/bring-up.md).
2. Clone the repo, then `cd firmware && idf.py --preview build`.
3. Put your own secrets (Wi-Fi, Agora, AWS) in git-ignored local files. See "Rules" in [AGENTS.md](AGENTS.md).
4. Board details, pins and flashing steps are also in [AGENTS.md](AGENTS.md).

## Workflow

1. Open an issue, or take one, so two people don't build the same thing.
2. Branch from `main`: `feat/<short-name>`, `fix/<short-name>`, `docs/<short-name>`.
3. Keep PRs small: one feature or one fix each. Small PRs get reviewed and merged faster on the day.
4. Use [Conventional Commits](https://www.conventionalcommits.org/): `feat(pet): add hunger decay`, `fix(imu): debounce shake`.
5. Open a PR using the template. One teammate approves, then squash-merge.
6. If your change breaks the build on `main`, fixing it comes before anything else.

## Before you open a PR

- [ ] `idf.py --preview build` passes with no new warnings in code you touched.
- [ ] You flashed it to a real board and checked the behaviour (or the PR says why you couldn't).
- [ ] No secrets in the diff.
- [ ] If you changed a pin, an I2C address or a hardware assumption, you updated the table in `AGENTS.md`.

## Using AI agents

Agents read `AGENTS.md` (Claude Code reads it through `CLAUDE.md`). Review agent output like any other PR, and test it on the hardware.
