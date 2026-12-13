# Shooting and LRTimelapse checks

## Off-camera first

Run the synthetic host from README.md or use a disposable copy of the handoff's Editor-Test folder. Its 120 JPEGs are simulated gradients with manual exposure EXIF. Import the image sequence and check shot order, aperture, shutter steps and ISO. Use Keyframes Wizard and verify that Holy Grail Wizard is enabled. Continue with your normal Lightroom edits, Auto Transition, Visual Previews and Visual Deflicker. Record the LRTimelapse version and result. Real Sony RAW development requires a separate sequence.

See [LRTimelapse visual workflow](https://lrtimelapse.com/workflow/visual-workflow/). Real RAW originals and their EXIF are the editing input. No proprietary sidecar or CSV import is required.

## Coordinated in-camera bench

1. Confirm ILCE-7M3 firmware 4.04 from the camera menu. Obtain maintainer confirmation for the capture service, test build, deployment and removal procedure. Schedule the device test with the camera owner.
2. Use a spare formatted card, charged battery, tripod and controllable light. Record baseline shutter, ISO, aperture, mode and destination. Capture one stock ARW to confirm the card and original EXIF.
3. Start a three-frame M-mode test with a 10 s base interval and fixed f/4. Time trigger and completion, verify the ARWs on card, and match their EXIF to the requested shutter and ISO. Cancel once waiting between shots and once during a capture. Confirm orderly completion or abort and restoration before restarting.
4. Repeat with 30–60 frames through fading and rising light. Test fixed and adaptive cadence, protect highlights, and compare with the original VIEW on a similar light curve. Import the unchanged ARWs into a new LRTimelapse sequence and verify that the Holy Grail Wizard activates with real manual exposure steps.

## Optional tethered A7 III experiment

This is an independent PC Remote host using libgphoto2. It does not require AlphaPrism or a modified body. No physical camera has been tested. The libgphoto2 2.5.34 capability list reports image capture and configuration for Sony Alpha-A7 III (PC Control). Setting names and real-world timing must be confirmed on the specific camera. The script exits if it cannot read manual mode, shutter, ISO and aperture.

1. Use an empty card for a short test. Set manual exposure, fixed aperture, manual focus, fixed white balance, a numerical ISO and single-shot drive. Select RAW & JPEG, PC Remote, PC+Camera for still image destination, and JPEG Only for transfer. Confirm with a test shot that ARWs remain on the card. See Sony's [destination](https://helpguide.sony.net/ilc/1720/v1/en/contents/TP0001661953.html) and [JPEG transfer](https://helpguide.sony.net/ilc/1720/v1/en/contents/TP0001661944.html) guidance.
2. Pick an opening shutter that fits comfortably within the interval. Select an ISO below the chosen ceiling. Close other tethering software. Connect exactly one A7 III. Run these commands only when you intend to take three real pictures.

```sh
python3 -m pip install -r requirements-camera.txt
make host
python3 tools/capture.py --usb --card-raw --out /tmp/grail-usb-bench --base 10 --reserve 2 --limit 3
```

3. Inspect the three card ARWs, three local JPEGs, EXIF, spacing and restoration. No camera file deletion is requested. The program attempts to restore shutter and ISO even on Ctrl+C. A disconnect can prevent restoration. Check the body manually. If it falls behind, stop, lengthen the base interval and increase the reserve.
4. Only after successful short checks, extend the run and try a rising or falling brightness source. The controller follows the measured signal automatically. For adaptive cadence choose a night interval at least as long as the base. For example, use `--mode adaptive --base 8 --night 20 --reserve 2 --frames 900`. Copy the original ARWs from the card into a fresh desktop sequence directory. Preserve image names and all EXIF. Keep host JPEGs and CSV separate.
