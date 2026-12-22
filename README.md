# KODI for PS4

**[Wersja polska](README.pl.md)** | [English](README.md)

**Release base: `0.1.2`** (Kodi 22.0 RC2 Piers). Package versions are
independent of the Kodi version; diagnostic iterations are tracked in
`CHANGELOG.md`. Nothing is published until it passes console validation.
See `VERSION`, `CHANGELOG.md` and `docs/STATUS.md`.

This fork applies a separate PS4 development patch series to Kodi. Its
current comparison point in the sibling PS4 project is
`washaka81/KODI-for-PS4` commit `59ab555` (0.1.6-alpha-1). The feature and
build differences, validation state, and pull request steps are in
[`docs/UPSTREAM-DELTA.md`](docs/UPSTREAM-DELTA.md).

A native port of Kodi to the PlayStation 4, built with the OpenOrbis
toolchain and a small GLES2/EGL shim on top of **sceGnm + sceVideoOut**
(no Piglet/OpenGL).

The Kodi source tree is **not vendored**. The port is kept as a patch series
in `port/` and applied to a clean Kodi checkout; `src/kodi` is a disposable
working tree. This keeps the port close to upstream and makes updates
reviewable.

## Status

This fork is rebuilding the upstream development series on GitHub Actions.
The upstream results below have not yet been reproduced on our PS4 Slim
(firmware 9.00). Runtime data and logs use `/data/kodi`.
The optical disc source uses the filesystem already exposed by the system.
The USB (NTFS) source lists partitions which Kodi can read through the PS4
device API. Kodi opens NTFS volumes with a pinned, read-only NTFS-3G library.
It does not mount them into an operating-system directory. See
[`docs/UPSTREAM-DELTA.md`](docs/UPSTREAM-DELTA.md) for known limits and
validation details.

To browse a USB drive, open **Videos → Files → Add videos → Browse → USB
(NTFS)**, then choose its partition, such as `da1p1`. You can also add the
Kodi path `ntfs://usb/` as a video source. Files are read only. The previous
`script.ps4.usbcheck` addon is for diagnostics and is not needed to browse
the NTFS source.

### Video decoding in the development package

A PS4 Slim on firmware 9.00 returned Videodec2 frames for AVC 1080p,
HEVC Main and Main10 at 2160p. Cached readback took about 6 ms for
8-bit UHD and 10 ms for Main10. Decoding can still exceed the frame
budget, especially on high-bitrate 60 fps material. For known compatible
profiles the port asks the firmware to
create a decoder per stream. The selection log records an attempt.
Look for `Videodec2 first frame` to confirm output and check for a later
`hardware-fallback`. Unsupported inputs and failed probes use FFmpeg.

- H.264 Baseline, Main and High 8-bit up to 1920x1088.
- HEVC Main 8-bit and Main10 10-bit up to 4096x2160. The video surface
  is converted to 8-bit NV12. This does not enable HDR or UHD display output.
- Use half-size readback for 3840-wide HEVC Main and Main10 surfaces
  1440 to 2160 lines high and divisible by four. Profile 8 Dolby Vision
  streams with a standalone HDR10 or HLG layer can use this HEVC path.
  Dolby Vision processing and HDR output remain unavailable.
- Use `/data/kodi/videodec2-full-uhd` to compare with full-size readback.
  For 3840-wide Main and Main10, `/data/kodi/videodec2-serial` disables
  two-frame pipelining. Look for `videodec2: memory` on opening a decoder
  and `videodec2: timing` every 24 frames. Cached readback reports `wc=0`.
- Larger frames exceeding the shim's 4096-pixel texture limit are
  decoded in software and scaled to fit 1920x1080 before texture upload.
  When late, UHD HEVC can skip disposable pictures before FPS calibration.
  Look for "videodec2: skipped non-reference pictures" on the hardware path.
  A successful memory query is not enough to prove the firmware created the
  decoder. The development series retries HEVC creation with a serial
  pipeline and a smaller reference budget after `CreateDecoder` fails.
  Check for `videodec2: retry HEVC configuration` in kodi.log. The retries
  still need console validation on the files which previously fell back.
  Real-time 8K playback is not expected.
- No enable file is needed. To force software create an empty
  `/data/kodi/videodec2-off`, or use `videodec2-h264-off` or
  `videodec2-hevc-off` in the same folder for one codec. Reopen the
  video after changing a file. Remove the file to restore automatic selection.

The PS4 sink asks ActiveAE for stereo float PCM at 48 kHz. A drained
MAIN port is reused between streams and closed at audio engine disposal.
Failed ports are discarded. Check for `reusing MAIN port` in kodi.log.

### Upstream status

- Kodi core builds, links and starts on the PS4.
- The Estuary GUI renders through the GNM/GLES shim; text, menus and the
  controller work.
- Video uses the hardware H.264 decoder (Videodec2) on the video plane;
  854x480 (SD/BT.601) and 1080p streams render through the same YUV2RGB
  image path at ~59.9 fps. The live SD/BT.601 case is validated end to end.
