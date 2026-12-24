# BusLink firmware

Reports where a vehicle is, over 4G with 2G fallback, from an ESP32 and an
A7672E-FASE. Routes, stops and arrival times belong to the server, so every
vehicle runs the same build.

| Program | Load with |
| --- | --- |
| Bench test ([guide](docs/bench-test.md)) | `pio run -e bench -t upload` |
| Tracker | `pio run -e tracker -t upload` |
| Logic tests on a PC | `pio test -e native` |

## Where things are

- `include/board.h`: pins. The only file that changes for the custom board.
- `include/server.h`: the server address the setup page offers.
- `lib/buslink/`: modem, GPS, reports and saved readings, shared by both programs.
- `src/tracker/`: the main loop, setup page and updates.

## Setting up a unit

1. Load the tracker by USB. The serial monitor prints the WiFi name and password
   for the unit's label.
2. Join that WiFi by phone and open <http://192.168.4.1>.
3. Enter the device ID and the one-time code from the manager page. The page shows
   signal, GPS and server connection, and the WiFi closes once all three are ready.
4. Holding BOOT for 3 seconds opens the page again.

## Releasing an update

Once, before any unit is fitted, make the signing key. Keep the private file
backed up outside this repository: without it, units can't be updated remotely.

```
pip install cryptography
python tools/release.py new-key C:\path\outside\the\repo\buslink-update.pem
```

Then for each release, raise `FW_VERSION` in `platformio.ini`, build the tracker,
and sign it:

```
python tools/release.py sign buslink-update.pem 2.0.1 https://host/firmware-2.0.1.bin
```

The host must support range requests (HTTP 206). A unit updates only while parked
with nothing left to send. If the new version can't reach the server within 10
minutes, the unit returns to the old one and doesn't try that version again.

## Known limits

- The modem ignores certificate expiry dates, because its clock may not be set
  when it connects. It still checks who issued the certificate and for which name.
- Keys are stored unencrypted in the ESP32's flash. Someone who takes a unit apart
  can read that one unit's key, which the manager can then block.
- If flash is full of saved readings (about 25,500, or 70 hours of driving), the
  oldest are dropped.
