# Bluetooth

Pairs Bluetooth keyboards with a Kindle Paperwhite 4. They then type in Terminal, Notes, Quill, the passcode screen and every text box.

**It works only on Kindle firmware 5.12.4.** Before anything else, `btchip` compares the board and build in the firmware's own `version.txt`. On any other it opens no port, `bt` loads no driver and downloads nothing, and the app says why.

**It needs an Inkwell with connected keyboard support.** Without that a keyboard pairs but types nothing, and Bluetooth is not turned off for sleep.

## Source

- Commit: [stanica/inkwell@13aea0a](https://github.com/stanica/inkwell/tree/13aea0a0fa55418a1e55336f6b0a8d17a15c04bd), folder `src/bluetooth`:
  - `bluetooth.c`: the app's screen
  - `bt`: a shell script that downloads, starts, stops and pairs
  - `btchip.c`: starts the Bluetooth chip
  - `uhid/`: a kernel driver, its source and its build script
- Licence: MIT, the same as Inkwell, except `uhid.c`, which is the Linux kernel's own file from Amazon's published source, unchanged, under the GPL, version 2 or later. BlueZ is GPL and LGPL and is not in this entry: it comes from Alpine's `bluez` package, unmodified.

## Build

From a checkout of that commit, on any computer with Docker:

```sh
tools/in-alpine.sh 'QUICK_ONLY=1 tools/fetch.sh && mkdir -p out && tools/kcc -Ithird_party/stb -Isrc/ui -Wno-unused-function -s -fstack-protector-strong -o out/bluetooth src/bluetooth/bluetooth.c && tools/kcc -s -fstack-protector-strong -o out/btchip src/bluetooth/btchip.c'
```

The toolchain is alpine:3.24 with clang 22.1.3 and musl 1.2.6-r3. The driver comes from `src/bluetooth/uhid/build.sh /tmp/uhid`, on x86-64 Linux with make, clang, bc and perl. Both builds give the files in the manifest, which has every hash.

Assets: [release bluetooth-2](https://github.com/stanica/inkwell/releases/tag/bluetooth-2), with the driver's source.

## What it installs and uses

- Four files in `/usr/local/apps/bluetooth/` and the home entry. Nothing on the drive.
- **BlueZ**, which `apk` downloads from Alpine's signed packages into the app's folder when you tap Download. Their install scripts run as root inside that folder.
- **The Bluetooth chip,** with Amazon's own firmware from the system partition. Opening its serial port before its clock is on freezes the Kindle until it is restarted by hand; `btchip` takes care of the order.
- **A kernel driver,** `uhid`. Low-energy keyboards need it. It stays loaded until the Kindle restarts.
- **Sleep:** Bluetooth turns off before a suspend and comes back afterwards. A sleep that arrives while it is still starting ends the start, well within the 15 seconds Inkwell allows. If it was on, it also starts with the Kindle.

**Removal:** tap Remove download in the app first, which deletes BlueZ and every pairing. `inkwell-apps remove` deletes only the app's own files.

## Security

- Only paired keyboards can connect, and pairing is only possible from the app.
- The link is encrypted. A keyboard that can take a code gets one to type. With others nothing proves it is the keyboard you meant, so pair where you trust the people around you.
- A paired keyboard types in the Terminal, which is root. Forget a keyboard you no longer have.
- BlueZ and D-Bus run as root, in a chroot.

## Tests

Kindle Paperwhite 4, firmware 5.12.4, Inkwell 1.9.0-beta.9 with the keyboard support, and one classic Bluetooth keyboard.

- **This release, with `inkwell-apps` on the Kindle:** installing version 1 from the catalog, updating it to this one, updating this one while Bluetooth was on (same files, higher version number), then Remove download and removing the app. Nothing was left behind, and the other home entries were unchanged.
- **This release on the Kindle:** downloading BlueZ, off and on, off for sleep and back after it, and five sleeps between 0.5 and 4 seconds into a start. Each was off within about a second.
- **Other firmware, on a PC** (`src/test/btchip.sh`, `src/test/bt.sh`): with another build, another board, or an empty or missing version file, it writes to none of the chip's controls, opens no serial port, and loads and downloads nothing.
- **Version 1 on the Kindle:** typing in Terminal, Notes and Quill, starting with the Kindle, and reconnecting after a suspend. Pairing and hibernation were tested in an earlier build.

**Not tested:** a Kindle with other firmware, a full beta.12 image, installing through Settings → Apps, low-energy keyboards, keyboards that ask for a code, battery use, and an Inkwell update with it installed.
