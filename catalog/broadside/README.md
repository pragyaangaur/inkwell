# Broadside

Sink the other fleet, on two Kindles over Wi-Fi or against the Kindle. See the [screenshots and instructions](https://github.com/MitchellHayes/inkwell-apps/tree/11aba8370c958b4393703ff642b63000292a7839/apps/broadside).

## Build and provenance

- Source: [MitchellHayes/inkwell-apps@11aba83](https://github.com/MitchellHayes/inkwell-apps/tree/11aba8370c958b4393703ff642b63000292a7839), MIT licensed.
- It compiles against unmodified Inkwell headers and stb_truetype at 7a5adec5e076bedd1cb4b16a011cd8d01ca54109. No patches.
- Toolchain: Zig 0.16.0. The result is one static ARM hard-float program.

```sh
git clone https://github.com/MitchellHayes/inkwell-apps
cd inkwell-apps
git checkout 11aba8370c958b4393703ff642b63000292a7839
pip install ziglang==0.16.0
./build.sh broadside
./test.sh broadside   # Linux only
```

| File | SHA-256 |
|---|---|
| `broadside` | `ad7179cd85aced3d3ee6f2582446e8057a19000a0ff181b1786f5c99638e2c95` |
| `LICENSES.txt` | `fa6a705ed2e37ab3417f51700cb801c72f5949c087ebd574da1a54eb5a801ee0` |

## Network

- It plays over TCP and UDP port 2135, on Wi-Fi only. Names and moves are sent in the clear, so play on a network you trust.
- During a Wi-Fi game the firewall lets that port in from your own network. The rules are in a chain of their own, `INKWELL_BROADSIDE`. They go when you return to the menu, leave the app, lose Wi-Fi or sleep. After a crash they stay until the next Wi-Fi game or a reboot.

Removing the app keeps the saved games in `/mnt/us/broadside`.

## Tests

Version 1.0.0, on two Paperwhite 4s over Wi-Fi, one on firmware 5.18.1 with Inkwell 1.9.0 PW4 edition:

- Joining picked up the host by name, and a whole match played without ghosting.
- Either Kindle slept mid-game and rejoined after waking. A shot fired at a sleeping one landed when it woke.
- Quitting mid-game, then Continue.
- After leaving the app, the firewall rule for port 2135 was gone.

Version 1.0.1 changes only how the network opens and closes. It was tested by hand on the two Paperwhite 4s. On a computer, with a pretend firewall and Wi-Fi, its rules went at the menu, on losing Wi-Fi, on sleep and on exit, came back with the game, and left an identical rule of the user's alone.

Version 1.0.0, on a computer:

- Two copies played 15 matches of 10 rounds over real sockets, with links cut and apps restarted at random. Both sides agreed on every shot.
- 4,000 games of the Kindle's own player, and 60 rounds played by random taps on a pretend screen, with damaged save files.
- Inkwell's `inkwell-apps` installed, updated and removed this entry in a scratch root. Saved games survived.

The PW3 and the common edition are untested, and the manifest leaves them out.
