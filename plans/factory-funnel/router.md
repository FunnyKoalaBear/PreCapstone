# Router (Mango GL-MT300N-V2): repeater uplink for the factory

SSH: `ssh -i ~/.ssh/mango_rsa -o HostKeyAlgorithms=+ssh-rsa -o PubkeyAcceptedAlgorithms=+ssh-rsa root@192.168.8.1`. OpenWrt 19.07, single 2.4 GHz radio. Docs: `Electronics/MangoRouter/README.md`. Read `README.md` here first. Do the SSH work yourself; don't hand the developer commands.

The Mango's own network (`192.168.8.x`, SSID `GR-MT300N-V2-fa2`) does not change, so the ESP32s need no WiFi changes. Only the uplink (the network the Mango joins) changes.

## Tonight
1. Read the current uplink config (`uci show wireless`, `uci show network.wwan`) and the watchdog: does `wan-watchdog.sh` take the uplink SSID from config, or is anything KUAS-specific left? Report.
2. Set the uplink to a test network with internet (home WiFi or the developer's phone hotspot; ask for SSID/password, never echo the password back). GL.iNet web UI "Repeater" or `uci`, either is fine.
3. Confirm internet from the router (`ping -c 3 1.1.1.1`, `nslookup factory-server.tail8b0d7e.ts.net`) and from a laptop on the Mango WiFi: the Funnel URL opens.
4. Watchdog running and not rebooting in a loop (`logread | grep wan-watchdog`).
5. Leave this test uplink in place for the Scanner/Setter tests.

## On site
1. Developer gives the downstairs factory WiFi SSID/password and confirms on a phone that it has internet with no login page.
2. Switch the uplink to it, repeat checks 3 and 4.
3. In repeater mode the Mango's own WiFi moves to the factory WiFi's channel (one radio). The ESP32s follow automatically.

## If there is no usable uplink
Cable plan: server wired to the Mango LAN port, no uplink. Stop and disable the watchdog (`/etc/init.d/wan-watchdog stop; /etc/init.d/wan-watchdog disable`) or it reboots every few minutes. Firmware then needs the LAN URL.

## Done
Uplink working, watchdog state reported, exact config changes listed.
