# Scanner API (contract for the ESP32 firmware)

Checked against `tracking/api.py`. Anything not in the code is marked "unknown".

## Endpoint

- `POST http://<server>:8000/api/scan/`
- Only POST. Any other method gets `405`.
- No login, no CSRF token. Plain HTTP (HTTPS: unknown, not set up).
- Header `X-API-Key: <key>` is required. Header `Content-Type: application/json`.

## The API key

- One key per scanner device. A key is made when the device is created.
- Django admin -> Tracking -> Scanner devices -> Add. Fill name (and location), save.
- Open the device again: the **API key** is shown read-only. Copy it from there.
- Untick **active** to block a device. Its key then gets `401`.

## Request body

JSON object.

| Field | Type | Required | Notes |
|---|---|---|---|
| `tag_uid` | string | yes | Tag UID. Server trims spaces and upper-cases it. Empty string is rejected. |
| `process` | integer | only with `event_type` | Process id in the database. |
| `event_type` | string | only with `process` | `ARRIVED`, `STARTED`, `FINISHED`, `SENT_OUT` or `RETURNED`. |

Send `process` and `event_type` together, or neither. Only one of them gives `400`.

**Recommended for the firmware: send only the tag.** The server finds the box's next step itself.

```json
{"tag_uid": "04A1B2C3"}
```

Explicit form (the server checks the process kind fits the event type: ARRIVED needs a Material process, STARTED/FINISHED Machining, SENT_OUT/RETURNED Outsourced):

```json
{"tag_uid": "04A1B2C3", "process": 3, "event_type": "STARTED"}
```

Other fields are ignored.

## Responses

Fields to use for logic: HTTP status, `ok`, `state`, `error`. Do not parse `status` or `detail`: they are display text and depend on language (see below).

### 200 `recorded` - an event was saved

```json
{"ok": true, "state": "recorded", "event_id": 12, "tag_uid": "04A1B2C3",
 "item": "2610-001-01", "status": "In progress", "event_type": "STARTED",
 "process_id": 3, "process_name": "Cutting"}
```

`event_type`, `process_id` and `process_name` tell what was just saved. `status` is the item status after the event. The reply does not say what comes next.

Box out at a vendor: there is no special reply. Scanning it again records `RETURNED` (state `recorded`, `event_type` `RETURNED`). The `status` before that scan was "At vendor".

### 200 `finished` - route already complete, nothing saved

```json
{"ok": true, "state": "finished", "tag_uid": "04A1B2C3",
 "item": "2610-001-01", "status": "Complete"}
```

### 200 `duplicate` - same tag scanned again too soon, nothing saved

Same keys as `finished`, with `"state": "duplicate"`. Happens in tag-only mode when this tag already has an event in the last `SCAN_REPEAT_SECONDS` seconds (default 5, 0 = off). The explicit form has no such guard.

### 200 `cancelled` / `shipped` - the tag's item is closed, nothing saved

Same keys as `finished`, with `"state": "cancelled"` or `"shipped"` (both scan modes, and `GET /api/scan-preview/`). Cancelling or shipping an item frees its tags, so a normal scan of such a tag is `404 unassigned_tag`; these states only appear for old links not yet freed. Show "Item cancelled" / "Item shipped"; do not retry.

### 404 - tag not assigned, nothing saved

```json
{"ok": false, "error": "unassigned_tag"}
```

The tag has no open assignment to an item. The device `last_seen` is still updated.

### 401 - bad key

```json
{"ok": false, "error": "bad_key"}
```

Key missing, wrong, or device inactive. Nothing is read or saved.

### 400 - bad request, nothing saved

```json
{"ok": false, "error": "invalid", "detail": "KeyError: 'tag_uid'"}
```

Causes: body not JSON, body not an object, `tag_uid` missing or empty, only one of `process`/`event_type`, unknown process id, unknown `event_type`, process kind does not fit the event type. `detail` is free text.

### 405

Not a POST. Empty body, header `Allow: POST`.

### Other (5xx, no connection)

Format unknown. Treat as a failure.

## What the server saves and updates

- One `Event` row: device, tag UID, process, event type, time. Events are never edited or deleted.
- `last_seen` of the device is set to the server time on `recorded`, `finished`, `duplicate` and `404`. It is not set on `400` or `401`.

