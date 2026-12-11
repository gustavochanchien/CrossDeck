# CrossDeck Offline PWA (Firebase Hosting)

Deploy the **CrossDeck Companion App** over **HTTPS** with a full offline **Service Worker (`sw.js`)**:

1. Visit `https://<your-project>.web.app` once on your phone/laptop and **Add to Home Screen**.
2. Even when your Xteink device is off (or you have no internet), opening the installed PWA works offline:
   - Displays your `localStorage`-saved Hotspot prompt (*"Please turn on your device's Hotspot and connect."*).
   - Lets you convert PDFs/CBZ/EPUBs/photos, parse `.apkg` Anki decks, manage To-Do/QR Wallet, install `.wasm` apps, or cache a 14-day weather forecast while online.
3. Turn on your device's Hotspot (`CrossPoint-Reader`), connect your phone's Wi-Fi to it, and tap **Open X3 Hotspot** (which opens `http://192.168.4.1/` and automatically hands off any cached 14-day weather + clock via the URL `#handoff=` fragment!).

## Deploy

```bash
cd firebase
firebase login
firebase use --add   # pick or create your Firebase project
firebase deploy --only hosting
```

`firebase.json` automatically runs `python3 prepare_hosting.py` before deploy to mirror `../companion-app/` into `firebase/public/` and verify every precached Service Worker asset.
