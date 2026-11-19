# Contributing

Aerocub was built for the Physical AI Hackathon Malaysia 2026. Contributions should keep `main` buildable and the demo usable on the board.

## Setup

1. Clone the repository or your fork. Install and export the pinned ESP-IDF toolchain. [Bring-up guide](docs/bring-up.md#install-the-firmware-toolchain)
2. From the repository root, run `cd firmware && idf.py --preview build`. Use the simulator to test without a board. [Emulator setup](docs/bring-up.md#emulate-the-board)
3. Keep credentials in git-ignored local files. Check board revisions, pins, and hardware assumptions against the shared project instructions. [AGENTS.md](AGENTS.md)

## Workflow

1. Open or take an issue so contributors can coordinate. Report vulnerabilities through the private reporting process. [Issue templates](https://github.com/Malaysia-Hardware-Hacking-Community/aerocub/issues/new/choose) · [Security policy](SECURITY.md)
2. Branch from `main` using `feat/<short-name>`, `fix/<short-name>`, or `docs/<short-name>`. Keep each pull request focused on one change.
3. Use commit messages such as `feat(pet): add hunger decay` or `fix(imu): debounce shake`. [Conventional Commits](https://www.conventionalcommits.org/)
4. Open a pull request using the template and include the checks you ran. One teammate reviews and approves before squash-merging.
5. If a change breaks `main`, restore the build before starting unrelated work.

## Style and verification

- Follow the surrounding code style and the repository’s [EditorConfig](.editorconfig). Keep unrelated formatting out of feature and fix diffs. Regenerate dependency locks with the pinned toolchain when changing ESP-IDF components.
- Build each affected profile with no new warnings in changed code. Use the workflow definition for exact flags, lockfile checks, and budgets. Run the standard simulator checks, the docking scenario, or the offline voice build as applicable. [CI definition](.github/workflows/ci.yml) · [Standard checks](docs/bring-up.md#continuous-integration) · [Docking](docs/bring-up.md#let-two-pets-visit) · [Offline voice](docs/bring-up.md#recognize-commands-on-the-board)
- Flash and verify firmware changes on the board when available. For docking, test two kits. Record the board revision and behavior, or explain the gap in the PR.
- Update the hardware table in `AGENTS.md` when a pin, address, or hardware assumption changes. Check the diff for credentials and redact device logs before sharing them.

## Contact maintainers

Direct private contact currently depends on access to an existing team channel. If you need a private channel, open an issue titled “Private maintainer contact requested” with only the request for contact. Share sensitive details after a maintainer provides a private channel. [Project issues](https://github.com/Malaysia-Hardware-Hacking-Community/aerocub/issues)

## Using AI agents

The same repository rules and verification requirements apply across harnesses and models. Review agent-written changes like any other contribution. [Shared instructions](AGENTS.md)

| Harness | How to load the project instructions |
| --- | --- |
| Codex CLI, Cursor, OpenCode, and GitHub Copilot CLI | Start in the repository root so the harness discovers `AGENTS.md`. |
| Claude Code | Start in the repository root. [CLAUDE.md](CLAUDE.md) imports the shared instructions. |
| Gemini CLI | Start in the repository root. [GEMINI.md](GEMINI.md) imports the shared instructions. |
| Herdr | Launch the underlying coding agent in a pane rooted at the task's worktree. The agent loads instructions using its own harness. |
| Other harnesses | Tell the agent to read and follow [AGENTS.md](AGENTS.md) before editing if it needs an explicit instruction file. |

### Parallel work in Herdr

Use one worktree per concurrent editing task. For example, create a worktree from an up-to-date `origin/main` and start Herdr from that directory. [Herdr quick start](https://herdr.dev/tui/docs/quick-start/)

```sh
git worktree add -b fix/audio-input ../aerocub-audio-input origin/main
cd ../aerocub-audio-input
herdr
```

Launch your coding agent in the new pane. Check `pwd` and `git status --short --branch` before editing or testing. Hand off the issue, worktree path, branch, current diff, and checks already run. Run automated simulator scenarios that use fixed ports one at a time on the same host.

### Codex CLI and EGM

From the repo root, use the EGM plugin. If it is missing, install it once and start a new Codex CLI session. [EGM Codex integration](https://github.com/google/elephant-goldfish-model/blob/main/docs/codex.md)

```sh
codex plugin marketplace add google/elephant-goldfish-model
codex plugin add egm@egm
codex plugin list --json
```

In the CLI, type `/skills` or `$` to select an installed skill. [Codex CLI skill selection](https://learn.chatgpt.com/docs/developer-commands?surface=cli#use-skills-with-skills)

| Work | Workflow |
| --- | --- |
| Contained bug fix or refactor | Use `egm-lite` for the checklist and final diff review. Ask the first Goldfish to diagnose a bug from its symptom and reproduction. Reproduce the failure, then rerun the same check on the fix. |
| Feature or optimization with cross-component trade-offs | Use `egm-brainstorm`, `egm-draft`, and `egm-review` to agree on the design and acceptance checks before implementation. Use a fresh review of the final diff to check the implementation against them. |
| Existing docs and code disagree | Use `egm-drift-report` with `docs/` as the starting directory. Verify each finding against the source or a reproducible check. |

In EGM Lite, describe the change, then use `checklist`, `exec`, and `review` at the skill’s prompts. Use `goldfish` after `checklist` when reviewing the plan first.

Give the Goldfish the target and relevant files. Use `fork_turns: "none"` or `fork_context: false`, whichever the native subagent tool supports. Repository instructions and filesystem access can still be available to the reviewer. If the tool cannot start a fresh context, record the review as unavailable. [EGM fresh-context reviewers](https://github.com/google/elephant-goldfish-model/blob/main/docs/codex.md#fresh-context-reviewers)

Review against the recorded starting commit and account for staged, unstaged, committed-in-scope, and new untracked files. Verify every checklist target, including relevant ignored files. Record incomplete coverage when a required target or baseline is unavailable.

The workflow borrows symptom-first diagnosis and complete-diff review from the Codex-compatible entries in the curated list. [Awesome EGM](https://github.com/ManzoliW/awesome-egm) · [Elephant/Goldfish workflows](https://github.com/Raj9914/elephant-goldfish#workflows)
