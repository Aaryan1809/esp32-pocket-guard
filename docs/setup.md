# Setup

## 1. Tools

- [Arduino IDE 2](https://www.arduino.cc/en/software)
- In **Boards Manager**, install **esp32 by Espressif Systems** (tested with 3.3.12)

No other libraries are needed.

## 2. Board settings

In the **Tools** menu:

- **Board:** ESP32 Dev Module
- **Partition Scheme:** Minimal SPIFFS (1.9MB APP with OTA). The default layout is almost full with this program.

## 3. Upload

Open `firmware/pocket_guard/pocket_guard.ino` and press **Upload**.

If it stays at `Connecting.....` and gives up, your board doesn't switch into upload mode by itself. While it is connecting: hold **BOOT**, press and release **EN**, then release **BOOT**. While in upload mode no program runs, so any Wi-Fi network the board was showing disappears for a moment. That is normal.

Want to keep the program that is already on the board? Use [`tools/flash-with-backup.ps1`](../tools/flash-with-backup.ps1) for this first upload instead. It saves the whole chip before writing.

## 4. Give it your Wi-Fi

Open the **Serial Monitor** at **115200** baud, with the line ending set to **New Line**. Send these one at a time:

```
ssid YourNetworkName
pass YourPassword
```

It answers `wifi saved`, then `home wifi: connected, ip 192.168.x.x`. The password is never printed back. The ESP32 only uses **2.4 GHz**: if your router shows two names, pick the one without "5G".

Send `login` to see the user name and password for the web page.

## 5. Open the dashboard

On a phone connected to the same Wi-Fi, open `http://` followed by the address from step 4.

The board also has its own hotspot: join **PocketGuard** (same password as the web page) and open `http://192.168.4.1`.

For the first 5 minutes it learns which devices are yours, so keep your family's phones connected. Then:

1. Open **Devices** and give each one a name.
2. Turn on **Family phone** for the phones that leave the house.
3. Look at anything marked "Not on your list".

## 6. Movement sensing

Put the board where nobody touches it. It usually works best when people pass between the board and the router.

Tap **Sensor** on the Home screen and keep the room still for about 40 seconds. Then walk past and watch the graph. If it reacts to nothing, tap **Less sensitive**. If it misses you, tap **More sensitive**.

## 7. Telegram (optional)

1. In Telegram, message **@BotFather**, send `/newbot` and copy the token it gives you.
2. Open your new bot, press **Start** and send `hi`.
3. On the dashboard, go to **Learn → Advanced: open the terminal**. Send `telegram <token>`, then `telegram link`.
4. Send `telegram test`. You get a message with four buttons.

The token is your bot's password. Don't post it anywhere.

## 8. Update over Wi-Fi

No cable or buttons after the first upload. On Windows:

```powershell
.\tools\update-over-wifi.ps1 -Ip 192.168.x.x
```

On any system, export the binary from Arduino IDE (**Sketch → Export Compiled Binary**) and send it with curl:

```sh
curl -H "X-Key: <board password>" -F "image=@pocket_guard.ino.bin" http://<board-address>/update
```

## Another timezone

The clock is set to India Standard Time. In `pocket_guard.ino`, `19800` is +5:30 in seconds. Change it in both places (`configTime(19800, ...)` and `(now + 19800) / 86400`). The summary hour is `SUMMARY_HOUR`.

## Troubleshooting

| Problem | What to do |
|---|---|
| `home wifi: failed` | Check the name and password, and that the network is 2.4 GHz |
| Forgot the web password | Serial Monitor, send `login` |
| "Could not learn the room" | Keep the room still. It tries again after 30 seconds |
| Dashboard says `safe mode` | It crashed three times in a row. Send a fixed build with step 8 |
| Giving the board away | **Tools → Erase All Flash Before Sketch Upload → Enabled**, then upload any sketch |
