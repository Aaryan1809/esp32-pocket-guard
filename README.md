# Pocket Guard

**A small home security guard that runs on one ESP32 board.** No sensors, no camera, no extra parts.

It tells you who is on your Wi-Fi, notices when someone moves in the room, sets a trap for anyone snooping around your network, and reports all of it to your phone in plain language.

<p>
  <picture>
    <source media="(prefers-color-scheme: dark)" srcset="docs/images/home-dark.png">
    <img src="docs/images/home.png" width="200" alt="Home screen: all quiet, a two-minute movement graph, who is home and today's counts">
  </picture>
  <img src="docs/images/devices.png" width="200" alt="Devices screen: named devices and one that is not on the list">
  <img src="docs/images/activity.png" width="200" alt="Activity screen: alerts in plain language with one explanation opened">
  <img src="docs/images/learn.png" width="200" alt="Learn screen: four security missions">
</p>

<sub>The real dashboard, filled with made-up data.</sub>

## Explain it like I'm 5

A tiny guard dog lives in a chip. It has no eyes, and it does four jobs:

1. **It knows who's on your Wi-Fi.** If a stranger joins, it barks.
2. **It feels movement.** Wi-Fi fills the room like ripples in a bathtub. When someone walks through, the ripples wobble.
3. **It keeps a fake door** with nothing behind it. Only a sneaky person would try it.
4. **It tells you** by sending a message to your phone.

## What it does

| What you see | What is going on underneath |
|---|---|
| "New device on your Wi-Fi: Phone or laptop (.23). Is it yours?" | An ARP sweep of your network, checked against your trusted list |
| "Mom's phone came home" | Family phones that you mark. Unseen for 10 minutes means "left" |
| "Clear movement, lasted 8 s" | Changes in how the Wi-Fi signal arrives (CSI) |
| "My laptop opened your fake router page" | A honeypot: fake router login (port 8080) and fake telnet (port 23) |
| Telegram buttons: Status, Who's home?, Today, Away mode | A Telegram bot that you create |
| "What does this mean?" under each alert | The real security term, and how an attacker could use it |

Also: a daily summary at 9 pm, away mode (movement messages only when no family phone is home), updates over Wi-Fi, and a safe mode if the program keeps crashing.

## Missions

Learn by attacking your own guard:

1. **Knock on the fake door:** open `http://<board-address>:8080` and try to sign in.
2. **Scan like an attacker:** run `nmap -sV -p 23,8080 <board-address>` from Kali.
3. **Set off the new-device alarm.**
4. **Sneak past the sensor** without being noticed.

## Quick start

You need an ESP32 board (classic ESP32, 4 MB flash), a USB cable, Arduino IDE and a 2.4 GHz Wi-Fi network that you own.

1. In Arduino IDE's Boards Manager, install the **esp32** package. No other libraries are needed.
2. Open `firmware/pocket_guard/pocket_guard.ino`.
3. In **Tools**, pick the board **ESP32 Dev Module** and the partition scheme **Minimal SPIFFS (1.9MB APP with OTA)**.
4. Upload. Stuck at "Connecting..."? Hold **BOOT**, tap **EN**, release **BOOT**.
5. Open the Serial Monitor (115200 baud, New Line). Send `ssid YourWiFiName`, then `pass YourWiFiPassword`. It prints its address. Send `login` to see the password.
6. Open that address on your phone and sign in.

The full guide, including Telegram: **[docs/setup.md](docs/setup.md)**.

**No board?** With Node.js, run `node tools/preview-dashboard.mjs` and open http://localhost:8123.

## Read more

- [How it works](docs/how-it-works.md): for a 5-year-old, for a computer-science student, and in detail
- [Setup](docs/setup.md)
- [Commands](docs/commands.md)
- [Build log](docs/build-log.md): how it was made, and what broke

## What has been tested

On an ESP32-D0WD-V3 with the esp32 Arduino core 3.3.12:

- **Checked:** the dashboard, the device list and new-device alarm, naming devices, fake router and fake telnet logging, a Telegram test message, updating over Wi-Fi.
- **Checked on the earlier version only:** movement sensing with a person walking past. v2.0 changed how it samples the signal.
- **Not confirmed yet:** pressing the Telegram buttons, "came home" and "left home", away mode with everyone out, the daily summary arriving.

## Limits

- Movement sensing says *that* something moved, not who, where or how many. A fan or a pet can set it off.
- Someone who copies a trusted device's MAC address looks trusted.
- The activity list is kept in memory, so a restart clears it.
- Times are in India Standard Time ([how to change that](docs/setup.md#another-timezone)).

## Safety and privacy

- **Use it only on a network you own.**
- It notes when phones come and go. Tell the people you live with.
- The dashboard uses plain HTTP: someone who already has your Wi-Fi password and records traffic could read the login. Never expose the board to the internet (no port forwarding).
- The board's own hotspot, `PocketGuard`, is always on. Its password is random and made on first boot.
- Your Wi-Fi password and Telegram token are stored unencrypted on the board. Erase it before giving it away.
- The honeypot records the username someone typed, and only the length of the password.

## How it was made

A learning project, built in one day with Claude Code (Anthropic's coding assistant), starting from one question: "can you even reach my board?" The commit history shows the stages.

## What is where

| Path | Contents |
|---|---|
| `firmware/pocket_guard/` | The program (`pocket_guard.ino`) and its web pages (`ui.h`) |
| `tools/` | Dashboard preview, update over Wi-Fi, backup-and-flash, signal analysis |
| `extras/esp32_access_test/` | The very first test sketch |
| `docs/` | The guides above and the screenshots |
