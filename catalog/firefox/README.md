# Firefox

**A prototype, not reviewed by Inkwell.** Firefox's own page sandbox is off, because the Kindle's kernel can't do it, and that kernel has known holes. A page that breaks into Firefox could take over the Kindle. Read [Isolation](#isolation) before you install it.

Real Firefox ESR on the Kindle. The app draws the address bar, the keyboard, the start screen and the page, which scrolls under the finger. Firefox runs behind it without a screen and hands it pictures of the page. Not made or endorsed by Mozilla.

## Source

- Commit: [stanica/inkwell@ec34fab](https://github.com/stanica/inkwell/tree/ec34fabfb6ba72ab36b87ab11f71b28b53bb198f), folder `src/firefox`:
  - `firefox.c`: the app
  - `engine`: a shell script that downloads, updates, starts and deletes Firefox
  - `user.js`: Firefox's settings
  - `window/`: the one-page window Firefox runs in place of its own, and the small part of its extension support that uBlock Origin needs
  - `zram/`: two kernel drivers, their source and their build script
- Licence: MIT, the same as Inkwell, except the files in `zram/`: they are the Linux kernel's own, from Amazon's published source, unchanged, under the GPL, version 2. Firefox is MPL-2.0 and is not in this entry: it comes from Alpine's `firefox-esr` package, unmodified.

## Build

From a checkout of that commit, on any computer with Docker:

```sh
tools/in-alpine.sh 'QUICK_ONLY=1 tools/fetch.sh && mkdir -p out && tools/kcc -Ithird_party/stb -Isrc/ui -Wno-unused-function -s -fstack-protector-strong -o out/firefox src/firefox/firefox.c'
```

The toolchain is alpine:3.24 with clang 22.1.3 and musl 1.2.6-r3. The two drivers come from `src/firefox/zram/build.sh /tmp/zram`, on x86-64 Linux with make, clang, bc and perl. Both builds give the files in the manifest, which has every hash. The other files are not built.

Assets: [release firefox-3](https://github.com/stanica/inkwell/releases/tag/firefox-3).

## What it installs and uses

- 14 files in `/usr/local/apps/firefox/`, the home entry, and the folder `/mnt/us/firefox` on the drive.
- **Firefox itself**, about 130 MB, which `apk` downloads from Alpine's signed packages when you tap Download Firefox. Their install scripts run as root inside Firefox's folder. Firefox never updates itself: tap Update Firefox for security fixes. That makes a new file and moves your logins into it.
- **Two kernel drivers**, `zram` and `zsmalloc`, only on firmware 5.12.4. They compress memory to make room for heavy pages while Firefox is open, and stay loaded, unused, until the Kindle restarts. Firefox runs without them if the two `.ko` files are deleted.
- **Network:** the pages you open, and lists of trackers and revoked certificates. It does not warn about phishing or malware sites. Nothing listens on the network.
- **uBlock Origin** is off and not included. Turning it on downloads it from addons.mozilla.org.
- **Light pages** is off. Turning it on stops scripts on every page, for speed. Light at the top of a page turns them back on for that site.

## Storage and removal

- Firefox, its logins and its history are in one 800 MB file, `/mnt/us/firefox/firefox.img`. Installing and updating each need 850 MB free. Inkwell updates and rollbacks don't touch it.
- **From version 1:** opening the app moves the old Firefox there, logins included. It took just under 6 minutes.
- **Removal:** Delete Firefox in the app's settings, or deleting the drive's `firefox` folder, removes all of it. `inkwell-apps remove` deletes only the app's own files.

## Isolation

The kernel has no namespaces, seccomp, cgroups or security module, so Firefox's content sandbox can't run. Instead:

- Firefox runs as uid 1000 in a chroot mounted `nosuid,nodev`, with no capabilities and `no_new_privs`. The app itself runs as root.
- It sees only its own processes, five plain devices and a few plain files in `/proc`. The serial number and the drivers' files are covered.
- It can't reach the Kindle's own services, such as SSH, or a computer on the USB cable.
- It has no rights to change its own programs. An update replaces them all.
- When Firefox closes, everything its user still runs is ended.
- WebGL, WebRTC, video, most audio and other parts an e-ink screen has no use for are off.
- If any of this can't be set up, Firefox does not start.

**What that leaves:** a page that breaks into Firefox could

- read everything in it: logins, history and what you type. All sites share one process, without the wall Firefox usually keeps between them (Fission).
- reach other devices on your network.
- change Firefox's profile, and so stay until you tap Delete Firefox.
- **probably become root and take over the Kindle.** Amazon's published source for this kernel (4.1.15) lacks the fixes for CVE-2016-5195 (Dirty COW) and CVE-2016-0728, and attacks on both are public. Nothing in this app can fix that.

Don't use it for accounts that matter.

## Tests

Kindle Paperwhite 4, firmware 5.12.4, on Inkwell 1.9.0-beta.9 unless it says otherwise.

- **This release's files,** copied in by hand: opened three times (19 seconds after a restart, then 11 and 9), loaded a page and closed, with both drivers on while it was open and off afterwards.
- **Version 3 features,** in an earlier build of the same source: Light pages, Back, and typing with a Bluetooth keyboard. Wikipedia opened 28 seconds after Google with the drivers; without them it wasn't done after 75.
- **Version 2,** not repeated: the isolation above, checked from Firefox's own user; a fresh install and delete; moving from version 1; and, on a full beta.10 image with #59, an Inkwell update and rollback.
- Reddit is slow: about 30 seconds to its first post.

It suspends but does not hibernate, until it is rebuilt after #59.

**Not tested:** a full beta.11 image, installing this version from the catalog on a Kindle, battery use, an update to a newer Firefox, and losing power during an install or move.
