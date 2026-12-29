# RSS

Read RSS and Atom feeds directly or sync a Miniflux account. Articles open as offline EPUBs in Books, with its usual font and page controls. See the [screenshots and instructions](https://github.com/repparw/inkwell-rss/tree/daa5fedff6f85087bea5542606b72ee5a64dd0ea).

## Build and provenance

[Source at daa5fedff6f85087bea5542606b72ee5a64dd0ea](https://github.com/repparw/inkwell-rss/tree/daa5fedff6f85087bea5542606b72ee5a64dd0ea) is MIT licensed. [The manifest](manifest) pins the HTTPS URLs and SHA-256 hashes of all five unsigned v0.1.0 release files. The build uses unmodified Inkwell headers and stb_truetype, with no upstream patches. It compiles a static ARM hard-float executable for Cortex-A9 and copies the Python workers and license as shipped.

Use Zig 0.16.0, Bash, GNU coreutils and Python 3.11 or later. Tests also use sed and qemu-arm.

```sh
git clone https://github.com/repparw/inkwell-rss.git
cd inkwell-rss
git checkout daa5fedff6f85087bea5542606b72ee5a64dd0ea
git clone https://github.com/pragyaangaur/inkwell.git build/inkwell
git -C build/inkwell checkout 0fb1ce6ad42fd748804c5a8f808b708805bb24b7
./build.sh build/inkwell
./test.sh build/inkwell
```

## Access and removal

The common edition on Paperwhite 3 provides Python 3, curl, fonts and Books. The home entry is `RSS|page|/usr/local/apps/rss/rss`. The app runs as root, uses touch, the framebuffer, frontlight and sleep handling, and installs under `/usr/local/apps/rss`.

Local subscriptions and Miniflux sync use HTTPS. Adding a feed on a Miniflux account changes its subscriptions. Read status changes queue offline and sync on refresh. Image downloads are optional and off by default. Enabling them contacts third-party HTTPS servers without forwarding API keys.

Use a dedicated Miniflux key. Keys are plain text in root-only profile directories under `/usr/local/apps/rss/accounts`. The USB drive holds feed URLs, cached articles, images and pending changes in `/mnt/us/inkwell-rss`. Removing the app keeps user data. To retire it, sync pending changes, revoke the keys and remove both directories after uninstalling. Books manages reading positions separately.

## Verification

Tested on a Paperwhite 3 running firmware 5.16.2.1.1 and Inkwell 1.2.0.

- Ran the Inkwell installer from the revision above with a temporary install root and the proposed catalog. Installed the published release over HTTPS, checked all five hashes, exercised update with a test version bump and the same payload, then removed it. An unrelated home entry and sample user data survived.
- Ran the ARM navigation tests on the device with a memory framebuffer and synthetic accounts. They also pass under QEMU. The worker suite covers local feeds, Miniflux, offline changes and images.
- An earlier manually installed build launched and exited on the device and opened cached articles in Books. Launch and exit of the release through Settings → Apps on a catalog-enabled image still need testing. PW4 is untested and excluded.
