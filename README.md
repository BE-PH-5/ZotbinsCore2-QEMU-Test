# ZotBinsCore2 (my QEMU testing fork)

[![qemu-tests](https://github.com/BE-PH-5/ZotbinsCore2-QEMU-Test/actions/workflows/qemu-tests.yml/badge.svg?branch=qemu-sim)](https://github.com/BE-PH-5/ZotbinsCore2-QEMU-Test/actions/workflows/qemu-tests.yml)

This is my fork of [zotbins/ZotbinsCore2](https://github.com/zotbins/ZotbinsCore2), the firmware for the main ESP32 in the ZotBins smart bin. On the `qemu-sim` branch I run the firmware's real bin logic on an emulated ESP32 (QEMU) with fake break-beam, ultrasonic and INA219 power sensors and a fake radio link to the camera module, and GitHub tests it on every push.

How it works, how to run it, and what it doesn't cover: [docs/qemu-sim.md](docs/qemu-sim.md)

Chad's original docs: [architecture](docs/architecture.md), [components](docs/components.md), [adding a stage](docs/adding_a_stage.md)
