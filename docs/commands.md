# Commands

The dashboard's buttons cover everyday use. For everything else, open **Learn → Advanced: open the terminal** on the dashboard, or use the Serial Monitor. `help` shows the list on the board.

`<n>` is the number that `devices` shows next to a device.

| Command | What it does |
|---|---|
| `info` | Board status: memory, uptime, addresses, last restart reason |
| `scan` | Nearby Wi-Fi networks and their security type |
| `devices` | Who is on your Wi-Fi |
| `name <n> <text>` | Name a device |
| `person <n> on` / `off` | Mark a phone that leaves the house with someone |
| `who` | Which family phones are home |
| `trust <n>` / `trust all` | Add to your list |
| `forget <n>` | Remove from your list and alert again |
| `learn` | Trust everything seen in the next 5 minutes |
| `today` / `today reset` | Today's counts, or start them again |
| `motion` | Sensor status and numbers |
| `motion on` / `off` | Start or stop movement sensing |
| `motion calibrate` | Learn the still room again |
| `motion less` / `more` | Change the sensitivity |
| `motion limit 0.15` | Set the alert line by hand (higher is less sensitive) |
| `away on` / `off` | Movement messages only when no family phone is home |
| `sneak` | Start the "sneak past the sensor" game |
| `missions reset` | Play the missions again |
| `log` / `log clear` | The activity list |
| `telegram <token>` | Save your bot's token |
| `telegram link` / `test` / `off` | Link the chat, send a test, or remove Telegram |
| `led on` / `off` | The board's light |

## Over the USB cable only

| Command | What it does |
|---|---|
| `ssid <name>` | Your Wi-Fi name (send this first) |
| `pass <password>` | Your Wi-Fi password |
| `login` | Show the web user name and password |