- Audio is stereo PCM through `sceAudioOut`. Live streams use the audio
  clock as the A/V master (clock feedback); startup is anchored to the
  audio in flight and the previous ~1 s resampler oscillation is gone. A
  rebuffer watchdog is implemented; its deliberate live-stall test is
  still pending.
- Network works: native `libSceHttp`/`libSceSsl` transport for FFmpeg
  HTTP(S) (HLS, DASH, MP4, MPEG-TS); Curl keeps OpenSSL for M3U, logos,
  EPG and addons. The native client is the one accepted by the live CDN
  WAF; OpenSSL and mbedTLS are reset after the master. Toggle:
  `/data/kodi/native-http` or `native-https`. See
  `docs/ARCHITECTURE.md`.
- System Info reads real memory, CPU usage/frequency/temperature and
  storage through `statvfs("/user")` (no AppContent, which could crash).
- First boot builds a hardware/TV profile: model, firmware, language,
  date/time format, time zone, HDMI mode, safe area, HDR10 capability and
  network. Kodi applies the console `TZ` and a matching locale.
- `pvr.iptvsimple` 22.6.5 (PVR API 9.2.0) is packaged and usable for
  M3U/HLS/TS. The development series (`--diag`) also builds
  `inputstream.adaptive` 22.3.24 for DASH/HLS. Widevine CDM and
  `inputstream.ffmpegdirect` are not available on PS4.
- PS4 applications can be launched from Kodi through the native builtin
  `LaunchPS4App(titleId)` (`sceLncUtilLaunchApp`), plus the
  `script.ps4.launcher` addon.
- Python support works: CPython 3.14.6 is cross-compiled for Orbis, Kodi
  links it statically and the package ships the stdlib. Services and
  plugins run (`interpreter ready` in ~70-162 ms). See
  `docs/ARCHITECTURE.md`.
- The GLES shim is built with `-O2 -march=btver2` and SSE/SSSE3/SSE4.1
  routines for texture uploads and font UVs. It is smaller than the
  `-O0` build. See `docs/ARCHITECTURE.md`.

### 0.1.2-alpha1

This alpha consolidates the validated SD/BT.601 work:

- The BT.601 SD channel uses the same base YUV2RGB shader as the BT.709
  channels, with the source YUV matrix and the 896-pixel packed FBO.
- Live A/V sync anchors the clock to the real audio in flight and uses
  audio-master clock feedback; the rebuffer watchdog flushes and re-runs
  the start sync after a long stall.
- Static calibration patterns (1080p/4K brightness, colour and contrast)
  are available in the local calibration folder; the image path is
  measured within ±2 levels of the source.
- Pending: exact linear BT.601→BT.709 primaries conversion, the `flex`
  memory pressure under the 395-channel workload, 4K output/HDR, and
  full add-on coverage. The release series promotion is pending; this
  alpha is built from the development series.

The PKG is generic; test M3U/logos are user data and are not shipped.
See `docs/STATUS.md`, `docs/ARCHITECTURE.md`, `docs/BUILD.md` and
`CHANGELOG.md`.

## Documentation

- Status and known limitations: `docs/STATUS.md`
- Architecture and translator layers: `docs/ARCHITECTURE.md`
- Build and packaging: `docs/BUILD.md`
- Release process: `docs/RELEASE.md`
- Coding rules: `docs/coding-rules.md`
- Community standards: `docs/COMMUNITY-STANDARDS.md`
- Privacy: `PRIVACY.md`
- Port workflow: `port/README.md`
- Changelog: `CHANGELOG.md`

## Requirements

- Linux host (the OpenOrbis toolchain is Linux-only; use Docker/WSL on
  macOS/Windows).
- Host tools: `git`, `curl`, `tar`, `clang`, `cmake`, `make`, `ar`,
  `python3`, `pkg-config`, `glslc` and the PCRE2 development files
  (`libpcre2-8`) used by the host SWIG build.
- `./build.sh --all` downloads the OpenOrbis toolchain when it is not
  found, clones Kodi at the commit in `port/base.conf`, bootstraps SWIG
  and the target libraries, applies the port series, builds and packages.
- To use an existing toolchain, set `PS4SDK`/`OO_PS4_TOOLCHAIN`.
- For packaging: `PkgTool.Core` from the OpenOrbis toolchain. `pkg_build`
  may need OpenSSL 1.1; if your distribution does not provide it, point
  `LD_LIBRARY_PATH` at a compatible copy.

## Quick start

```bash
git clone https://github.com/washaka81/KODI-for-PS4.git
cd KODI-for-PS4

# One command: toolchain + Kodi + dependencies + port + build + PKG.
# --diag builds the validated 0.1.2-alpha1 development series.
./build.sh --all --diag
```

Use `./build.sh --all` for the release series, and a later `./build.sh`
for incremental builds. The first run downloads the toolchain (~152 MB)
and builds the target dependencies, so it takes a while.

The PKG is written to `dist/kodi-ps4-<version>.pkg` and its SHA-256 is
printed. The script runs the privacy check before packaging and never
includes `userdata`, M3U/EPG lists, logs, databases or keys. No prebuilt
binaries are stored in the repository.

