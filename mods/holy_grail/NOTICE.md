# Sources and licensing

Time Lapse Overdrive v1.0.0-preview.4, 2 January 2027. Independent contribution. The VIEW-derived controller and its hosts are distributed under the GNU Affero General Public License version 3 only. Preserve the notices and provide corresponding source to recipients of builds. The standalone HTML includes that source and the notices. [AGPL-3.0 license](LICENSE)

The 2 January 2027 changes port the revised simulator's aperture and balanced allocation modes, adapted from Timelapse+ VIEW v1.8.48 [camera.setEv](https://github.com/timelapseplus/VIEW/blob/v1.8.48/camera/camera.js). They also add custom frame counts and start delays to the controller and update the menu, simulator and tests.

The offline camera UI comes from the [Sony α7 III simulator](https://time-lapse-overdrive-a7iii.jebagu.chatgpt.site/#revised), published 16 December 2026. Its Original, Current and Revised screens share the controller built here. The offline adaptation embeds the camera and its screens, uses the controller clock for delayed starts and accepts initial settings from AlphaPrism Simulator.

The rear camera artwork in `web/camera/flows/assets/a7iii.png` and the screenshots adapt [Sony Alpha7 III 20 apr 2018d](https://commons.wikimedia.org/wiki/File:Sony_Alpha7_III_20_apr_2018d.jpg) by 昼落ち, licensed under [CC BY-SA 4.0](https://creativecommons.org/licenses/by-sa/4.0/). The simulator reconstructed perspective, controls and lighting, cleared the LCD and removed the background. The adapted artwork retains CC BY-SA 4.0.

The reference files under reference/intervalometer are unchanged copies of [Timelapse+ VIEW v1.8.48](https://github.com/timelapseplus/VIEW/tree/v1.8.48/intervalometer) by Timelapse+ and contributors, commit 0e22252d09d656295d6381aae490e6a656525af2. The offline parity test pins the SHA-256 of each file. The original project's AGPL license accompanies them. Modified work dated 13 December 2026 includes a C translation of the TLP Auto controller in src/grail.c based on exposure.js, time-value.js and interpolate.js, the automatic cadence formula in intervalometer.js, and a locked-aperture exposure allocator informed by camera/camera.js. See docs/ENGINEERING.md for changes.

src/meter.h and the histogram conversion in src/grail.c adapt the calibration and metering logic from [jpeg-lum 0.2.1](https://github.com/timelapseplus/VIEW/tree/v1.8.48/node_modules/jpeg-lum), with a small-preview guard and host-provided RGB counts. Original license follows.

## MIT license for jpeg-lum

Modifications for jpeg-lum Copyright (c) 2016 Elijah Parker

Pixelr codebase Copyright (c) 2013 Bill Yeh

Permission is hereby granted, free of charge, to any person obtaining a copy
of this software and associated documentation files (the "Software"), to deal
in the Software without restriction, including without limitation the rights
to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
copies of the Software, and to permit persons to whom the Software is
furnished to do so, subject to the following conditions:

The above copyright notice and this permission notice shall be included in
all copies or substantial portions of the Software.

THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
THE SOFTWARE.

## Separate build tools

AlphaPrism's MIT-licensed prism-loader supplies the linker script and packaging tool from a separate checkout. The rest of the mod repository retains its existing license. This draft proposes a self-contained AGPL directory and a separate offline release artifact. Before distributing a combined in-camera package, confirm the loader and module licensing boundary with maintainers, preserve the MIT notices, and provide corresponding source under the applicable terms. The FSF distinguishes aggregate distribution from combining parts into one program. [GNU licensing FAQ](https://www.gnu.org/licenses/gpl-faq.html#MereAggregation)
