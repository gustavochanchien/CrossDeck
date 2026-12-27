# HTML Book Browser

Browse any plain HTML directory listing (Apache, Nginx, Caddy, `python3 -m http.server`)
or web page containing `<a href="...epub">` links directly on your reader and download
books straight to your SD card.

## Setup

1. Copy this folder to `/plugins/html-book-browser/` on your SD card.
2. Create `/plugins/html-book-browser/config.json` with your server URL:

```json
{
  "url": "http://192.168.1.50:8000/"
}
```

If your server requires HTTP Basic authentication, also include `user` and `pass`:

```json
{
  "url": "https://books.example.com/library/",
  "user": "alice",
  "pass": "secret"
}
```

3. Enable **Settings → Connectivity → Plugins**, then open **Home → Plugins → HTML Book Browser**.

## Controls

- **Confirm / Tap** on a folder or HTML page (`>`) navigates into it.
- **Confirm / Tap** on a book (`.epub`, `.xtc`, `.xtch`, `.txt`, `.md`) downloads it to `/Books`.
- **Back** climbs back up the folder history (and exits from the root).

## Quick local test server

On any computer on the same Wi-Fi network, serve a folder of EPUBs with Python:

```sh
cd /path/to/your/books
python3 -m http.server 8000
```

Then set `"url": "http://<your-computer-ip>:8000/"` in `config.json`.

## Multiple bookmarked servers

You can add a `lists` array inside `browse` in `device.json` to keep multiple
HTML book servers in one plugin:

```json
"browse": {
  "format": "html",
  "url": "{cfg.url}",
  "lists": [
    { "title": "Home Server", "url": "{cfg.url}" },
    { "title": "Public Archive", "url": "https://example.org/ebooks/" }
  ]
}
```
