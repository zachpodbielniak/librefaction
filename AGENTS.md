# librefaction — Project Instructions

Native GLib/GObject player for Red Faction (2001), built on the `deps/libregnum` submodule. Assets stay in the player's install. Do not copy Volition files, text, or branding into this repository.

## Build

```bash
make                    # Release build
make DEBUG=1            # Debug build
make DEBUG=1 ASAN=1     # AddressSanitizer
make tests              # Build and run the hermetic suite
make show-config        # Show build configuration
make check-deps         # Verify dependencies
make print-deps         # Print required Fedora packages
```

Fedora packages: `gcc make pkgconf-pkg-config git glib2-devel json-glib-devel gobject-introspection-devel mesa-libGL-devel mesa-libEGL-devel libX11-devel libXrandr-devel libXinerama-devel libXcursor-devel libXi-devel wayland-devel wayland-protocols-devel libxkbcommon-devel`, plus libregnum's `openssl-devel sqlite-devel zlib-ng-compat-devel`.

## Code Style

- C standard: `-std=gnu89`
- Comments: `/* */` only — never `//`
- Indentation: TAB (4-space width)
- Naming: `LfxPascalCase` for types, `lfx_snake_case()` for functions, `LFX_UPPER_CASE` for macros
- Memory: use `g_autoptr()`, `g_steal_pointer()`
- Headers: include only `<librefaction.h>` — individual headers have `LIBREFACTION_INSIDE` guards
- GObject Introspection: public API has GTK-Doc comments with transfer/nullable annotations

## Key Files

- `src/librefaction.h` — umbrella header
- `src/lfx-error.h` — error domain
- `src/install/lfx-install-locator.h` — Steam native, Steam Flatpak, Lutris, Heroic
- `src/formats/lfx-vpp.h` — version-1 pack reader
- `src/formats/lfx-level.h` — PC level static geometry and player start
- `src/play/lfx-session.h` — window, walk, hitscan
- `config.mk` — version and flags
- `docs/roadmap.org` — what is not done yet

## Engine branch

`deps/libregnum` stays on `feat/librefaction-changes`. Do not commit to libregnum `master` and do not merge that branch. Other agents are landing unrelated engine work. Engine gaps needed by librefaction go on `feat/librefaction-changes` only.

## Provenance

This is not a clean-room. Compatibility facts may come from the player's install and from public community format notes. Implementation in this tree is original. Do not vendor Dash Faction, rf-reversed, or original game files.

## Testing

- Framework: GLib GTest
- Test files: `tests/test-*.c`
- `make tests` builds and runs them with `LIBREFACTION_NO_AUTODETECT=1` and opens no window
- A window smoke is opt-in and must not use the session display: `make test-window` (`WINDOW_DISPLAY=headless`, private mutter; Fedora packages `mutter` and `dbus-daemon`). `WINDOW_DISPLAY=host` is the only mode that opens on the user's display.

## Workflow

- Work happens in a git worktree under `trees/<name>` on its own branch (`git worktree add trees/<name> -b <branch> master`), never in the main checkout.
- Commits follow Conventional Commits (`feat(scope): ...`, `fix`, `docs`, `test`, `refactor`, ...). Do not push unless asked, except that a version bump is always pushed with its tag (see Versioning).
- Never mutate the host system to get a package: report the Fedora package name instead and add it to `docs/building.org`.

## Versioning

The version lives in `config.mk` (`VERSION_MAJOR`, `VERSION_MINOR`, `VERSION_MICRO`) and every release on master carries an annotated tag `v<MAJOR>.<MINOR>.<MICRO>` (e.g. `v0.1.0`) on the commit that sets it. `v0.1.0` is the first playable slice (install locator, VPP, one walkable level).

- **Micro** (+1): every change landing on master that changes what is built: bug fixes, patches, small features, options, polish (`fix`, `perf`, small `feat`, `refactor`). Changes that touch only docs, tests or tooling (`docs`, `test`, `ci`, `chore`) do not bump; they ride with the next release.
- **Minor** (+1, micro back to 0): a major feature: a new subsystem, a milestone, or anything that breaks compatibility with earlier versions (config keys, plugin/module API, hook values, GIR API).
- **Major**: never bumped without asking the user first.
- `API_VERSION` (GIR namespace / pkg-config name) and the shared-library soname are separate and not changed by these bumps.

One bump per landing, the highest kind it contains: an integration that merges several branches bumps once (minor if any is a major feature, else micro).

- **Every landing is released at once.** Each landing on master that changes the build bumps micro (or minor), is tagged and pushed immediately; nothing that changes the build waits on master untagged for a later release.
- **Milestones set the minor.** When `docs/roadmap.org` assigns versions to milestones, a milestone's completion bumps the minor to the version the roadmap gives it, micro back to 0. Branches merged before the milestone completes are micros of the previous minor. Tag the milestone right after `make clean all` and `make tests` (and `make gir` when the project generates GIR) pass with zero warnings; long opt-in suites run afterwards, and every fix they need lands as its own tagged and pushed micro.
- **Merging a branch** (the usual case): bump in the merge commit itself, so the tag marks the merge and the branch never carries a version:

  ```bash
  git merge --no-ff --no-commit feat/x     # resolve conflicts if any
  $EDITOR config.mk                        # bump VERSION_MINOR or VERSION_MICRO
  make clean all && make tests             # the targets the change needs
  git commit                               # merge message names the new version
  git tag -a v0.2.0 -m 'v0.2.0'
  git push origin master v0.2.0
  ```

  Fast-forward merges have no commit to hold the bump; use `--no-ff`. A merge that lands only docs/tests may fast-forward and is not tagged.
- **Working directly on master**: bump `config.mk` in the change's own commit (or, for a run of commits, in the last one), then tag that commit and push it with the tag.
- Tag only a commit whose `config.mk` matches the tag, after its build and tests pass; never move or delete a pushed tag; a broken release is fixed by the next micro.