## Time

- The firmware cannot send a time. Any time field in the body is ignored.
- The server uses its own clock when the request arrives. It stores UTC and shows JST.
- So the Pi clock must be right (see `setup.md`).

## Language of `status` and `detail`

Without a language cookie the server answers in Japanese (for example `status` = `作業中`). To get English, send the header `Cookie: django_language=en`. Logic must not depend on either.

## Examples

Replace `YOUR_KEY` and `PI_ADDRESS`.

PowerShell (write the body to a file, PowerShell mangles quotes in `-d`):

```powershell
'{"tag_uid": "04A1B2C3"}' | Set-Content -Encoding ascii body.json
curl.exe -i -X POST http://PI_ADDRESS:8000/api/scan/ -H "X-API-Key: YOUR_KEY" -H "Content-Type: application/json" --data-binary "@body.json"
```

Linux:

```bash
curl -i -X POST http://PI_ADDRESS:8000/api/scan/ \
  -H "X-API-Key: YOUR_KEY" -H "Content-Type: application/json" \
  -d '{"tag_uid": "04A1B2C3"}'
```

## What the ESP32 should do

| Reply | Meaning | Show | Retry? |
|---|---|---|---|
| 200 `recorded` | Saved | OK, with `process_name` + `event_type` | No |
| 200 `finished` | Route already done | "Already finished" | No |
| 200 `duplicate` | Scanned twice | Ignore or "Already scanned" | No |
| 200 `cancelled` / `shipped` | The item is closed | "Item cancelled" / "Item shipped" | No |
| 404 `unassigned_tag` | Tag not linked to an item | "Tag not assigned" | No. Fix in the web app (Tags page) |
| 401 `bad_key` | Key wrong or device off | "Device key error" | No. Check key and active flag |
| 400 `invalid` | Firmware bug or bad data | "Request error" | No |
| 405 | Wrong method | "Request error" | No |
| 5xx, timeout, no network | Server or network down | "Server error" | Yes, after a pause. A retry of a tag-only scan inside 5 s is ignored as `duplicate`; later it may save a second step |

# Scan preview API (ask before recording)

Checked against `tracking/api.py` (`scan_preview`). Same `X-API-Key` header and `401 bad_key` as the scan API. **Saves nothing.**

The scanner shows the operator which order and step a scan would record, waits for YES, and only then posts `/api/scan/` (tag-only). NO sends nothing.

## `GET /api/scan-preview/?tag_uid=04A1B2C3`

The UID is trimmed and upper-cased like the scan API. Only GET; anything else gets `405`.

### 200 `next` - a tag-only scan would record this step

```json
{"ok": true, "state": "next", "tag_uid": "04A1B2C3", "item": "2611-001-01",
 "part": "Gear", "part_number": "", "drawing_number": "DW-1", "revision": "B", "material": "S45C",
 "quantity": 10, "customer": "Mithun", "order_number": "HD-B0031",
 "ordered": "2026-11-02", "due": "2026-12-01", "status": "In progress",
 "step": 2, "steps": 5, "event_type": "STARTED", "process_id": 3, "process_name": "Cutting"}
```

- `step` of `steps`: position of that step in the box's route (1-based). Machining and outsourced steps come up twice at the same `step` (`STARTED` then `FINISHED`, `SENT_OUT` then `RETURNED`).
- `event_type`, `process_id`, `process_name`: what the scan would save. Strings may be empty; `part` and `customer` may be Japanese.
- `ordered` is the date the order was registered (JST), `due` the order's due date.

### 200 `finished` - route complete, a scan would save nothing

Same item fields, `"state": "finished"`, `step` = `steps`, and no `event_type`, `process_id` or `process_name`.

### 404, 401, 400

`404 {"ok": false, "error": "unassigned_tag"}` (tag not linked), `401 bad_key`, `400 invalid` (`tag_uid` missing or empty). `last_seen` is updated on 200 and 404.

### Notes

- Another scanner may record between the preview and the scan. The scan reply is what counts: show its `state`.
- A YES within `SCAN_REPEAT_SECONDS` of the tag's last event gets `duplicate` (nothing saved).

