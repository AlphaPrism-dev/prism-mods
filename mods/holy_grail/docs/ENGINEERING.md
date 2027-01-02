# Engineering and verification

## Upstream and priorities

On December 13, 2026, the upstream heads matched the handoff pins. `prism-mods` was at `de2a2232cf26df3fb9859702fe468336f4f24d78` and `prism-loader` was at `f94f1ae80071ed44ddba8186c97ad03eb6429185`. SMOD v2 supplies a relocatable menu and on/off/config callbacks. The `.APP` notes are work in progress. The A7 III loader test requires firmware libraries and the QEMU workflow requires a compatible guest image and emulator build. The preview uses the SDK packer and firmware-free ARM Unicorn. [Loader](https://github.com/AlphaPrism-dev/prism-loader) · [App-format notes](https://github.com/AlphaPrism-dev/prism-loader/blob/f94f1ae80071ed44ddba8186c97ad03eb6429185/docs/framework/5_dotapp_format.md) · [A7 III 4.04 identity](https://github.com/AlphaPrism-dev/devices/blob/main/src/a6400/targets/bodies/ilce_7m3.py) · [Emulators](https://github.com/AlphaPrism-dev/emulators)

1. **Completed.** Verify the archive and reproduce controller parity before changing capture behavior.
2. **Completed.** Prevent stale callbacks from affecting a restarted take. Detect clock regression, missed triggers and overlong processing. Preserve delivered JPEGs and attempt shutter and ISO restoration even when capture fails.
3. **Completed.** Add a shutter ceiling and bounded recovery for unavailable previews. Test both cadences and directions, cloud and clip behavior, saturation and the ARM menu.
4. **Awaiting upstream.** Agree on the A7 III capture and metering service and the distribution boundary for an AGPL module. Integrate against the verified firmware and exercise cancellation before a camera release.
5. **Awaiting hardware.** Verify timing, fixed aperture, ARW writes and restoration on a supervised bench. Then import a real sequence in LRTimelapse.

AlphaPrism issue #1251 concerns exposures longer than 30 seconds in Sony's built-in interval shooting. Overdrive uses a 30 s maximum on its A7 III shutter ladder. Sony's interval shooting can track luminance in auto exposure. Photographers have used qDslrDashboard with a remote Sony workflow, and SonyHolyGrailTimelapse is a separate OpenMemories application. The AlphaPrism search found no camera-ready equivalent. [Issue #1251](https://github.com/AlphaPrism-dev/prism-research/issues/1251) · [Sony interval shooting](https://helpguide.sony.net/ilc/1720/v1/en/contents/TP0002287116.html) · [Photographer's qDslrDashboard test](https://forum.lrtimelapse.com/Thread-newbie-learning-the-tools-overly-bland-transitions?pid=45837) · [OpenMemories project](https://github.com/Frosbe/SonyHolyGrailTimelapse)

## Controls and scheduling

The offline preview packages the [α7 III simulator](https://time-lapse-overdrive-a7iii.jebagu.chatgpt.site/#revised) in one HTML file. The camera and each LCD use separate documents so the original controls and per-version take histories remain independent. All three instantiate the same WebAssembly built from `src/grail.c`. The simulator supplies synthetic camera operations and advances a virtual clock. The first deadline comes from `hg_start_delay` and `DUE`. The host applies a simulated 80 ms settings check before the first trigger.

When embedded by AlphaPrism Simulator, the existing menu controls transfer the eight initial SMOD values to the Revised screen. Changes in the preview stay local. The separate exposure chart uses its own test sequence.

The SMOD **Time Lapse Overdrive** submenu has eight setting rows. It defaults to fixed cadence, a 5 s base and 15 s night interval, 900 frames, ISO 6400 ceiling, −1.5 EV night target, highlight guard on, and a 30 s shutter ceiling. The SMOD reserves 1 s for processing and recording. The browser and tethered host expose the reserve separately. The maximum planned shutter is the lesser of the selected ceiling and the frame's own interval minus reserve.

The [SMNU trailer](https://github.com/AlphaPrism-dev/prism-loader/blob/f94f1ae80071ed44ddba8186c97ad03eb6429185/docs/framework/4_dotmod_format.md) allows eight rows of up to six choices. Two rows gain choices at the end, so existing indices and defaults keep their meaning.

| Row (zero-based) | Choices in order |
| --- | --- |
| 0 · Interval / start delay | Fixed and adaptive pairs for immediate, 2 s and 10 s starts |
| 6 · Highlight guard / ramp | Guard off or on with shutter and ISO, then guard on with balanced shutter and ISO, shutter/aperture/ISO, or balanced shutter/aperture/ISO |

In the two aperture presets the allowed range is f/2.8 to f/11. Dusk adjustments use shutter, then aperture if enabled, then ISO. Dawn reverses the order. Balanced allocation skips the previous control when possible, including across frames. If no other control can move, it retries with that restriction cleared. Aperture changes affect depth of field and can introduce flicker.

Intervals describe trigger-to-trigger time. Adaptive mode interpolates from the base interval at 8 EV to the night interval at −2 EV. The next deadline is based on the accepted trigger. More than 500 ms of lateness stops the take before another exposure starts. Two consecutive captures with unavailable metering can hold exposure and skip history updates. The third stops the take. A malformed measurement, unexpected future ticket, exposure readback mismatch or camera I/O failure stops the take immediately.

The first valid observation anchors VIEW's calibration. The controller uses nominal one-third-stop shutter, aperture and ISO steps, a 0.25 EV setting tolerance and the VIEW 300 s and 480 s trend windows, 0.4 EV/h deadband, 30 EV/h rate limit and chronological slope trimming. Highlight protection retains VIEW's 0.333 EV increments and its fourth step from 0.999 to 1.332 EV. A positive trend flag means brightening. A negative flag means darkening.

Parity compares five continuous outputs with identical input observations. JPEG metering adapts the jpeg-lum upper-half calculation to host-supplied histograms and adds a small-preview guard. VIEW's original JPEG sampling and crop pipeline, lens tables, dynamic write-time estimation, motion control and HDR are outside this port.

## Host contract

The embedded code uses one serialized run. The host drives OFF → ARMED → READY → PENDING → READY or DONE. Errors enter FAULT. C entry points return without blocking. See the types and indices in `src/grail.h`.

1. Acquire a manual-exposure session with a RAW stills destination. Save the settings the host will own. Read shutter, ISO and aperture. Aperture thirds are `round(6 * log2(f_number))`. The SMOD loader supplies eight menu bytes to `hg_on`. The desktop API uses `hg_setup` and `hg_shutter_limit`. After the final menu change, the host may call `hg_frame_count(1…9999)`, `hg_start_delay(0…359999)` in seconds and `hg_ramp_params(mode, min_av, max_av)` with ordered limits in 0…30 thirds. Each override requires ARMED. Check for success and call `hg_begin` to validate the opening exposure.
2. Provide monotonic milliseconds relative to the start of the take. The first `DUE` already includes the delay. Schedule against `DUE` and use `hg_check_time` before dispatch and at completion. Apply the planned settings in advance. Confirm shutter, ISO, aperture and M mode at trigger time. Only a positive ticket from `hg_claim` authorizes a trigger.
3. Deliver a terminal capture event with that ticket. Fill all 256 bins from `hg_bins` with max(R,G,B) counts from a stable 8-bit preview and call `hg_meter(ticket)`. A calibrated provider can use `hg_observe` with luminance in EV and bins 254 and 255 normalized to a histogram sum of 256. Use `hg_hold_meter` for an explicitly unavailable preview or `hg_capture_failed` for failed capture.
4. On success, cancellation, timeout or loss of the session, stop dispatching triggers. Cancel or drain outstanding work before restoring settings. Call `hg_off` and report capture and restoration errors separately. The C run rejects stale tickets after restart. The transport must also quiesce an old capture before allowing a new take.

The Python capture tool implements this lifecycle synchronously for simulation and libgphoto2. It keeps the original fixed-aperture, immediate-start presets and detects late work as calls return. An in-flight libgphoto2 call can block, and a disconnected body may require manual restoration.

### AlphaPrism service requested

The camera adapter needs a serialized monotonic timer callback, nonblocking shutter and ISO get/set and readback, manual mode and aperture validation, a single RAW-to-card trigger, a ticketed capture-complete event with a preview histogram or calibrated preview, and cancel/drain completion before snapshot restoration. Enable aperture ramps only with verified lens limits, aperture control, readback and restoration. The service must define thread ownership, buffer lifetime, card error handling, menu-off and shutdown. The current evaluation module uses zero firmware hooks and declares zero hardware targets.

## Dependencies and evidence

| Dependency | Role |
| --- | --- |
| C standard integer types | Controller and ARM/WASM targets |
| System C compiler, Zig 0.13.0 | Host and freestanding builds |
| Pinned AlphaPrism loader, pyelftools 0.32 | Linker script, SMOD packaging and ELF inspection |
| Node.js 22 in CI | Unmodified VIEW JavaScript comparison |
| Unicorn 2.1.4 | ARM execution and memory guard checks |
| Pillow 13.0.0, piexif 1.1.3 | JPEG generation, histogram and metadata checks |
| Playwright 1.55.0, Chromium | Offline browser tests |
| Optional gphoto2 2.6.4 and system libgphoto2 | Experimental PC Remote transport |

At the 2 s base interval, the 480 s history contains at most 240 retained samples. The Cortex-A5-targeted build uses 8,088 bytes of state within the 12,288-byte reserved region. A dense 256-bin measurement at full history executed 40,077 emulated instructions and touched 176 stack bytes. The module's code section is 6,488 bytes. Physical capture latency, camera CPU load and power draw require bench measurement.

The VIEW comparison pins all three unchanged reference files by SHA-256. Browser tests cover 1,200 px and 390 px, both cadences and directions, cap enforcement, playback, CSV and source export. ExifTool verified 120 handoff JPEGs with manual exposure, fixed f/4 and six shutter speeds. Wizard activation and Sony ARW processing still require desktop validation. [Verification commands](../README.md#build-and-test)
