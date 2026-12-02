# zb_link

The message format and radio link between the main controller (ZotBinsCore2) and the camera module.

**This folder is copied into both repos. Keep the two copies identical.** If you change an existing message or the header, bump `ZB_LINK_VERSION` in `include/zb_link.h`: a board drops frames with a different version, and the two-board test catches a half-updated pair. A new message type doesn't need a bump (old firmware drops types it doesn't know).

- Real boards: ESP-NOW. Wi-Fi has to be running first; if nothing else started it, `zb_link_start()` starts it in station mode.
- QEMU (`CONFIG_ZB_LINK_SIM=y`): frames go out as `LINK> <hex>` lines on the console and come in with the `link <hex>` console command. The pytest tests act as the radio.
- Max frame is 250 bytes, the ESP-NOW v1.0 limit, so it works on every ESP-IDF version.
