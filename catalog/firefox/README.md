# Firefox

**A prototype, not reviewed by Inkwell.** Firefox's own page sandbox is off, because the Kindle's kernel can't do it. Read [Isolation](#isolation) before you install it.

Real Firefox ESR on the Kindle. The app draws the address bar, the keyboard, the start screen and the page, which scrolls under the finger. Firefox runs behind it without a screen and hands it pictures of the page. Not made or endorsed by Mozilla.

## Source

- Commit: [stanica/inkwell@92130ce](https://github.com/stanica/inkwell/tree/92130cedb615defd371f55bcd0fa57ca8433f5d0), folder `src/firefox`:
  - `firefox.c`: the app
  - `engine`: a shell script that downloads, updates, starts and deletes Firefox
  - `user.js`: Firefox's settings
  - `window/`: the one-page window Firefox runs in place of its own, and the small part of its extension support that uBlock Origin needs
- Licence: MIT, the same as Inkwell. Firefox is MPL-2.0 and is not in this entry: it comes from Alpine's `firefox-esr` package, unmodified.

## Build

From a checkout of that commit, on any computer with Docker:

```sh
tools/in-alpine.sh 'QUICK_ONLY=1 tools/fetch.sh && mkdir -p out && tools/kcc -Ithird_party/stb -Isrc/ui -Wno-unused-function -s -fstack-protector-strong -o out/firefox src/firefox/firefox.c'
sha256sum out/firefox
```

The toolchain is alpine:3.24 with Alpine clang 22.1.3, musl 1.2.6-r3, compiler-rt 22.1.3-r0 and linux-headers 7.0.0-r1. Two builds from clean copies gave the same file. They ran in an Alpine 3.24.2 root with the packages `tools/in-alpine.sh` installs, not in Docker. The other files are not built.

| File | SHA-256 |
|---|---|
| `firefox` | `60c3001f5035be5161f7dc4419e636fb062a56dd82f1eb279a062258d8491249` |
| `engine` | `d1927559cea9e8d22a35c95f65ac325430c2cb7ce2c72d951d4997666b799bef` |
| `user.js` | `58da14c7ee008456e08677b8821717723538b98e368544c4b2fae849bce772ac` |
| `window/child.sys.mjs` | `10b8b60ac8a003704f9f55d6bedd8672ece0a8fe740e8658d75989a4f7c2f2c2` |
| `window/ext-button.js` | `ae3b816c447d6aadb0a4b9606a2fd1f0e4816edd2822b2fd1cd53864a117fb27` |
| `window/ext-child-tabs.js` | `0937ddade87b68734e20a42aaf206d1081f38b249b5ab0ca7bdd3697449289d3` |
| `window/ext-child.js` | `d1dbf13335425fee529f52b5281beb81306c6fa2d236857d7ddf406a0d4747c0` |
| `window/ext-modules.json` | `9324377bff148f04a27fb294e14c883532c31874bf6f7f3d9bf5badcb3c199d8` |
| `window/ext-parent.js` | `f81f648ceb4a59ab395754e9027e45f0b0ae8a9ee9cf74e8754dacb093d8323d` |
| `window/ext-tabs.js` | `2015a992e2f2e8e11ae3de3d45666ceab34d4f6e19cbcedb723c4f82bb0176f7` |
| `window/main.js` | `74f76490778fdf4bc36725265d5426e36501ea616016330b8fa8a6ece2e5fc5f` |
| `window/main.xhtml` | `abdd7655fd2c9488f70cf8a19c0987f1c91acbb71cf27c618622ece712187bac` |

Assets: [release firefox-2](https://github.com/stanica/inkwell/releases/tag/firefox-2).

## What it installs and uses

- The catalog writes the 12 files above to `/usr/local/apps/firefox/`. The app also owns `/mnt/us/firefox` on the drive.
- **It downloads Firefox itself.** Tapping Download Firefox in the app has `apk` install `firefox-esr` and what it depends on from Alpine's repositories, apart from Inkwell's own packages. That is about 130 MB to download. `apk` checks the packages against the Alpine keys Inkwell already has, but their hashes are not in this manifest, and their install scripts run as root inside Firefox's folder.
- Home entry: `Firefox|globe|/usr/local/apps/firefox/firefox`.
- The app and Firefox talk over a Unix socket that only root and Firefox's user can open. Nothing listens on the network.
- Network: the pages you open, and Firefox's lists of trackers and revoked certificates. Alpine's build has no Google Safe Browsing key, so it does not warn about phishing or malware sites.
- uBlock Origin is off and not included. Turning it on in the app's settings downloads it from addons.mozilla.org.
- While Firefox starts or loads a page the CPU governor is `performance`; it goes back to what it was afterwards. A page left alone for 20 seconds is paused.

## Storage, updates and removal

- Firefox, its logins and its history are in one 800 MB ext3 file, `/mnt/us/firefox/firefox.img`. `recent`, `settings` and `zoom` are beside it. Nothing of Firefox's is in Inkwell's image, so an Inkwell update or rollback does not touch it.
- **Space:** the first install asks for 850 MB free on the drive and reserves all of it at once. Firefox takes about 365 MB of the file, and with a used 97 MB profile 310 MB is left for its updates and for more data.
- **From version 1:** opening the app moves the old Firefox into the file, logins included, and deletes the old copy only when the number of files matches. It took just under 6 minutes and freed 460 MB of Inkwell's image.
- **Removal:** Delete Firefox in the app's settings, or deleting the drive's `firefox` folder, removes all of it. `inkwell-apps remove` deletes only the 12 files. Firefox stays in its folder, and installing the app again finds it.
- An interrupted install or move leaves `firefox.img.part`, which the next one replaces.

## Isolation

The kernel is 4.1.15, built without namespaces, seccomp, cgroups or a security module. So there is no private proc namespace, and Firefox's content sandbox can't run. What there is:

- The app runs as root. Firefox runs as uid 1000 in a chroot of its file, which is mounted `nosuid,nodev`, with no capabilities, an empty bounding set and `no_new_privs`.
- **/proc** is mounted for it read-only with `hidepid=2`, so it sees only its own processes. Of the plain files it sees `cpuinfo`, `filesystems`, `loadavg`, `meminfo`, `stat`, `uptime` and `version`. The rest are covered, such as the serial number and the drivers' files that any user can write.
- **/dev** is its own, read-only, with `null`, `zero`, `full`, `random` and `urandom`, and a shared memory folder.
- Its programs and the app's window are root's, so it can't change them.
- If any of this fails, Firefox does not start.

**What that leaves:** pages are not isolated from each other or from the browser. A page that breaks into Firefox could read its logins and history and reach the local network. The kernel itself is old, and a hole in it would get past all of this.

## Tests

Kindle Paperwhite 4, firmware 5.12.4.

On Inkwell 1.9.0-beta.9 with other battery changes:

- **From version 1:** the move kept every file of the profile, with the same owners and modes.
- **A fresh install** into a scratch folder took 2 min 51 s, and deleting it left nothing. Update Firefox ran, with no newer Firefox to get.
- **Isolation,** from the same user and root as Firefox: it could not become root, mount, make a device, signal a root process, read the serial number or home's memory, or write its own programs.
- **Start:** 6 to 7 seconds, or 14 to 18 for the first start after a restart.
- Exit left no process and none of Firefox's inner mounts, and the governor went back to `ondemand`. The file itself stays open until the Kindle restarts, or each start would take 14 seconds.
- **This manifest,** from the public release into a scratch root on the Kindle: install, remove and install again. Remove left `/mnt/us/firefox` alone.
- The release's `firefox` started and opened a page.

On a full image, 1.9.0-beta.10 with #59, with Firefox installed: an update with `inkwell-update`, opening a page, Kindle UI once and back, and a rollback. Settings, home and Firefox were unchanged after each. Suspend, and hibernation with a build that has #59's `sleep.h`, brought the page back with Firefox open. **This release does not hibernate:** it suspends instead, until it is rebuilt after #59.

With version 1, and not repeated: typing into forms, drop-down lists, links, scrolling, Back, and pages with expired, self-signed and revoked certificates, which were refused. Wikipedia finished loading in about 11 seconds. Reddit is slow: its first post took about 30 seconds from opening the app, and up to 50 with uBlock Origin on.

Not tested: a PW3, where `boards pw4` keeps it from installing; installing from the Settings → Apps screen; battery use with Firefox open; `inkwell-apps update` from version 1 to 2; an update to a newer Firefox; losing power during a move or install.