## `GET /api/drawing-preview/?tag_uid=04A1B2C3&w=312&h=228&have=1a2b3c4d`

Checked against `tracking/api.py` (`drawing_preview`) and `orders/drawing_screen.py` (`drawing_bitmap`). The drawing of the item the tag is on, as a small black-and-white picture for the scanner's drawing pane. Same key and `401 bad_key`. Saves nothing. The scanner asks for it right after the preview, so the order text is already on screen while it downloads.

- `w`, `h`: the pane size, 1-800 each (default 312 x 228). The drawing is scaled to fit inside (aspect kept, not padded), so the picture may be smaller than `w` x `h`.
- `have` (optional): the `version` of the picture the scanner already holds, 8 hex digits. If it still matches, the reply is `304` with no body.
- PDF first page or PNG/JPG, rendered like the setter's `drawing-pixels`; any grey darker than 192 becomes black.

Body (`application/octet-stream`, `Content-Length` set), little-endian:

| Bytes | Field |
|---|---|
| 0-1 | `DW` |
| 2 | format, `1` |
| 3 | encoding: `0` raw, `1` run-length |
| 4-5 | width (u16) |
| 6-7 | height (u16) |
| 8-11 | version (u32), changes when the file, size or format changes |
| 12- | pixels, 1 = black |

- **Run-length (usual, about 1-3 KB):** each row is a list of run lengths, alternating white, black, white... It always starts with white (0 if the row starts black). A byte of 255 means "add 255 and read the next byte", so 300 is `255 45` and 255 is `255 0`. A row ends when its runs add up to the width.
- **Raw (only when run-length would be bigger, e.g. a noisy scan):** rows of `ceil(width / 8)` bytes, leftmost pixel in the highest bit. At most 8.9 KB for 312 x 228.

| Reply | Meaning | Scanner shows |
|---|---|---|
| 200 | The picture | The drawing |
| 304 | `have` is still current | The drawing it already has |
| 404 `unassigned_tag` / `no_drawing` | Tag not linked, or the item has no drawing file | Placeholder |
| 422 `unreadable` | File broken or `pypdfium2` missing | Placeholder |
| 400 `invalid`, 401 `bad_key` | Bad request or key | Placeholder |

`last_seen` is updated on everything after the key and parameter checks. A rendered picture is cached for a day per version, so a PDF is rendered once, not on every scan.

# Tag setter API (link a tag to an item)

Checked against `tracking/api.py` (`assignable_items_list`, `assign`, `item_drawing_pixels`). Same `X-API-Key` header and same `401 bad_key` as the scan API. A setter is an ordinary scanner device (Tags -> Devices); any active key works on all of these endpoints.

Flow: the setter lists the items that still need a tag, the operator picks one, taps a card, and the setter posts the UID with the item id. The server checks everything again (the list may be out of date).

## 1. `GET /api/assignable-items/?offset=0&limit=20`

Items that still have a free box slot, oldest job number first (the same list as the Tags page form). Paged so the ESP32 never parses a big reply: `limit` 1-50 (default 20), `offset` >= 0 (default 0). Anything else gives `400 invalid`.

```json
{"ok": true, "total": 80, "offset": 0,
 "items": [{"id": 914, "item": "2611-001-01", "part": "Mit", "customer": "Mithun",
            "due": "2026-12-01", "linked": 0, "boxes": 1, "quantity": 10,
            "order_number": "HD-B0031", "ordered": "2026-11-02", "steps": 5}]}
```

- `quantity`, `order_number` (customer order number, may be empty), `ordered` (date the order was registered, JST) and `steps` (route steps) are for the setter's details screen.

- `id` is what you send back in step 2. `item` (job number + "-NN") is what you show.
- `linked` of `boxes` are already tagged. Show "box `linked+1` of `boxes`" only when `boxes` > 1.
- Next page: `offset` + number of items received, while that is below `total`.

## 2. `POST /api/assign/`

```json
{"tag_uid": "04A1B2C3", "item": 914}
```

`item` must be a JSON integer. The UID is trimmed and upper-cased like the scan API.

