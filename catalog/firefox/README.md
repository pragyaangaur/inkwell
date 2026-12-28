# Firefox

Real Firefox ESR on the Kindle. The app draws the address bar, the keyboard, the start screen and the page, which scrolls under the finger. Firefox runs behind it without a screen and hands it pictures of the page. Not made or endorsed by Mozilla.

## Source

- Commit: [stanica/inkwell@4c6c457](https://github.com/stanica/inkwell/tree/4c6c457e9d8ba4d3bbfda31157aa5f2c85d9b840), folder `src/firefox`:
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
| `firefox` | `8b7a21207ca5beb2bed7b101a35bfa4f6ba24ea79c14d698e4a911979afef02b` |
| `engine` | `0716527c46f37c93d70dbe2e099c7512eb13d867cb6533826af115f760ee8f1f` |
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

Assets: [release firefox-1](https://github.com/stanica/inkwell/releases/tag/firefox-1).

## What it installs and uses

- The catalog writes only the 12 files above, to `/usr/local/apps/firefox/`. Nothing on the drive.
- **It downloads Firefox itself.** Tapping Download Firefox in the app has `apk` install `firefox-esr` and what it depends on from Alpine's repositories into `/usr/local/apps/firefox/root`, apart from Inkwell's own packages. That is about 130 MB to download and 360 MB on the system image. `apk` checks the packages against the Alpine keys Inkwell already has, but their hashes are not in this manifest, and their install scripts run as root inside that folder. It asks for 480 MB free first.
- **Remove does not delete that folder.** `inkwell-apps remove` deletes only what the catalog wrote. Tap Settings → Delete Firefox in the app first; otherwise Firefox stays, with its logins and cookies. Installing the app again finds it.
- It also writes `recent`, `settings` and `zoom` in its folder. Delete Firefox removes them.
- Home entry: `Firefox|globe|/usr/local/apps/firefox/firefox`.
- The app runs as root. Firefox runs as uid 1000 in a chroot of its folder. The Kindle's kernel has no seccomp, so **Firefox's own content sandbox is off**; that user and folder are what separates a page from the rest of the system.
- The app and Firefox talk over a Unix socket in that folder that only root and that user can open. Nothing listens on the network.
- Network: the pages you open, and Firefox's lists of trackers and revoked certificates. Alpine's build has no Google Safe Browsing key, so it does not warn about phishing or malware sites.
- uBlock Origin is off and not included. Turning it on in the app's settings downloads it from addons.mozilla.org.
- While Firefox starts or loads a page the CPU governor is `performance`; it goes back to what it was afterwards. A page left alone for 20 seconds is paused.

## Tests

Kindle Paperwhite 4, firmware 5.12.4, Inkwell 1.9.0-beta.9 PW4 with the changes in #58 and #59.

With this manifest in a private catalog, its URLs changed to serve the same files from the Kindle itself:

- `show`, then `install` with `--expect`: 12 files and the home line, and the icon came up with no restart. It refused to install over a manual copy, and without `--unreviewed`.
- First launch: Download Firefox took 2 min 15 s and used 362 MB. Then a page opened.
- Update Firefox in the app ran and Firefox started again. There was no newer Firefox to get.
- `update` to a test version 2 replaced the files, kept one home line and kept Firefox.
- `remove` without Delete Firefox took out the 12 files and the home line, and left Firefox. `install` after it found Firefox again.
- Delete Firefox removed its folder and freed the space in about 3 seconds.
- Exit left no process or mount behind, and the governor went back to `ondemand`.

With this manifest as it is, into a scratch root on the Kindle: `install firefox --expect` downloaded the 12 files from the release, checked their hashes and wrote them and the home line, and `remove` took them out again.

Also on the Kindle, with earlier builds: typing into forms, drop-down lists, links, scrolling, Back, and pages with expired, self-signed and revoked certificates, which were refused.

Speed: Firefox starts in about 6 seconds. Wikipedia shows in about 4 and finishes loading in about 11. Reddit is slow: its first post takes about 30 seconds from opening the app, and up to 50 with uBlock Origin on.

Not tested: a PW3, where `boards pw4` keeps it from installing; installing from the Settings → Apps screen; sleep and battery use with Firefox open; an Inkwell update over Wi-Fi with Firefox installed; an update to a newer Firefox.
