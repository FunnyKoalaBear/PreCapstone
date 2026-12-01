# Setter: HTTPS to the Funnel URL

Folder: `Electronics/Setter` (branch `prototype`). Read `README.md` here first. Same change as the Scanner, different folder; don't touch `Electronics/Scanner`.

## Current state
- `components/server_client/server_client.cpp` builds `esp_http_client_config_t` (around line 252; grep for all of them). Calls: item list (`/api/assignable-items/`), assign (`/api/assign/`), drawing pixels streamed band by band (`/api/items/%d/drawing-pixels/`).
- `FACTORY_SERVER_URL` default `http://192.168.8.155:8080`, `FACTORY_SERVER_TIMEOUT_MS` 5000.
- `sdkconfig`: HTTPS client and certificate bundle already enabled. Two 3 MB app slots, `-Og`, no PSRAM.

## Steps
1. **Attach the certificate bundle** at every `esp_http_client_config_t`:
   ```cpp
   #include "esp_crt_bundle.h"
   config.crt_bundle_attach = esp_crt_bundle_attach;  // trust public CAs (Funnel uses Let's Encrypt)
   ```
   Add `mbedtls` to `REQUIRES` in `components/server_client/CMakeLists.txt`.
2. **Timeout:** Kconfig default and `sdkconfig` `FACTORY_SERVER_TIMEOUT_MS` -> 15000. The assign call only queues a print job server-side, so its reply stays fast; check the UI doesn't show "failed" before the reply arrives.
3. **URL:** `CONFIG_FACTORY_SERVER_URL="https://factory-server.tail8b0d7e.ts.net"` in `sdkconfig`. Kconfig default stays the LAN URL.
4. **Heap:** the drawing stream holds a pixel band buffer while the TLS session is open; that's the tightest moment. Log free heap and largest internal block right before `esp_http_client_open` for the drawing call. On `MBEDTLS_ERR_SSL_ALLOC_FAILED` (-0x7F00): enable `CONFIG_MBEDTLS_DYNAMIC_BUFFER=y`, or shrink the band buffer.
5. **Build:** `idf.py build`, report the "Smallest app partition ... free" line.
6. **Test:** flash, `idf.py monitor`. Item list loads, a drawing renders fully, an assignment succeeds and its sheet prints upstairs. Log each request's time.

## Optional
Same `FACTORY_SERVER_FALLBACK_URL` as in scanner.md, if the Scanner agent builds it; copy the same design so both behave alike.

## Done
List, drawing and assign all work through Funnel; build size reported; files touched listed (not committed).
