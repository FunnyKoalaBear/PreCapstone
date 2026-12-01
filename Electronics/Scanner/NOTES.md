# Scanner — Build Notes

Running log of what's built, how it's wired, and why. Updated as each feature lands — newest entries at the top.

## Hardware / pin reference

| Signal              | GPIO           | Notes                          |
|---------------------|----------------|---------------------------------|
| Steel button         | GPIO_NUM_4     | Active-low, internal pull-up   |
| RFID (PN532) SCL     | GPIO_NUM_10    | I2C                             |
| RFID (PN532) SDA     | GPIO_NUM_11    | I2C                             |
| RFID (PN532) RESET   | GPIO_NUM_NC    | Not connected                   |
| RFID (PN532) IRQ     | GPIO_NUM_NC    | Not connected                   |
| Buzzer               | GPIO_NUM_5     | Active-high output              |
| TFT CS               | GPIO_NUM_6     | ST7796S, SPI2                   |
| TFT RESET            | GPIO_NUM_7     |                                  |
| TFT DC               | GPIO_NUM_8     |                                  |
| TFT SDI (MOSI)       | GPIO_NUM_9     | Shared with touch T_DIN         |
| TFT SCK              | GPIO_NUM_12    | Shared with touch T_CLK         |
| TFT SDO (MISO)       | GPIO_NUM_13    | Shared with touch T_DO          |
| TFT LED (backlight)  | tied to 3.3V   | Set `TFT_BACKLIGHT_PIN` if wired to a GPIO instead |
| Touch (XPT2046) CS   | GPIO_NUM_15    | Same SPI bus as TFT, own CS     |
| Touch (XPT2046) IRQ  | GPIO_NUM_16    | Reserved, not used yet (polled instead) |

Board flash: 16MB physical chip, `CONFIG_ESPTOOLPY_FLASHSIZE` = 16MB. Partition table is the custom `partitions.csv` (two 3 MB OTA slots, see Features).

## Features

### Order drawing on the scan screen (1-bit RLE from the server)
After the order text shows, `server_client::fetch_drawing` calls `GET /api/drawing-preview/?tag_uid=..&w=312&h=228` and decodes a 12-byte header + run-length 1-bit pixels (about 1-3 KB) into a static 9 KB `drawing_t`. `CANVAS::draw_bitmap_1bpp` draws it per band; shrinking for the normal view keeps any black pixel so thin lines survive. Same tag again sends `&have=<version>` and gets 304. Any failure (404, 422, timeout, old server) shows the "図面プレビューなし" placeholder; menuconfig "Download order drawings" turns it off. Server side and byte format: `Web_Application/docs/scanner-api.md` (branch `main`).
Confirmed on the scanner (2026-12-01): the order's drawing shows after a scan.

