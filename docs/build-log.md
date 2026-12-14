# Build log

Built on 14 December 2026, starting with one ESP32, one USB cable and one rule: buy nothing else. The first commits are snapshots of the code at the stages below.

## 0. Can the computer reach the board?

A tiny [test sketch](../extras/esp32_access_test/esp32_access_test.ino) printed the chip details, counted nearby Wi-Fi networks and blinked. Reading from the board and compiling worked at once. Uploading did not: this board doesn't switch into upload mode by itself, so it needed BOOT and EN.

The board already had a program on it, so the whole 4 MB flash was backed up before anything was written. The first attempts failed when the USB link stopped responding. What worked was reading in 16 pieces and carrying on from the last good piece.

## 1. Level 1: a hotspot and a web terminal

The board made its own Wi-Fi network with a terminal-style page: `info`, `scan`, `led`. Wireless updates went in from the start, so the buttons were only needed once.

## 2 to 5: the guard

- **Level 2:** joins the home Wi-Fi, takes updates wirelessly.
- **Level 3:** alerts when an unknown device joins, sent to Telegram.
- **Level 4:** a fake router page and a fake telnet login.
- **Level 5:** movement sensing from the Wi-Fi signal.

For level 5, 100 real packets were captured from the board and compared in Python ([`analyse-csi.py`](../tools/analyse-csi.py)) to choose which frequencies to use.

Telegram raised a fair question: BotFather hands you an "HTTP API token" and it isn't obvious what to do with it. It is the bot's password. You type it into the board's own page.

All five levels worked. But the log said things like `motion detected (score 0.138)`.

## v2.0: making it understandable

The question that drove it: *what am I supposed to understand from 0.138?* Eight ideas came out of that, and all eight were built:

1. Alerts in plain language: faint, clear or strong movement, and how long it lasted
2. Names for devices, and "Mom's phone came home"
3. A dashboard with a live graph and the alert line drawn on it
4. Telegram buttons
5. Away mode
6. A daily summary
7. "What does this mean?" on every alert
8. Missions

## What broke, and the fix

| What happened | Why | Fix |
|---|---|---|
| The upload never started | The board can't reset itself into upload mode | BOOT and EN once, then updates over Wi-Fi |
| The board's Wi-Fi vanished during the first upload | No program runs in upload mode | Nothing to fix, it is normal |
| "Could not learn the room" after an unexplained restart | Too little signal while learning | Longer learning window, automatic retry, and restart reasons are now recorded |
| The same unknown phones raised alerts after every restart | The list of already-reported devices was only in memory | Saved to flash, reported once a day |
| Opening the dashboard changed the movement reading | Web traffic added a different kind of packet | Only small packets are measured, at most 25 a second |
| One wireless update failed | The connection was reset | Send it again |
| The generated password was too short for a public project | 6 random characters could be guessed offline by someone who recorded a hotspot connection | 12 characters (a separate commit) |

## Still to check

See [What has been tested](../README.md#what-has-been-tested).
