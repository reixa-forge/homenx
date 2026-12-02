# Privacy

HomeNX has no servers and no accounts, and it collects nothing. It has no analytics, no tracking and no ads.

## What stays on your SD card

Everything HomeNX saves is on your console's SD card, readable by anyone who has the card:

- Settings: `config/CardsNX/`, `config/CardsNX/` and `config/HomeNX/`
- Your Discord sign-in token: `config/CardsNX/discord.json`
- Your SteamGridDB key: `config/CardsNX/home.json`
- The lock screen password, as a salted hash (never the presses themselves): `config/HomeNX/lock_password`
- Downloaded game pictures, and the copies "Save every picture" makes

Deleting those files removes them. Anyone who has your SD card can use the Discord sign-in, so
keep the card safe, or sign out first.

## What leaves your console

HomeNX only connects to the internet for what you use, straight from your console to these services:

| Service | When | What it gets |
|---|---|---|
| GitHub | checking for and downloading updates | the request, your IP address |
| Discord | when you sign in and use Discord | your token and messages, as with any Discord client |
| YouTube Music | when you browse, stream, or download in CardsNX | searches and playback requests |
| SteamGridDB, GameTDB, nlib.cc | game pictures | game names or IDs, your SteamGridDB key |
| Nextendo | the green "playing online" dots | the request |
| ip-api, Open-Meteo | the weather widget | your IP address (for your town), then that town's location |
| Nintendo's Mii Studio | Mii pictures | the Mii's look |
| jsDelivr | emoji in Discord | which emoji |
| Cloudflare | the connection test | test traffic |

Each of those services has its own privacy policy.

## HomeNX Media

CardsNX connects to YouTube Music while browsing, streaming, or downloading. Downloaded
audio and metadata are stored in `config/CardsNX/media/downloads/`. The background service
plays files from the SD card and uses local IPC. It writes diagnostic logs in
`config/CardsNX/media/`.

## The companion app

The companion app is a web page served by the Switch itself, on port 8765 of your home network. Your phone
opens it from the QR code (or the address shown next to it) and talks to the Switch directly. Nothing goes to
any server or cloud service, and the companion needs no account. It uses plain `http`, so what passes between
your phone and the Switch (what's playing, the battery, your games) is not encrypted: anyone on the same Wi-Fi
could read it, so only turn it on at home. The key in the QR code is what lets a phone in; turn the companion
off in CardsNX to stop serving.

## The website

[homenx.pages.dev](https://homenx.pages.dev) is a static site on Cloudflare Pages, with no cookies, no
trackers and no analytics. Cloudflare may log requests as it does for any website.