### Setter: pick an item, tap a card, link it, sheet prints (branch `prototype`)
Separate project `Electronics/Setter`. `setter_app` runs one task (10 KB stack) fed by a command queue: list (`GET /api/assignable-items/`, 8 per page) -> pick (row number or item code) -> wait 15 s for a card (`RFID::poll_uid`, short reads so cancel still works) -> `POST /api/assign/` -> result screen -> reload. Inputs only queue commands (`setter_pick`, `setter_next_page`, `setter_prev_page`, `setter_reload`, `setter_cancel`), so a UI callback never blocks on HTTP. Screens go through the `SETTER_UI` interface; `TEXT_UI` is the stand-in (serial + plain TFT text, Japanese shown as `?`). `keyboard` reads typed lines over the USB cable (UART0 driver + `uart_vfs_dev_use_driver`). `server_client` now reads reply bodies (open/write/fetch_headers/read, `perform()` can't return the body) and parses them with `espressif/cjson`; it sends `Cookie: django_language=en` so refusal reasons come back in English. Printing is server-side: Django queues a `PrintJob` with the link and `print_worker` sends it to CUPS (see `Web_Application/docs/printing.md`).
Confirmed end to end (2026-11-10): list loads, paging and cancel work, a used tag is refused with its reason, a free tag links (200) and the item's sheet prints. Board was on COM8.

### Button then card read (5 s window), double beep, scan shows on the website
A button press now wakes `rfid_task` with a FreeRTOS task notification (`xTaskNotifyGive` / `ulTaskNotifyTake`; the task handle is captured by `xTaskCreate` and handed to `button_task`). `RFID::read_uid(uid_out, uid_length_out)` polls the PN532 for up to 5 s (100 ms library timeout per try; timeout `0` would block forever) and returns the UID bytes and length. A found card gives two beeps and its UID is formatted as uppercase hex (e.g. `0D11696B`, `scan_msg_t.uid` is 24 chars for up to 10 bytes) and queued for `send_scan_task`. Only `rfid_task` queues scans now; `button_task` just notifies and beeps. Both tasks get their objects through small arg structs. A FreeRTOS task must never `return`, so the "no card" branch just logs and loops back to sleep.
Confirmed end to end: a card on the reader plus a button press records an event in Django and the order page updates (`recorded`, STARTED at the first route step).
- Scanner now posts to Django (`:8080/api/scan/`, `X-API-Key` header, body `tag_uid`); `404 unassigned_tag` until the UID is assigned on the dashboard Tags page.

### OTA-ready partition table + scanner on the mini PC
`partitions.csv` replaces the single 1 MB app slot (WiFi + HTTP had filled it to 93%): `nvs`, `otadata`, `phy_init`, `ota_0` (3 MB), `ota_1` (3 MB), leaving about 10 MB of flash free. Only the slots exist so far; the OTA download/switch code is not written. The first flash after a layout change must be over USB. The factory server is now the mini PC at `http://192.168.8.155:8000` (**Factory Server** in menuconfig; reserve that address in the Mango's DHCP settings). Confirmed: boot log lists the five partitions, one beep per press, and each POST returns 200 and shows up on the server.
- Windows gives the board different COM numbers per USB connector (native USB vs CH343 UART socket); pass `-p` explicitly. Setter and Scanner are separate projects, so check `Project name` in the boot log before testing.
- A lost `sdkconfig` value (empty WiFi SSID) blocks WiFi and makes no beep if `rfid.init()` is stuck. A loose PN532 I2C wire blocks `buzzer.init()` and the button task because `rfid.init()` retries forever.

### Button to queue to network task
`button_task` beeps while the steel button is held and queues a `scan_msg_t` on a FreeRTOS queue when it is pressed (`xQueueSend`, no wait). `send_scan_task` blocks on the queue and does the HTTP POST, so a slow request no longer keeps the buzzer on. The network task has an 8 KB stack; `uxTaskGetStackHighWaterMark` showed about 6 KB free in testing. Confirmed: one beep per press and the POST returns 200.

### Server client (HTTP POST to the factory server)
`components/server_client` — `send_scan(uid)` POSTs `{"uid": "..."}` to the FastAPI factory server with `esp_http_client`, over the WiFi link. Server URL, path and timeout are set under **Factory Server** in menuconfig (was the laptop at `192.168.8.200`; now the mini PC, see above). Confirmed end to end: a POST on startup and on a button press arrives as a new row in Postgres. Still sends placeholder text, not real RFID UIDs, and the call now runs in its own network task (see above).

### WiFi (station mode)
`components/wifi` — joins a 2.4 GHz network, reconnects on its own, and exposes `connected()` / `wait_connected()` for the HTTP code to come. SSID and password are set under **Scanner WiFi** in `idf.py menuconfig` and live in the gitignored `sdkconfig`, not in source. Confirmed working: the board shows up in the GL.iNet Mango router's DHCP leases. Not sending any data yet.

### TFT display + touch scrollable list (ST7796S SPI, XPT2046 touch)
`components/display` — drives a 4" 480x320 ST7796S over SPI2 (`espressif/esp_lcd_st7796`) with a hand-rolled 8x8 bitmap font (no LVGL yet). No framebuffer fits in RAM (no PSRAM on this board), so every draw streams straight over SPI in 16-row bands. `run_scrollable_list()` reads an XPT2046 touch controller on the same SPI bus (`espressif/esp_lcd_touch` + `atanisoft/esp_lcd_touch_xpt2046`, own CS pin, 1MHz) and lets a finger-drag scroll a vertical list, tracked from the drag's start point rather than frame deltas to avoid drift.
- SPI clock: confirmed working on this board/breadboard at 40MHz (bumped up from an initial conservative 20MHz) — noticeably smoother scrolling, no visible tearing.
- Scrolling redraws the whole screen every tick (no framebuffer to diff against), which caps it well short of phone-smooth. A real fix would use the ST7796S's hardware vertical-scroll registers instead of full redraws, but that interacts awkwardly with the `SWAP_XY` orientation flag and hasn't been attempted.
- Touch `mirror_x`/`mirror_y` are both off — flip in `DISPLAY::init_touch()` if a drag ever moves the wrong way.

### Buzzer
`components/buzzer` — active-high GPIO output (`on()`/`off()`), driven from `button_task` so it beeps while the steel button is held. No dedicated task; it's just reactive output tied to the button's own poll loop.

### Centralized pin config
`components/configuration/include/configuration.hpp` holds all GPIO pin assignments as `constexpr` in a `config` namespace, so `button` and `rfid` components don't hardcode pins.

### RFID scanning (PN532, I2C)
`components/rfid` — initializes a PN532 reader over I2C, polls for ISO14443A cards, and reads NTAG213/215/216 pages once a card is found. Runs as its own FreeRTOS task (`rfid_task` in `main/main.cpp`), polling every 100ms.

### Steel button input
`components/button` — active-low digital input on a debounce-free poll loop. Runs as its own FreeRTOS task (`button_task`), polling every 50ms.

### Dual functionality (button + RFID concurrently)
Both button and RFID run as separate FreeRTOS tasks so scanning and button presses are handled independently rather than blocking each other in a single loop.

## Planned / not started

- Real UI content (the scrollable list currently shows 20 placeholder items — swap in real content, e.g. scan history)

## How this file gets updated

Add a new entry under **Features** (or **Planned**) each time a feature is completed, with a short "what it does" + any non-obvious wiring/config decision. Keep entries terse — this is a build log, not a spec.
