# How Pocket Guard works

The same system, explained three times: for a child, for a student, and in detail.

## Like you're 5

You have a tiny guard dog living in a chip. It has no eyes, and it does four jobs:

1. **It knows who's on your Wi-Fi.** If a stranger joins, it barks.
2. **It feels movement.** Wi-Fi fills the room like ripples in a bathtub. When someone walks through, the ripples wobble.
3. **It keeps a fake door** with nothing behind it. Only a sneaky person would try it.
4. **It tells you** by sending a message to your phone.

## For a computer-science student

**Pocket Guard** is a small home intrusion-detection system. Its program is written in C++ and runs on the ESP32, a tiny computer with built-in Wi-Fi. From power-on to alert:

1. **Start:** it joins your Wi-Fi, opens its own `PocketGuard` hotspot and gets the time from the internet.
2. **Device watch:** it asks every address on your network "is anyone here?" This is an *ARP sweep*, similar to `nmap -sn`. Each reply carries a hardware ID (*MAC address*), which it compares with your trusted list.
3. **Motion:** it pings the router 20 times a second and measures how the signal arrives (*CSI*). It learns what a still room looks like, then flags differences.
4. **Honeypot:** a fake router login (port 8080) and fake remote access (telnet, port 23) record anyone who tries them.
5. **Alerts:** you see them on a password-protected web page and in Telegram.
6. **Updates:** new code can be sent over Wi-Fi, without the cable.

In short: **sense → decide → tell you.** These are defender (*blue team*) jobs, and each one is something an attacker has to get past.

**What it can't do:** read what anyone does online, say who moved or where, or catch someone who copies a trusted device's MAC address.

## In detail

### Who is on the Wi-Fi

A device on a local network answers an ARP request ("who has this address?") even when it ignores pings. The board asks all 254 addresses, six at a time, because its table of answers only holds ten entries. A full round takes about 20 seconds, then it rests for 30.

- On its first connection it spends 5 minutes learning: everything it sees goes on the trusted list. Check that list afterwards, because a stranger already on your Wi-Fi gets trusted too.
- After that, an unknown device raises one alert, at most once a day, even across restarts.
- Some addresses share one MAC: a virtual machine on a laptop's Wi-Fi does. The list marks these, because an alarm that only checks MAC addresses would miss a device hiding that way.

### Who is home

You mark the phones that leave the house with a person. A phone that hasn't answered for 10 minutes has "left"; when it answers again, it "came home". Sleeping phones can miss a few rounds, which is why it waits that long.

In away mode, movement messages reach your phone only when no family phone is home. The dashboard still lists every movement.

### Movement from Wi-Fi (CSI)

A Wi-Fi signal travels on many narrow frequencies at once. For each packet, the radio can report how each of them arrived: this is *channel state information*. Walls, furniture and people all reflect the waves, so when a body moves, the picture changes.

1. The board pings the router 20 times a second, so there is a steady stream of replies to measure.
2. From each reply it takes 52 of those frequencies and divides by their total. A change in overall strength then doesn't count, only a change in shape.
3. While the room is still, it remembers up to 128 of these shapes.
4. Afterwards, each new shape is compared with the closest remembered one. A big difference means something changed.
5. The **alert line** comes from the still room: the average difference plus 4 standard deviations, and at least 60% above the average. `motion less` and `motion more` move it.
6. Half a second above the line counts as movement, and 5 quiet seconds end it. The highest point picks the word: **faint**, **clear** (1.6 times the line) or **strong** (2.6 times).
7. It keeps learning slowly, so a moved chair stops counting after a while.

An earlier version showed raw scores such as `0.138`. A score only means something next to the alert line, so now the board does that comparison and gives you the answer in words.

### The honeypot

Port 8080 shows a plain "Device Administration" login, and port 23 answers like an old remote-login service. Nothing real is behind either, so any visit is worth knowing about. It notes which device came, what it opened, the username typed and only the **length** of the password. One visit message per visitor per minute, so a scanner can't flood you. Text typed by a stranger is shortened, stripped of control characters and made unclickable.

### Telegram

The board talks to Telegram over HTTPS and checks the certificate. This runs on the chip's second core, so a slow network never freezes the rest. Only the chat you linked gets answers, and button presses made while the board was off are ignored.

### Updates and safety nets

- New firmware goes to `/update` over Wi-Fi, protected by the board's password.
- Three crashes in a row start **safe mode**: Wi-Fi, the web pages and the update page only, so a fix can still be sent.
- After any restart that wasn't an update, the board messages you. Someone may have unplugged your guard.

### The web pages

They are password protected. Commands need an extra request header, so other websites open in your browser can't send them. Names that come from the network are only ever shown as plain text, so a device name can't run a script.
