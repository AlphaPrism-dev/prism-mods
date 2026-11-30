# ILCE-6400 retail FW 2.00 (`8.2.5.7`) packages

This directory holds the packages built for the **public updater** build of
`ILCE-6400` firmware `2.00` (`Update_ILCE6400V200.exe`, Sony CE Linux `8.2.5.7`). Sony shows this
build as firmware 2.00, like the captured `8.2.6.0` build that `mods/open_gate/` targets, but its
`av-cam.bin` and `libmpr.so` differ, so every hard-coded address moved. On this build the
`ilce_6400` packages fail closed with `err=oril_hdr` and write nothing.

| File | Menu name | Size (B) | SHA-256 |
| :--- | :--- | ---: | :--- |
| `OpenGate32.mod` | `Open Gate 3:2` | `9,780` | `dd06fa2671da5d7b1c4693f9d18e4b12a659aeee40b514f54a26f33b46af2de4` |
| `OpenGateSensor.mod` | `Open Gate Sensor` | `6,672` | `ae4d498b4f628db50e9a1478136d8a1d97393ca4a2f25f8928391509fbd57ee6` |
| `SLog3Ext.mod` | `S-Log3 Ext` | `1,456` | `dcb3656d7b3ad3774c94ccdc357ceb10a8ccce050765cf47f0844c775f9d2900` |

Inputs: `av-cam.bin` `90d515cfec8b936f1ba9a69dcac462816b880297752a652474d67c4bba39125e`,
`libmpr.so` `40a86215a4a03d30be0f12a492739898c509a5eb221586e774478c545b09bb12`.

Rebuild:

```bash
bash mods/open_gate/build_wsl.sh artifacts/tests/og32-8257 --target ilce_6400_8257
bash mods/slog3_ext/build_wsl.sh artifacts/tests/slog3-ext
```

Open Gate verification, method and limits: [external receipt](../../docs/evidence/external-open-gate-retail-200/README.md).
`OpenGate32.mod` is verified in Unicorn on the retail images and in QEMU; `OpenGateSensor.mod`
only by the synthetic Unicorn checks. No physical camera was used, and a camera
must be checked for this exact build before any RAM-only trial.

`SLog3Ext.mod` (S-Log3 Ext): verification, method and limits in its [external receipt](../../docs/evidence/external-slog3-ext-retail-200/README.md).
Emulator and Unicorn only; not tested on a camera.
