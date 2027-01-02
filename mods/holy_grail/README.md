# Time Lapse Overdrive

[**Try the app on the Sony α7 III simulator**](https://time-lapse-overdrive-a7iii.jebagu.chatgpt.site/#revised) · [Mobile view](docs/simulator-mobile.webp) · [Build this revision offline](#build-and-test)

[![Revised interface on the α7 III with shutter, aperture and ISO ramping selected](docs/simulator-desktop.webp)](https://time-lapse-overdrive-a7iii.jebagu.chatgpt.site/#revised)

Use the controls on the camera or click the LCD. In **Camera → Ramp Params**, select **Shutter + Aperture + ISO**. Choose **Time** to set the frame count and start delay. Select **Start**, confirm the take, then choose **Simulation → Run to result** to skip the wait. Open **Review Frames** and scrub to see the settings for each shot.

Time Lapse Overdrive is a Holy Grail time-lapse controller for Sony cameras. A Holy Grail time-lapse adjusts exposure between frames so a sequence can stay well exposed through a sunrise or sunset, when a fixed exposure would leave part of it too bright or too dark.

[![Watch on YouTube](https://i.ytimg.com/vi/6umcTzLKNuA/hqdefault.jpg)](https://youtu.be/6umcTzLKNuA)

[Example day to night time lapse using these techniques](https://youtu.be/6umcTzLKNuA)

Sony used to offer a Time-lapse app with sunrise and sunset modes through PlayMemories Camera Apps on older A7 bodies such as the A7 II. The A7 III came without support for that platform, and Sony ended app downloads on August 31, 2025. Installed copies still work on compatible cameras. Sony's shutdown notice left the reason for retiring the service unstated. [Sony's Time-lapse app](https://www.sony.com/electronics/support/articles/00021763) · [PlayMemories shutdown notice](https://www.sony.com/electronics/support/articles/00289030)

The A7 III's built-in interval shooting offers auto-exposure tracking. The missing control is a configurable shutter and ISO ramp while shooting in manual exposure mode, with aperture fixed and limits I can set before the shoot. [Sony A7 III interval shooting guide](https://helpguide.sony.net/ilc/1720/v1/en/contents/TP0002287116.html)

## Current preview

**v1.0.0-preview.4** brings the four exposure ramps from the [revised camera simulator](https://time-lapse-overdrive-a7iii.jebagu.chatgpt.site/#revised) to the AlphaPrism SMOD v2 preview and offline simulator. Turning the mod on arms the controller. In-camera shooting on the Sony A7 III (ILCE-7M3, firmware 4.04) still needs a supported AlphaPrism capture and metering adapter.

By default, aperture stays fixed. At dusk the controller lengthens the shutter duration before raising ISO. At dawn it lowers ISO first. Select **S+Av+ISO** to let the controller adjust aperture between those steps. Either mode has a balanced (`bal`) option that alternates controls when possible.

The eight-row mod menu keeps the previous frame presets and adds 2 s and 10 s self-timers to both interval modes. The aperture presets cover f/2.8 to f/11. The controller API and Revised screen also accept an exact frame count, a custom delay and adjustable aperture limits.

The hosted demo shows the published camera interface. The offline build uses this checkout's controller. Both start on **Revised** and include **Original** and **Current** for comparison. Each interface keeps its own settings and simulated takes until the page reloads.

## Compatibility

| Environment | Verified capability |
| --- | --- |
| macOS ARM64 | Native controller, VIEW comparison, and synthetic JPEG sequences |
| Chromium at 1200 px and 390 px | Offline simulator, both cadences, all four ramps, delay, custom counts, playback, CSV and source export |
| Cortex-A5-targeted ARM code in Unicorn | SMOD v2 menu format, lifecycle, and controller execution with simulated camera inputs |
| Sony A7 III (ILCE-7M3, firmware 4.04) | First hardware target. Requires a supported AlphaPrism capture and metering service |
| Other Sony models | Future targets pending device and capture validation |
| A7 III via libgphoto2 PC Remote | Experimental fixed-aperture adapter, exercised with a camera double |

Build the SMOD for offline evaluation. [Camera and editor workflow](docs/WORKFLOW.md)

## Build and test

From `mods/holy_grail`, use Python 3.11 or newer, Node.js 20 or newer, Make and a C compiler. On Windows, use WSL.

```sh
python3 -m venv .venv
. .venv/bin/activate
python -m pip install -r requirements.txt
make test
```

Open `build/Time-Lapse-Overdrive.html` directly. The camera, LCD screens, scene images, WebAssembly and source are in that file. **Controls → Source & license** downloads the code. **Simulation → Open separate exposure chart and CSV** runs a separate diagnostic sequence.

The default capture tool generates JPEGs and a diagnostic CSV in a fresh directory.

```sh
python tools/capture.py --out ./build/example-take --mode adaptive --frames 120 --max-shutter 4
```

For ARM tests, clone [prism-loader](https://github.com/AlphaPrism-dev/prism-loader) separately and check out `f94f1ae80071ed44ddba8186c97ad03eb6429185`. Point `PRISM_LOADER` to that checkout.

```sh
make arm
python -m pip install -r requirements-ui.txt
python -m playwright install --only-shell chromium
make ui
```

Linux may need browser system libraries via `python -m playwright install --with-deps --only-shell chromium`. Set `CHROMIUM` to an existing compatible executable when using an installed browser. A restricted local environment may prevent Unicorn or Chromium from launching. GitHub Actions runs the same test targets on Linux.

## Architecture and evidence

`src/grail.c` provides the continuous VIEW controller, exposure allocation and serialized capture state. The same source compiles into the native host library, WebAssembly simulator and an ARM SMOD v2 evaluation module. External hosts supply time, settings, captures and metering. The embedded controller uses fixed-size state and takes no camera or library dependencies. [Engineering notes and host contract](docs/ENGINEERING.md)

- The clean handoff verified all 160 file checksums. The original ARM module rebuilt with the supplied SHA-256 and passed its baseline tests.
- 28 native tests cover the capture lifecycle, ramp order, aperture limits, custom timing and counts, long runs, clouds, highlights, missing previews, delayed processing and restoration.
- 28,800 observations across 16 sequences agreed with the unmodified VIEW JavaScript. The maximum absolute difference across five controller values was `7.105427357601002e-14`.
- Four 900-frame and four 501-frame ARM simulations matched the native implementation. A dense histogram at full history also ran inside the state, stack and instruction budgets.
- The browser tested both viewport sizes and both shooting modes. ExifTool independently read 120 handoff JPEGs with manual exposure, fixed f/4 and six shutter speeds.

## Contribute

Run `make test arm ui` with the pinned SDK. For a change to ramp behavior, show the VIEW comparison and the intended difference. For a device claim, include the verified firmware identity, test environment and recovery path. Keep default tests hermetic. Keep generated builds, Sony firmware and personal captures out of the contribution. [AlphaPrism standards](https://github.com/AlphaPrism-dev/.github/tree/main/standards)

The next milestone is an AlphaPrism-supported A7 III capture adapter, followed by a short RAW bench sequence and a desktop import test.

## Credit to Timelapse+ VIEW

The Timelapse+ VIEW got me interested in time-lapse photography. I own one and have loved using it for years. Overdrive's automatic exposure ramping comes from a C port of the TLP Auto controller in the open-source VIEW firmware. I'm thrilled at the prospect of bringing this way of shooting directly to Sony cameras. [VIEW source](https://github.com/timelapseplus/VIEW/tree/v1.8.48)

Timelapse+ no longer sells the VIEW hardware. The team still makes STUDIO, a Lightroom plug-in for editing time-lapses and smoothing exposure changes. [VIEW hardware](https://timelapseplus.com/timelapse-plus-view-intervelometer) · [Timelapse+ STUDIO](https://timelapseplus.com/)

The VIEW-derived module and simulator are AGPL-3.0-only and retain the MIT notice from jpeg-lum. [License](LICENSE) · [Attribution and distribution](NOTICE.md)

## Related software

LRTimelapse is a standalone desktop app for post-processing time-lapse frames. I use it to process the RAW frames from my sequences. It can smooth exposure changes and reduce flicker before rendering. [LRTimelapse](https://lrtimelapse.com/) · [Standalone workflow](https://lrtimelapse.com/workflow/internal-workflow/)

Testing desktop import and Holy Grail Wizard activation with real Sony RAW files is part of the planned bench test. [Camera and editor workflow](docs/WORKFLOW.md)
