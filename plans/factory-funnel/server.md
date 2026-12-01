# Server: Funnel ready for the ESP32s

Machine: HP mini PC, Ubuntu, host `factory-server`, user `precap`. Reach it with `ssh precap@factory-server` (Tailscale). Its repo pulls `main`. Docs: `Factory_Server/server_setup/TAILSCALE.md`, `SERVER_SETUP.md`. Read `README.md` here first.

Expected: no code changes. Funnel already sends every path through Caddy 127.0.0.1:8081 to Django, and `setup-funnel.sh` added the `.ts.net` name to `ALLOWED_HOSTS`.

## Checks
1. `tailscale status` and `tailscale funnel status`: online, Funnel on for `https://factory-server.tail8b0d7e.ts.net`.
2. From a machine NOT on the tailnet (Tailscale off, or phone on mobile data): the dashboard opens over the Funnel URL.
3. **API through Funnel:** from outside the tailnet, POST a test scan to `/api/scan/` with the `X-API-Key` of a test `ScannerDevice` and the same JSON body the firmware sends (read it from `Electronics/Scanner/components/server_client/server_client.cpp`). Expect the same status as over the LAN, and the event on the dashboard. Repeat with a GET to `/api/assignable-items/`. Watch for 403 (CSRF) or 400 (`ALLOWED_HOSTS`): the API views must be CSRF-exempt, since the Funnel entrance marks requests as HTTPS. Don't print the key in logs or chat; remove test events afterwards if possible.
4. **Public exposure:** the API is now on the internet. Confirm `DEBUG` is off on the server (check only that value, don't print other `.env` lines), and that inactive `ScannerDevice` keys get 401.
5. **Survives the move:**
   - WiFi: add the office WiFi with `nmcli` once the developer gives SSID/password on site (`connection.autoconnect yes`).
   - `systemctl is-enabled tailscaled caddy print-worker` plus the gunicorn/Django service: all enabled.
   - GRUB boots Ubuntu by default (dual boot), and suspend is off (`sudo systemctl mask sleep.target suspend.target hibernate.target hybrid-sleep.target` if needed).
6. **Printer:** `print_worker` talks to CUPS on the server, so the printer must be reachable from the server: USB to the mini PC (upstairs) or on the office WiFi. A printer downstairs on the Mango network is NOT reachable. Check `lpstat -p` and how `PRINTER_NAME` is connected; tell the developer where the printer must stand.

## Done
Each check reported pass/fail. Any change made on the server (nmcli, masks) listed exactly.
