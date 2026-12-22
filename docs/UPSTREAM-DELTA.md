# PS4 fork differences from upstream

## Comparison point

This document describes this fork's Kodi port and development build against
[`washaka81/KODI-for-PS4`](https://github.com/washaka81/KODI-for-PS4) main at
`59ab555` (0.1.6-alpha-1). The Kodi source pin is the separate commit in
[`port/base.conf`](../port/base.conf). The `port/diag` series currently
contains 52 ordered PS4 patches. It is the series used by the GitHub Actions
development-package workflow. The small `port/` release series is separate.

The upstream main branch has advanced since the common ancestor. This fork's
changes are recorded in a patch series and overlays rather than as an update
to the upstream project's release snapshot. Review the current diff and the
CI result before proposing it upstream. Do not describe the current Actions
PKG as an upstream release or a console-validated release.

## What this fork adds

| Area | Changes in this fork | State and limits |
|---|---|---|
| PS4 build and launch | OpenOrbis cross-build, PS4 package workflow, native startup and shell exit, platform ABI glue, console services, pad and audio setup. | Earlier development PKGs booted on a PS4 Slim with firmware 9.00 and GoldHEN. The latest source revision builds in GitHub Actions; each new PKG still needs a console check. |
| Graphics | GNM-backed GLES/EGL shim, shader translation, texture upload and GPU-memory paths, font fixes, bounds and allocation checks. | Kodi menus, artwork and controller input have been tested on console. Later reports still include intermittent Kodi crashes. |
| Memory and stability | PS4 RAM accounting, direct-memory integration, allocator and thread fixes, SQLite WAL/locking, add-on lifecycle and shutdown fixes, keyboard input cancellation. | These changes address observed failures, but shutdown hangs and crashes have not been ruled out. A complete soak test is not claimed. |
| Python and add-ons | CPython is built for Orbis and linked into Kodi. Python stdlib and selected add-on modules are packaged. Kodi repositories, plug-ins and service add-ons can run. | FanFilm has launched on console, but some dialogs, providers and playback remain inconsistent. TVP VOD was later confirmed by the user; its separate add-on ZIP is not part of this branch. |
| Language and games | Polish interface resources, installed PS4 app names and icons, a Games home row, the PS4 App Launcher and the `LaunchPS4App(titleId)` builtin. | The user's PS4 test confirmed titles and icons appear. |
| Network and repositories | PS4 socket and TLS handling, native `libSceHttp`/`libSceSsl` transport for FFmpeg, repository XML parsing and build recovery. | TVP VOD playback was user-confirmed on console. FanFilm and arbitrary providers still depend on their services and codecs. |
| Live TV | Pinned `pvr.iptvsimple` package and an out-of-tree `inputstream.adaptive` build for HLS/DASH. | Console validation is still required for every stream and DRM combination. Widevine is not provided. |
| Discs and removable media | Kodi exposes the system-readable optical disc filesystem. PS4 USB diagnostics report visible devices and partition headers. The development VFS includes a read-only NTFS-3G reader at `ntfs://usb/`. | The user's native USB diagnostic detected NTFS at `/dev/da1p1`. Kodi VFS integration is compiled, but the new NTFS browsing path has not yet been confirmed on-console. It does not create an operating-system mount or write to the disk. |
| Video | FFmpeg Videodec2 support for compatible H.264 and HEVC streams, 10-bit-to-NV12 handling, UHD surface readback, late disposable-frame skipping and a retry path for failed HEVC decoder creation. | The user's logs confirm hardware decode for 4K 8-bit. A 4K Main10 `CreateDecoder` call failed with `0x811d0100`, so that run fell back to software. The next development build retries with lower resource settings. 8K remains software-decoded and is not expected to play in real time. |
| CI and diagnostics | GitHub Actions compiles the package and verifies ELF symbols, patch applicability, Python/runtime paths, memory and networking fixes, shader assets, and host-side checks. Verified upstream FFmpeg archives are cached with SHA-512 validation and fetched from a fallback host when needed. | Run [50652801597](https://github.com/szczuru/KODI-for-PS4/actions/runs/50652801597) completed successfully for commit `52fb009`. A green Actions run verifies packaging and build checks; it cannot replace testing the PKG on the PS4. |

## Relationship to upstream changes

This fork reviewed the later 0.1.4, 0.1.5 and 0.1.6 upstream snapshots.
Relevant memory and thread changes are recorded in
[`FORK-FIX-AUDIT.md`](FORK-FIX-AUDIT.md), and selected fixes are carried in
the PS4 series. The fork does not claim that every upstream change has been
ported. In particular, upstream-only Python modules that require additional
target libraries or exported symbols need their own PS4 build and runtime
checks before inclusion. Rebase or cherry-pick further upstream work against
the pinned Kodi tree and rerun the Actions workflow.

## How to open a pull request

The current working branch is `codex/ps4-baseline` on the `szczuru/KODI-for-PS4`
fork. Its recent commits are already pushed. To propose this branch to the
original project:

1. Open GitHub's compare page for
   [`washaka81/KODI-for-PS4`](https://github.com/washaka81/KODI-for-PS4/compare/main...szczuru:codex/ps4-baseline).
2. Set the base repository to `washaka81/KODI-for-PS4`, base branch to
   `main`, head repository to `szczuru/KODI-for-PS4` and compare branch to
   `codex/ps4-baseline`.
3. Review the full file diff. GitHub compares the whole branch from its
   common ancestor, so the PR contains the port work since that point, not
   only the latest NTFS and HEVC commits.
4. Create a draft PR. Include the latest green Actions run, the PS4 model and
   firmware, and which features have and have not been tested on console.
   Keep console logs, profiles, credentials and generated PKGs out of the PR.

The equivalent GitHub CLI command is:

```sh
gh pr create --draft \
  --repo washaka81/KODI-for-PS4 \
  --base main \
  --head szczuru:codex/ps4-baseline \
  --title "PS4: port Kodi platform and development build" \
  --body-file docs/UPSTREAM-DELTA.md
```

Before opening a non-draft PR, ask the upstream maintainers whether they want
the full PS4 port series or smaller reviewable submissions. The full diff is
substantial and still includes features awaiting console validation.
