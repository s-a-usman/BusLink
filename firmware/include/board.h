// Pin assignments. This is the only file that changes between boards.
//
// -1 means "not connected". These defaults match the wiring in
// docs/bench-test.md: a 38-pin ESP32 board wired to an A7672E-FASE board whose
// header is labelled URX, UTX, PWR-K, 5-12V, GND, SLEEP.
#pragma once

#ifndef PIN_MODEM_RX
#define PIN_MODEM_RX 16  // ESP32 receives here, wired to the modem's UTX
#endif
#ifndef PIN_MODEM_TX
#define PIN_MODEM_TX 17  // ESP32 sends here, wired to the modem's URX
#endif
#ifndef PIN_MODEM_PWRKEY
#define PIN_MODEM_PWRKEY 4  // wired to PWR-K
#endif
#ifndef MODEM_PWRKEY_ACTIVE
// Level that "presses" the key. Low is only ever pulled down, never driven
// high, so it is safe on a modem pin of any voltage. Which level PWR-K needs on
// this board is confirmed by the bench test ("key 4 low" or "key 4 high").
#define MODEM_PWRKEY_ACTIVE 0
#endif
#ifndef PIN_MODEM_RESET
#define PIN_MODEM_RESET -1
#endif
#ifndef MODEM_RESET_ACTIVE
#define MODEM_RESET_ACTIVE 1
#endif

#ifndef PIN_IGNITION
#define PIN_IGNITION -1  // high = ignition on, through a divider to 3.3 V
#endif
#ifndef PIN_ON_BATTERY
#define PIN_ON_BATTERY -1  // high = running from the backup battery
#endif
#ifndef PIN_SETUP_BUTTON
#define PIN_SETUP_BUTTON 0  // BOOT button on ESP32 boards, low when pressed
#endif
#ifndef PIN_LED
#define PIN_LED -1
#endif

#ifndef MODEM_BAUD
#define MODEM_BAUD 115200
#endif
