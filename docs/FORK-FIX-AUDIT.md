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

The next console logs confirmed Kodi teardown and discovery of the Polish add-on;
they did not establish that the console shell recovered normally.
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

## Follow-up: exhausted buffers and shell hangs

The subsequent console logs report `buffer: handle table exhausted capacity=2048`
in both renderer logs. Font cache eviction uses libc++ steady_clock and a 1000 ms
age limit. Disassembly of the shipped ELF shows steady_clock calling kernel
clock_gettime with the Linux clock ID 1, whereas the Orbis monotonic clock ID is 4.
The build now corrects only that function in chrono.cpp.o, with an explicit
instruction-pattern check and idempotent application after SDK cache restore.
Renderer performance logs include the live buffer count. A sustained console test
must establish that buffers are recycled and keyboard/menu labels remain visible.

Only the direct /disc mount exposed disc contents on console (six entries);
/mnt/disc remained empty. Mounting the whole host /mnt into a sandbox under
/mnt/sandbox also creates an ancestry cycle. Remove that parent mount and expose
only /disc, /usb0 and /usb1; unmount owned aliases after Kodi closes its files and
before restoring credentials and returning to the shell. This addresses a possible
cause of shell storage enumeration and shutdown hangs, not a proven diagnosis.
A fresh console restart is needed before testing to discard old runtime mounts.

The installed PKG contained APP_VER and VERSION `0.1.2`. Console metadata now uses
the required NN.NN format (`01.03`) independently of the source version and filename.
Package properties and shell exit still require hardware verification.

The controller-download crash log contains SIGABRT and only signal-handler frames.
It does not establish a network cause. Linker wrapping of abort records the caller
and a pre-signal backtrace to crash.log for the next failure.

HEVC software decoding is present in FFmpeg. Hardware HEVC has not been implemented
or validated; the experimental VideoDec2 route is H.264 only.

## Review of 31c61b7 through f061031 (2026-12-06)

- f781837 attempted to patch an overlay-only file before overlays were copied;
  the run failed before compilation. 84640ee removed that patch but temporarily
  left its series entry. f061031 corrected the overlay and series; its CI passed.
- f061031 introduced a blocking worker-to-GUI SendMsg. Application::Stop sets
  the stop flag, joins JobManager workers, and only then cleans messenger queues.
  A worker waiting for an unprocessed GUI callback can therefore block shutdown.
  Replace this with a coalesced atomic request consumed by the live GUI loop
  after its stop check. There are no callback payload lifetimes or worker waits.
- 31c61b7 removes per-label GPU buffer handles; the reported console log shows
  buffers=1, supporting that part of the change. It retains geometry in the CPU
  font cache and does not bound that cache or solve the separate flexible-memory
  pressure during repository loading. Visual correctness still needs console
  verification, including video subtitles and repeated keyboard use.
- Bundling Python modules is a download workaround, not a TLS fix or a port of
  InputStream Adaptive. The installer still rejects jobs below 64 MB flexible
  memory. An asynchronous cleanup request can help a subsequent attempt but
  does not guarantee that the current install will have enough memory.

This review fixes the shutdown wait cycle, not every possible shell hang.
No current console log files were present at the previously supplied local path.

## Repository installation crash (2026-12-07)

The new console backtrace matches the ELF from run 47640382385. The allocation
of 8,396,800 bytes fails with 5 MiB flexible memory available. The call chain is
`CZipFile::DecompressGzip -> CRepository::FetchIndex -> FetchIfChanged ->
CRepositoryUpdateJob::DoWork`. The latest log does not report a TLS handshake
failure. Direct memory availability does not satisfy this flexible-heap allocation.

The official Piers index inspected locally expands from about 2 MB to 20,341,510
bytes, containing 2,514 entries. The old path holds a growing expanded string,
then an entire XML DOM plus parsed addon metadata. Concurrent repository jobs
multiply that peak. The PS4 path now inflates into 16 KiB chunks and builds a DOM
for one addon at a time, retaining the usual platform filtering and checksum
verification. Update jobs are serialized through database commit. Malformed XML,
truncated/corrupt gzip, DTDs, excessive sizes and allocation exceptions reject the
update without replacing the existing repository database with partial results.
Expat is pinned and cached separately; native sanitizer tests run before cross-build.

FanFilm's current 2026.11.28.0 manifest requires `script.module.inputstreamhelper`,
not `inputstream.adaptive`. The helper is Python; Adaptive is a separate native
demuxer for DASH/HLS. The official repository has no PS4 binary. This port's SDK
dlopen is stubbed, and PVR works through a statically linked addon entry point.
Adaptive therefore needs a real PS4 build, Bento4 and a separate static entry-point
registration alongside PVR (not a Linux binary or a false platform declaration).
Widevine support is a separate problem; it is not supplied by this repository fix.
InputStream Adaptive remains unported, and this fix still needs installation and
playback verification on the console.
