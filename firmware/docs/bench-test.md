# Bench test: ESP32 + A7672E-FASE

Checks GPS, 4G, 2G, a secure MQTT connection and the BusLink server on one set, then prints a
summary. Allow about 20 minutes per SIM card.

## 1. Before wiring

- Fit both antennas first. On the modem board the 4G antenna goes on the
  connector marked **4G/NB** and the GPS antenna on **GPS(4G)**, next to the USB
  socket. **GPS(NB)** is for a different modem.
- Put an active data SIM, with its PIN lock off, in **SIM1**.
- Power the modem board from its own **5V supply rated 2A or more**. On a bench
  supply, set 5.0V and a current limit of 2.5A or higher. The ESP32's
  5V pin can't supply the modem's bursts, and 12V may make the regulator hot.
- With the modem powered and nothing on UTX, measure **UTX to GND** with a
  multimeter. About 3V is right. If it reads about 1.8V, stop: the board needs a
  level shifter before it is connected to the ESP32.

## 2. Wiring

Switch the power off first.

| Modem board | ESP32 board | Supply |
| --- | --- | --- |
| UTX | 16 | |
| URX | 17 | |
| PWR-K | 4 | |
| GND | GND | negative |
| 5-12V | not connected | 5V positive |
| SLEEP | not connected | |

Use the GND between 5-12V and SLEEP. The ESP32 is powered by its USB cable.

## 3. Load the program

Either:

- **From a browser (Chrome or Edge):** open
  <https://espressif.github.io/esptool-js/>, connect at 921600, set the flash
  address to `0x0`, choose `buslink-bench-test.bin` and press Program. Then press
  the button beside the USB socket opposite BOOT to restart.
- **From VS Code with PlatformIO:** open the `firmware` folder and run
  `pio run -e bench -t upload`, then `pio device monitor`.

## 4. Run it

Open a serial monitor at **115200** baud, with line ending set to newline.

1. Take the set outside, or put the GPS antenna where it sees the sky.
2. Type `run` and press Enter. Type `x` to stop a wait.
3. Copy the summary at the end.
4. Swap to the other network's SIM (modem power off first), then type `net`.

## If something fails

| Message | Try |
| --- | --- |
| Modem gives no answer | Check UTX and URX aren't swapped, then type `key 4 high` and `run`. If it still fails, type `key 4 low` to go back |
| No SIM found | Use SIM1, and reseat the card with the power off |
| No 4G service | Try the other network's SIM, and check the 4G antenna's connector |
| No GPS position | Move into the open, and check the antenna is on GPS(4G) |
| Modem restarted | Use a stronger 5V supply and shorter, thicker power wires |
| TLS handshake failed | Type `trace on`, then `net`, and keep the whole output |
| Server: no known root matches | Send Claude the summary, a certificate needs adding |

The test uses EMQX's public broker and sends only random numbers. The summary
leaves out your position, phone number and SIM number. The trace doesn't, so
share it only privately.
