# Scanner: HTTPS to the Funnel URL

Folder: `Electronics/Scanner` (branch `prototype`). Read `README.md` here first.

## Current state
- `components/server_client/server_client.cpp` builds an `esp_http_client_config_t` at two places (around lines 247 and 298: scan/preview and drawing download). No `crt_bundle_attach`, so an `https://` URL would fail certificate checks.
- `Kconfig.projbuild` "Factory Server" menu: `FACTORY_SERVER_URL` (default `http://192.168.8.155:8080`), `FACTORY_SERVER_TIMEOUT_MS` (5000).
- `sdkconfig`: HTTPS client and certificate bundle already enabled. Partitions: two 3 MB app slots. Builds use `-Og`. No PSRAM.

## Steps
1. **Attach the certificate bundle** at every `esp_http_client_config_t` in `server_client.cpp` (grep, don't trust the line numbers):
   ```cpp
   #include "esp_crt_bundle.h"
   config.crt_bundle_attach = esp_crt_bundle_attach;  // trust public CAs (Funnel uses Let's Encrypt)
   ```
   Add `mbedtls` to `REQUIRES` in `components/server_client/CMakeLists.txt`. Harmless for `http://` URLs, so the LAN fallback keeps working.
2. **Timeout:** raise the Kconfig default `FACTORY_SERVER_TIMEOUT_MS` to 15000 and set it in `sdkconfig` (TLS handshake + internet round trip). Check any UI code that assumes a 5 s reply (spinners, "server not reachable" messages).
3. **URL:** set `CONFIG_FACTORY_SERVER_URL="https://factory-server.tail8b0d7e.ts.net"` in `sdkconfig` (no trailing slash, no port). Leave the Kconfig default as the LAN URL.
4. **Heap check:** TLS needs about 40 KB of internal RAM per connection and there is no PSRAM. Log `esp_get_free_heap_size()` and `heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL)` before `esp_http_client_open`. If the handshake fails with an alloc error (`MBEDTLS_ERR_SSL_ALLOC_FAILED`, -0x7F00), enable `CONFIG_MBEDTLS_DYNAMIC_BUFFER=y` and retest.
5. **Build:** `idf.py build`, read the "Smallest app partition ... free" line, report it.
6. **Test** (needs the router.md test uplink and the server.md checks): flash (COM5), `idf.py monitor`, scan a real card. Expect a success status, the event on the dashboard, and the drawing shown. Log request time.

## Optional (only if steps 1-6 pass with time left)
Add `FACTORY_SERVER_FALLBACK_URL` (default empty). If a request to the main URL fails to connect (not on an HTTP error status), retry once with the fallback and keep using whichever worked until it fails. Set fallback to the LAN URL so the cable plan needs no reflash.

## Not in scope
Certificate pinning, NVS-stored URL, OTA.

## Done
Scan through Funnel works with the server on a different network; build size reported; files touched listed (not committed). Add a short entry to `Electronics/Scanner/NOTES.md` once confirmed working.