### Operating systems

- **Linux:** native (the only platform supported by the OpenOrbis
  toolchain).
- **Windows:** run inside **WSL2** (Ubuntu). Native Git Bash cannot use the
  Linux PS4 toolchain.
- **macOS:** use Docker with a Linux image that provides `clang`, `cmake`,
  `make`, `python3` and the mounted toolchain:
  ```bash
  export PS4SDK=/path/to/PS4Toolchain
  export KODI_PS4_DOCKER_IMAGE=your-linux-image
  ./build.sh
  ```
  Without Docker, use a Linux VM.

### GitHub and versions

`./build.sh --tag` creates the local `v<version>` tag. Publishing to GitHub
is only done with `./build.sh --push --validated`, after testing the PKG on
console and reviewing the logs. The script never publishes user data; see
`PRIVACY.md`.

## Port layout

```text
port/base.conf   upstream Kodi commit the port is applied on
port/patches/    ordered patch series (plain diffs)
port/series      patch order
port/overlay/    new files not covered by the patches
port/addons/     packaged addons that are not part of the Kodi tree
scripts/         build, packaging and port-maintenance helpers
tools/gnm-engine GLES2/EGL shim and GNM test engine
cmake/           PS4 toolchain files
```

`port/addons/script.ps4.launcher` is copied into the package by
`scripts/package-port.sh`; `scripts/build-pvr-iptvsimple.sh` installs
`pvr.iptvsimple` with its full `resources/` directory.

## PVR / IPTV

`pvr.iptvsimple` is built out-of-tree from a pinned commit
(`f917044`, version 22.6.5). The package includes the addon and its
`resources/instance-settings.xml`, so **Configure** shows the General,
EPG, Channel logos, Timeshift and Advanced categories.

`scripts/build-pvr-iptvsimple.sh` builds the addon and installs it into the
Kodi build tree; `scripts/package-port.sh` calls it automatically. It needs
`pugixml` and `liblzma` for the target, which `scripts/setup-m1-deps.sh`
builds.

Enable it in **Settings → PVR & TV → PVR clients**, then configure the M3U
URL/path and the optional XMLTV EPG URL. The internal FFmpeg player handles
HLS/TS. Development builds include a native, statically linked
`inputstream.adaptive` for DASH/HLS and ClearKey. It appears under
**Add-ons → My add-ons → VideoPlayer InputStream → InputStream Adaptive**.
Console playback validation is still required; Widevine and
`inputstream.ffmpegdirect` are not implemented.

## Python addons

Kodi embeds CPython; it does not compile Python plugins.
`scripts/build-python-ps4.sh` cross-compiles CPython 3.14.6 for Orbis into
`/tmp/kodi-deps-ps4` (static `libpython`, headers and stdlib), and
`scripts/configure-kodi-ps4.sh` enables `ENABLE_PYTHON=ON` automatically
when it finds it. The package ships the stdlib under
`system/python/lib/python3.14`; `XBPython` sets `PYTHONHOME` to that path.

`_ssl`, `_hashlib`, `_socket`, `_sqlite3`, `zlib`, `_lzma`, `_decimal`,
`pyexpat`, `_elementtree`, `hashlib` and the usual pure-Python stdlib are
included. Known pending modules are `_ctypes` (libffi) and `_uuid`. See `docs/ARCHITECTURE.md`.

The native `LaunchPS4App` builtin works without Python and can be bound to
a key or called from a favorite/JSON-RPC.

Installed applications appear on **Home → Games**, in **Games** and under
**Add-ons → My add-ons → Program add-ons → PS4 App Launcher**.
Development builds scan installed title IDs and names at startup and save
the list in `/data/kodi/ps4-installed-apps.json`. To override a label,
add an entry to `special://userdata/ps4-apps.json` with `title_id` and `name`.

Kodi reads `/user/appmeta/<TITLE_ID>/icon0.png` during the scan. Compressed
icons stay in RAM and bypass the thumbnail file cache. Missing, oversized
or rejected icons use the default game artwork. Restart Kodi after
installing an application or changing its icon.

## Updating Kodi

```bash
./scripts/kodi-port.sh update origin/master
```

The command tests the patch series on the new base and only updates
`base.conf` when every patch applies. If there are conflicts it leaves a
worktree to resolve and prints the `finalize` command. See `port/README.md`
for details.

## Community

- Contributing: `CONTRIBUTING.md`
- Code of conduct: `CODE_OF_CONDUCT.md`
- Security policy: `SECURITY.md`
- Privacy and data policy: `PRIVACY.md`
- License and third-party notices: `LICENSE`, `NOTICE.md`
- Issue and pull-request templates: `.github/`
- Community standards status: `docs/COMMUNITY-STANDARDS.md`

## License

Kodi is licensed under GPL-2.0-or-later. This repository is distributed
under the GNU General Public License v3.0; see `LICENSE` and `NOTICE.md`.
Third-party components in `tools/gnm-engine/shared/src/libs` and
`tools/liborbispkg` keep their own licenses. Contributions are accepted
under the repository license.
