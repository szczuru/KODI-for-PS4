# Fork fix audit — 2026-12-05

Compared the fork with upstream `73a57c3` (0.1.4a), including the changes
since the previously reviewed `3471f58`. Hardware validation is still required.

## Build omissions found

| Fix | Finding | Action |
| --- | --- | --- |
| `patch-libcxx-etimedout.py` | Existed but was never called; ELF compared against 110 instead of Orbis 60 | Called before every core build; verified in run 47394272757 ELF; user confirmed Kodi starts |
| `patch-libc-wchar.sh` | Existed but was never called; that ELF still had 2-byte `wcslen` and `wmemcpy` | Call before every core build, after cache restore; retain private Python 2-byte helpers |
| `patch-absolute-relocs.py` | Called by package-port before SELF creation | Keep |
| `patch-openssl-noadx.py` | Called by package-port before SELF creation | Keep (PS4 CPU compatibility) |
| `patch-core-canary.py`, `patch-init-canaries.py` | Optional invasive diagnostic instrumentation | Do not enable for the working GUI |

## Upstream review

- Clean exit: upstream independently fixes the same SIGSYS by calling
  `sceSystemServiceLoadExec("exit")` after normal Kodi cleanup. The fork uses
  this path and records shutdown stages without falling back to libc exit.
- Adopted renderer allocation checks from upstream `misc.c`: an exhausted
  command buffer must not trigger an assertion or null dereference while
  clearing a render target. Also adopted the guard against a 32-bit index
  wrapping the vertex count.
- GPU timeout recovery: valuable; it retains submitted buffers until the GPU
  retires them. Not included in this package yet. Review recovery, flip state,
  and resource lifetime together; the supplied GUI log contains no GPU timeout.
- R8 font atlases: upstream also changes the matching font shader. Do not copy
  only the texture-format change: the shader must sample the same channel.
  The demonstrated text corruption in this fork is the unpatched wchar ABI.
- New allocator, bulk-memory accounting, owner quotas and runtime hooks span
  many overlay files and core patches. Not imported piecemeal into the older
  diagnostic series. They need a separately validated integration.
- PRX/SPRX add-on loading is useful but upstream itself lists the binary add-on
  matrix and multi-instance lifecycle as incomplete. This does not establish
  that arbitrary Linux Kodi binary add-ons work on PS4.
- Upstream switches to a runtime-only package and removes bundled/static PVR
  modifications. Do not silently drop the fork's existing features while merging.
- Upstream's explicit cached SWIG variable does not replace the fork's PATH fix:
  this Kodi revision finds SWIG with NO_CACHE. Keep the existing host-tool PATH.
- Upstream reports H.264 Videodec2 support; this update supplies no demonstrated
  hardware HEVC path for PS4 Slim. HEVC hardware remains a separate task.

## Media and language

`fetch-libjbc.sh` pins sleirsgoevy/ps4-libjbc at
`4dd18714fa7af7e15813d6a11537b60bb8c6f79c`. The mount helper temporarily
elevates privileges and restores them after exposing host `/mnt` inside the
application sandbox. This preserves `/app0`; it does not mount a raw optical
device or decrypt discs. `/mnt/disc` is usable only when the system has mounted
the medium. Check `media-access.log` on the real console.

Polish resource.language.pl_pl 11.0.95 comes from the official Piers add-on
repository and is SHA-256 checked before packaging. It is included offline;
existing language preferences are preserved.

Sources: [upstream port](https://github.com/washaka81/KODI-for-PS4/tree/73a57c3),
[libjbc](https://github.com/sleirsgoevy/ps4-libjbc/tree/4dd18714fa7af7e15813d6a11537b60bb8c6f79c),
[Polish add-on](https://mirrors.kodi.tv/addons/piers/resource.language.pl_pl/).

## Follow-up after console test

The next console logs confirmed normal exit and discovery of the Polish add-on.
Polish was disabled because it was not in addon-manifest.xml; packaging now
registers it as a required system resource, which also enables it in an existing
profile. Memory status mixed direct total with flexible availability; it now
reports direct total/availability together and keeps separate flexible diagnostics.

The full upstream renderer update, including GPU retirement protection and R8
font atlases, is now integrated with both font shader variants and generator /
validator updates. Allocation failures are logged in a bounded way. This is a
candidate fix for disappearing labels, pending a sustained console test.

The parent /mnt nullfs mount succeeded on console but opendir alone did not
prove disc content was readable. A separate /disc mount now targets the optical
filesystem directly. Root credentials are kept for media access while the
application directory namespace is preserved; credentials are restored on exit.
media-access.log now records directory entry counts and readdir errors.
