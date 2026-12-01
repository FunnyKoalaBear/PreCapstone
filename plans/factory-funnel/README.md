# Factory WiFi via Tailscale Funnel (factory test 2026-12-02)

## Problem
Server (mini PC) is upstairs on the office WiFi. Scanner, Setter and the Mango are downstairs; the factory WiFi there is a different network. The two networks can't reach each other directly.

## Solution
Both floors have internet, so go through it:

```
Scanner/Setter --WiFi--> Mango (repeater, uplink = downstairs factory WiFi) --internet-->
  Tailscale Funnel https://factory-server.tail8b0d7e.ts.net --> Caddy 127.0.0.1:8081 --> Django (upstairs server)
```

- The ESP32s keep their WiFi (the Mango SSID). Only the server URL changes: `http://192.168.8.155:8080` -> `https://factory-server.tail8b0d7e.ts.net`.
- New in firmware: HTTPS (certificate bundle). `CONFIG_ESP_HTTP_CLIENT_ENABLE_HTTPS` and `CONFIG_MBEDTLS_CERTIFICATE_BUNDLE` are already `y`; only the code hook is missing.
- Trade-off: scans need the factory's internet. Fallback is the cable plan (server wired to the Mango, LAN URL).

## Plans (can run in parallel)
| File | Who | Where |
|---|---|---|
| [scanner.md](scanner.md) | firmware agent | `Electronics/Scanner`, branch `prototype` |
| [setter.md](setter.md) | firmware agent | `Electronics/Setter`, branch `prototype` |
| [server.md](server.md) | server agent | mini PC over `ssh precap@factory-server` (Tailscale); branch `main` |
| [router.md](router.md) | router agent | Mango over SSH (`~/.ssh/mango_rsa`, `root@192.168.8.1`) |

Scanner and Setter touch different folders, so two agents can run at once. Server and router are checks and config, no app code expected.

## Shared rules for agents
- Firmware lives on branch `prototype`, which is checked out in `C:\Users\sbmit\OneDrive\Codine\PreCapstone`. Work there; no new branches. Don't commit or push unless the developer asks.
- Never read, print or commit `.env` or secrets in `sdkconfig` (API key, WiFi password). Change only the `sdkconfig` lines named in the plan.
- ESP-IDF: `. C:\Espressif\tools\Microsoft.v6.1.PowerShell_profile.ps1`, then `idf.py build`. If the OneDrive path hits the 260-char limit, `robocopy` to `C:\scnchk3` and build there.
- Explain each change briefly (the developer is learning). One-line code comments.
- When done, list files touched and whether committed.

## Done = tonight's end-to-end test passes
1. Mango uplink = any internet (home WiFi or phone hotspot), server NOT on the Mango network.
2. Scanner: real card scan shows on the dashboard; the drawing downloads.
3. Setter: item list loads, a tag assignment succeeds, its sheet prints.
4. Note each request's time in the serial log (TLS adds ~1-2 s).

## On site tomorrow (target 30 min)
1. Phone on downstairs factory WiFi: open the Funnel URL. Must load with no login page.
2. Server upstairs: power, join office WiFi, check `tailscale funnel status`.
3. Mango downstairs: switch its uplink to the downstairs factory WiFi (router.md).
4. Power Scanner and Setter, do one scan and one assignment + print.
5. If step 1 or 4 fails: cable plan (server wired to the Mango) + LAN URL firmware.