Optional `"replace": true` (exactly `true`): if the tag is linked to another item, that link is ended first and the tag is linked to this item instead, in one transaction (the reply then has `"released": "<old item code>"`). The setter sends it only after the operator confirmed. If the new link is refused anyway (item full, tag inactive), the old link stays.

| Reply | Meaning | Show | Retry? |
|---|---|---|---|
| 200 `{"ok": true, "state": "assigned", "tag_uid": "04A1B2C3", "item": "2611-001-01", "linked": 1, "boxes": 1, "print": "queued"}` | Linked from now on; the item's sheet is queued for printing (see `docs/printing.md`) | OK; if `linked` < `boxes`, offer the next box | No |
| 409 `refused` | Tag already in use, tag inactive, all boxes of the item already linked, or the item is closed. `reason` says which: `tag_in_use` (+ `current_item`, the item code it is on), `tag_inactive`, `item_full` or `item_closed` (the item is complete, shipped or cancelled). `detail` is display text, do not parse it | `detail`, then reload the list. On `tag_in_use`: ask whether to move the tag, and if yes send again with `"replace": true` | Only with `replace` after confirming |
| 400 `invalid` | Bad JSON, missing or empty `tag_uid`, `item` not an integer or unknown | "Request error" | No |
| 401 `bad_key` | Key wrong or device off | "Device key error" | No |
| 5xx, timeout | Server or network down | "Server error" | Yes. A retry after a success gives `409` (tag in use): check `detail` or the Tags page |

`last_seen` is updated on 200 and 409 (and on step 1), not on 400 or 401. Fixing a wrong link (release, replace a lost tag) stays on the Tags page.

## 3. `GET /api/items/<id>/drawing-pixels/?w=480&h=288`

The item's drawing as raw pixels for the setter's screen (`orders/drawing_screen.py`). `<id>` is the `id` from step 1. Same key and `401 bad_key`.

- `w`, `h`: picture size in pixels, 1-800 each (default 480 x 320). Anything else gives `400 invalid`.
- PDF: the first page is rendered (needs `pypdfium2`). PNG/JPG: EXIF rotation applied, transparency becomes white.
- The drawing is scaled to fit inside `w` x `h` (aspect ratio kept, small images are enlarged) and centred on white.
- Body: exactly `w * h * 2` bytes, `Content-Type: application/octet-stream`, `Content-Length` set. Pixels row by row from the top left, each pixel RGB565 with the **high byte first** (`RRRRRGGG GGGBBBBB`), the order the ST7796 panel wants. The ESP32 copies the bytes straight into its DMA buffer, so it needs no image decoder and no full-screen buffer.

| Reply | Meaning | Show |
|---|---|---|
| 200 | The pixels | The picture |
| 404 `no_drawing` | The item has no drawing file | "No drawing" |
| 404 `no_item` | No item with that id | "No drawing" |
| 422 `unreadable` | File broken, not an image/PDF, or `pypdfium2` missing; `detail` says which (free text) | "Server could not read the drawing" |
| 400 `invalid` | Bad `w`/`h` | "Request error" |
| 401 `bad_key` | Key wrong or device off | "Device key error" |

`last_seen` is updated on 200, 404 and 422. Rendering happens on every request (a PDF takes well under a second).

## 4. `GET /api/items/<id>/drawing-bitmap/?w=166&h=236&have=1a2b3c4d`

The same small black-and-white bitmap as the scanner's `drawing-preview` (format and replies there), but found by item id, because the setter shows items that have no tag yet. Default size 166 x 236, the setter's details pane. Extra reply: `404 no_item`. Checked against `tracking/api.py` (`item_drawing_bitmap`).

Linux example:

```bash
curl -s "http://PI_ADDRESS:8080/api/assignable-items/?limit=5" -H "X-API-Key: YOUR_KEY"
curl -i -X POST http://PI_ADDRESS:8080/api/assign/ -H "X-API-Key: YOUR_KEY" \
  -H "Content-Type: application/json" -d '{"tag_uid": "04A1B2C3", "item": 914}'
# saves 480 x 288 x 2 = 276480 bytes
curl -s -o drawing.rgb565 "http://PI_ADDRESS:8080/api/items/914/drawing-pixels/?w=480&h=288" -H "X-API-Key: YOUR_KEY"
```
