# CrossDeck User Guide

Welcome to **CrossDeck** — an open-source pocket E-Ink OS built directly on [CrossPoint Reader](https://github.com/crosspoint-reader/crosspoint-reader) and the [FreeInk SDK](https://github.com/Free-Ink/freeink-sdk). This guide outlines hardware controls, the Setup Wizard, Deck Home & Personal Hub, reading features, built-in apps and games, USB-C and Wi-Fi transfers, and settings.

- [CrossDeck User Guide](#crossdeck-user-guide)
  - [1. Hardware Overview](#1-hardware-overview)
    - [Button Layout](#button-layout)
    - [Taking a Screenshot](#taking-a-screenshot)
    - [Control Center and Frontlight](#control-center-and-frontlight)
  - [2. Power, Startup \& Setup Wizard](#2-power-startup--setup-wizard)
    - [Power On / Off](#power-on--off)
    - [First Launch \& Setup Wizard](#first-launch--setup-wizard)
  - [3. Screens](#3-screens)
    - [3.1 Home Screen (Deck Home \& Personal Hub)](#31-home-screen-deck-home--personal-hub)
    - [3.2 Reading Mode](#32-reading-mode)
    - [3.3 Browse Files Screen](#33-browse-files-screen)
    - [3.4 Library Screen](#34-library-screen)
    - [3.5 File Transfer Screen \& USB-C Transfer](#35-file-transfer-screen--usb-c-transfer)
    - [3.5.1 Calibre Wireless Transfers](#351-calibre-wireless-transfers)
      - [Installing the Plugin in Calibre](#installing-the-plugin-in-calibre)
      - [Configuring the CrossPoint Plugin in Calibre](#configuring-the-crosspoint-plugin-in-calibre)
      - [Uploading Books](#uploading-books)
      - [Removing a Book](#removing-a-book)
    - [3.6 Settings](#36-settings)
      - [3.6.1 Display](#361-display)
      - [3.6.2 Reader](#362-reader)
      - [3.6.3 Controls](#363-controls)
      - [3.6.4 System, Library \& Connectivity](#364-system-library--connectivity)
      - [3.6.5 OPDS Servers (Multiple Libraries)](#365-opds-servers-multiple-libraries)
      - [3.6.6 Web Settings (Wi-Fi + OPDS)](#366-web-settings-wi-fi--opds)
      - [3.6.7 KOReader Sync Quick Setup](#367-koreader-sync-quick-setup)
        - [Option A: CrossPoint Sync Server (`sync.crosspointreader.com`, default)](#option-a-crosspoint-sync-server-synccrosspointreadercom-default)
        - [Option B: Legacy Public KOReader Server (`sync.koreader.rocks`)](#option-b-legacy-public-koreader-server-synckoreaderrocks)
        - [Option C: Self-Hosted Server (Docker Compose)](#option-c-self-hosted-server-docker-compose)
        - [Syncing While Reading](#syncing-while-reading)
    - [3.7 Sleep Screen](#37-sleep-screen)
      - [Cover settings](#cover-settings)
      - [Custom images](#custom-images)
      - [Transparent overlay images](#transparent-overlay-images)
    - [3.8 Custom Fonts (SD Card)](#38-custom-fonts-sd-card)
    - [3.9 Built-in Apps, Games \& WASM Apps](#39-built-in-apps-games--wasm-apps)
  - [4. Reading Mode](#4-reading-mode)
    - [Page Turning](#page-turning)
    - [Chapter Navigation](#chapter-navigation)
    - [Auto Page Turn](#auto-page-turn)
    - [Tilt Page Turn (X3 only)](#tilt-page-turn-x3-only)
    - [Links and footnotes](#links-and-footnotes)
    - [Dictionary Lookup](#dictionary-lookup)
    - [System Navigation](#system-navigation)
    - [Supported Languages](#supported-languages)
  - [5. Reader Menu](#5-reader-menu)
    - [5.1 Chapter Selection](#51-chapter-selection)
    - [5.2 Bookmarks](#52-bookmarks)
    - [5.3 Clippings and Highlights](#53-clippings-and-highlights)
  - [6. Current Limitations \& Roadmap](#6-current-limitations--roadmap)
  - [7. Troubleshooting Issues \& Escaping Bootloop](#7-troubleshooting-issues--escaping-bootloop)

## 1. Hardware Overview

CrossDeck supports button-driven ESP32-C3 e-readers (Xteink X3 and X4) as well as ESP32-S3 and ESP32-C61 boards inherited from CrossPoint Reader (X4 Pro, X4 Classic, Seeed reTerminal Sticky, Waveshare 3.97", Metalio E-Ink 4, M5Stack Paper Mono, EEGO Reader A4, BOOX Picco, and OnePage).

### Button Layout

On 4-front-key button devices (such as Xteink X3/X4), CrossDeck's default bottom-edge preset (left to right) is **Left**, **Select (Confirm)**, **Back**, **Right**:

| Location        | Default Buttons (CrossDeck)                          |
| --------------- | ---------------------------------------------------- |
| **Bottom Edge** | **Left**, **Select (Confirm)**, **Back**, **Right**  |
| **Right Side**  | **Power**, **Side Up**, **Side Down**, **Reset**     |

You can switch to the CrossPoint classic layout (**Back**, **Select**, **Left**, **Right**), pick another preset, or remap individual buttons during the **[Setup Wizard](#first-launch--setup-wizard)** or in **[Controls Settings](#363-controls)**.

### Taking a Screenshot

When the Power button and the lower side button (Side Down) are pressed at the same time, it will take a screenshot and save it in the folder `screenshots/`.

Alternatively, while reading a book, press the **Confirm** button to open the reader menu and select **Take screenshot**.

### Control Center and Frontlight

The Control Center is available on all touch devices. Devices with a frontlight also show light controls. The X4 Pro has adjustable brightness and warmth; the Paper Mono has adjustable brightness only.

* **Open the panel:** Swipe down from the top edge of the screen, from almost any screen (Home, Browse Files, Reading Mode, etc.). You can also tap the status bar on Home, Browse Files, or Settings. On devices with a frontlight, drag the brightness slider (and the warmth slider, where available) to adjust the light live, or tap the sun icon to turn it on or off.
* **Quick controls:** The panel has one row of icons: moon for night mode, circular arrows to refresh the screen, an underlined **T** to cycle reading direction, and the Settings Controls pointer to toggle reader touch controls. On builds with Bluetooth support, a fifth button enables or disables the Bluetooth page turner. Its crossed-out icon means disabled. The **T** rotates with the selected direction. A filled toggle means enabled; an outlined toggle means disabled. Refresh and direction always have outlines. Turning reader touch controls off leaves the panel usable. It also stops a center tap from opening the reader menu; swipe down from the top edge to turn touch controls back on. Bluetooth reconnection follows the normal rules after you close the panel; enabling it does not pair a new remote.
* **Quick toggle:** On devices with a frontlight, set **Settings → Controls → Power button → Double click** to **Frontlight** (the default on X4 Pro and EEGO A4), then double-click the **Power** button to turn the frontlight on or off instantly, without opening the panel.

> [!NOTE]
> Frontlight brightness and warmth are intentionally not listed in **[Display Settings](#361-display)** — the swipe panel is the only place to adjust them. The on/off state can also be toggled with the Power-button double-click above.

If the frontlight doesn't come back on after the device wakes from sleep, check **Restore Light on Wake** in **[Display Settings](#361-display)** (on by default). Turning it off is intentional if you'd rather have the light stay off on wake and switch it on yourself each time — but it's easy to forget you changed it.

---

## 2. Power, Startup & Setup Wizard

### Power On / Off

To turn the device on or off, **press and hold the Power button for approximately half a second**.
In **[Controls Settings](#363-controls)** you can configure what a short press of the power button does (by default, **Back / Home** on button-driven devices and **Ignore** on touch devices; you can set it to **Sleep** to put the device to sleep with a short click).

To reboot the device (for example after a firmware update or if it's frozen), press and release the Reset button, and then quickly press and hold the Power button for a few seconds.

### First Launch & Setup Wizard

On a clean first boot, CrossDeck runs the on-device **Setup Wizard** before opening the **[Home](#31-home-screen-deck-home--personal-hub)** screen:

1. **Language** – Choose the interface language.
2. **Front Button Preset** *(4-key button devices)* – Pick a bottom-edge button layout with a live physical-key preview.
3. **Keyboard Style** *(4-key button devices)* – Choose **Standard**, **4-Key Huffman**, or **D-Pad QWERTY**.
4. **Display Mode** – Choose **Efficient Mode** (recommended low-ink outline/triangle UI chrome) or **Standard**.

Press **Back** on the first step to skip the wizard and keep the defaults. Upgrades from an existing `settings.json` skip the wizard automatically, and you can re-run it at any time from **Settings → System → Setup Wizard**.

> [!NOTE]
> On subsequent restarts after setup is complete, the firmware will automatically reopen the last book you were reading.

---

## 3. Screens

### 3.1 Home Screen (Deck Home & Personal Hub)

The Home screen is the main entry point to CrossDeck. By default, CrossDeck uses the **Deck** UI theme, which combines reading and Personal Hub access on one screen:

- **Continue Reading hero card** at the top (showing the most recently opened book cover, title, author, and reading progress; navigate horizontally through recent books or press **Resume** / **Confirm** to jump straight back in).
- **Glance strip** summarizing your Anki due/streak status, open To-Do tasks, and (when opted in under **Settings → Connectivity → Weather**) current local weather.
- **Six quick-launch tiles:** **Library**, **Apps**, **File Transfer**, **Files**, **Anki**, and **Settings**.

You can switch to **Classic**, **Lyra**, **Lyra Extended** (3 recent covers), **RoundedRaff**, or **Cover Grid** (on supported boards) in **Settings → Display → UI Theme**. Every theme includes an **Apps** entry that opens the App Drawer. When saved reading progress is available, Lyra shows the percentage and a progress bar below the book title and author.

### 3.2 Reading Mode

See [Reading Mode](#4-reading-mode) below for more information.

### 3.3 Browse Files Screen

The Browse Files screen acts as a file and folder browser. The full path to the current directory is shown at the top of the screen. File extensions are displayed alongside each filename (turn off **Show File Extensions** in **Settings → System** to give names the full row; files that differ only by extension, such as `book.epub` and `book.xtc`, then look alike), and directories are shown with brackets (e.g. `[folder-name]`). Hidden directories (those beginning with `.`) are also visible.

* **Navigate List:** Use **Left** (or **Side Up**), or **Right** (or **Side Down**) to move the selection cursor up and down through folders and books. You can also long-press these buttons to scroll a full page up or down.
* **Open Selection:** Press **Confirm** to open a folder or start reading a selected book. Selecting a `.bmp` file will open the image viewer.
* **Delete Files or Folders:** Hold and release **Confirm** to delete the selected file or folder. You will be given an option to either confirm or cancel. Multiple files can be selected for deletion in a single operation.
* **Rename or Move:** Files can be renamed or moved to a different folder from within the browse screen.

### 3.4 Library Screen

The Library indexes up to 4,096 supported books on the SD card and shows their titles and authors without requiring you to remember their folders. Its three tabs provide different views. An arrow beside the active tab shows the sort direction:

- **Recent** shows the books you opened most recently (up to ten) at the top, followed by the rest of the library ordered by when each file arrived on the card. Down shows the newest first; up shows the oldest files first, without the opened books on top. With **Hide New Files in Recent** turned on, the tab lists only the books you opened: down shows the most recently opened first, and up shows the least recently opened first. The setting applies only while no search is active; search results include books you have not opened.
- **Title** groups books by the first letter of the title. Up sorts A-Z and down sorts Z-A. Titles beginning with numbers or punctuation appear under `#`; letters from non-English scripts, including Hebrew, have their own groups.
- **Author** groups books by author. Up sorts A-Z and down sorts Z-A.

`My Clippings.txt` and `crash_report.txt` are not listed in the Library. They remain available in the file browser.

On a button-only device:

- Use **Up/Down** or **Left/Right** to move one row at a time. Hold a direction to move a page at a time.
- Press **Confirm** to open the selected book.
- Press **Back** from the book list to focus the tabs. While the tabs are focused, press **Confirm** to switch to the next tab, hold **Confirm** to reverse the sort direction, press **Up** to open Search, or press **Down** to return to the list.
- In the Recent view, hold **Confirm** on a book to open its options: **Open**, **Remove from Recents** (opened books only), **Delete**, and **Refresh Library**.
- In the Title or Author views, hold **Confirm** on a book to collapse the list to its letter or author groups. The matching group remains selected. Press **Confirm** to enter a group, or **Back** to restore the exact book and position you came from.
- While a search is active in the Title or Author views, hold **Confirm** on a book to delete it. Press **Back** to clear the search.

On a touch device, tap tabs, books, and the Search icon directly. Tap the active tab again to reverse its sort direction. Swipe up or down to scroll. Long-press a book in the Recent view to open its options. Long-press a book in a Title or Author view to collapse to the group list, then tap a group to expand it. Swipe a row sideways to reveal a delete button. Tap the refresh icon in the header to rebuild the index.

The index is created automatically the first time the Library is opened, and it is rebuilt after books are added through file transfer. To pick up other file changes or updated metadata, choose **Refresh Library** from a Recent book's options, or tap the refresh icon on a touch device. **Settings → Library → Refresh Library** does the same from any device, including when the Library shows no books. The **Use Book Metadata** setting controls whether the index reads titles and authors stored inside books.

### 3.5 File Transfer Screen & USB-C Transfer

The File Transfer screen allows you to upload and manage files on the device. When you enter the screen, choose **Join a Network**, **Calibre Wireless**, **Create Hotspot**, or a wired USB-C option:

- **USB Transfer** *(ESP32-C3 / Xteink X3 & X4 and other non-USB-MSC boards)*: Streams files over USB-C using the crash-safe `XUSB` v1 protocol without ejecting the microSD card. Connect a data-capable USB-C cable and open **CrossDeck Web Studio** (`https://gustavochanchien.github.io/CrossDeck/`) in Chrome, Edge, or Brave (under **Apps & SD Manager → Connect via USB-C**), or use the desktop CLI (`scripts/crossdeck_usb_mount.py`). On exit, CrossDeck automatically marks the Library index dirty and reloads modified settings, apps, and fonts. See [docs/usb-serial-transfer.md](./docs/usb-serial-transfer.md).
- **USB Drive** *(ESP32-S3 boards with USB-OTG such as X4 Pro, X4 Classic, Waveshare 3.97", Metalio E-Ink 4, Paper Mono, EEGO A4, and BOOX Picco)*: Exports the microSD card as a standard USB Mass Storage drive and reboots back to normal USB Serial mode when you exit.
- **Create Hotspot**: Starts a **WPA2-protected** Wi-Fi network named `CrossDeck-XXXX` (where `XXXX` is a random id made on first use; customize it in **Settings → Connectivity → Hotspot Name**). A random 12-character passphrase is generated every session and shown on screen with a QR code.
- **Join a Network**: Joins a saved Wi-Fi network and serves the Companion PWA (if installed at `/.crossink/app/`) or the built-in portal (`/legacy`, `/files`, `/settings`, `/fonts`, `/plugins`) plus **WebDAV** on port 80 and fast WebSocket uploads on port 81.
- **OPDS Browser**: Opens your OPDS catalogs; with no server configured it opens the server list so you can add one (see [OPDS Servers](#365-opds-servers-multiple-libraries)). On non-Deck themes, when the plugin system is off and a server is configured, OPDS Browser also appears on the Home screen.

See the [web server docs](./docs/webserver.md) and [webserver endpoints reference](./docs/webserver-endpoints.md) for connection, WebDAV, and `curl` details.

The web interface also supports **WebDAV**, allowing you to mount the device as a network drive and manage files directly from your computer's file manager.

Download links for files already on the device are available in the web interface, so you can retrieve books or screenshots over Wi-Fi without connecting a cable.

A **Wi-Fi signal strength indicator** (dBm) is displayed on-screen during joined-network web server sessions.

> [!TIP]
> Advanced users can also manage files programmatically or via the command line using `curl`. See the [web server docs](./docs/webserver.md) for details.
> [!TIP]
> If your EPUBs have compatibility issues, you can run the built-in **EPUB Optimizer** directly from the device to clean up and reprocess books for better rendering.

### 3.5.1 Calibre Wireless Transfers

CrossPoint supports sending books from Calibre using the CrossPoint Reader device plugin.

#### Installing the Plugin in Calibre

If you don't already have the plugin installed:

1. Head to https://github.com/crosspoint-reader/calibre-plugins/releases to download the latest version of the crosspoint_reader plugin.
2. Download the zip file.
3. Open Calibre → Preferences → Plugins → Load plugin from file → Select the zip file.
4. Restart Calibre.

#### Configuring the CrossPoint Plugin in Calibre
1. In Calibre select Preferences.
2. In the Preferences dialog select Plugins.
3. In Plugins search for "crosspoint".
4. Click on "Customize plugin".
5. Update the value for "Host" to match the IP for your device.
6. Leave the other settings as they are.
7. [optional] Modify the "Upload path" to point to a subfolder other than the root "/" folder. Enter this as a path relative to the root folder. Example: `/mybooks`
8. Restart Calibre.

<img width="420" height="385" alt="Image" src="https://github.com/user-attachments/assets/01fc7e33-a9a7-48ba-9e26-2e68d1f9daec" />

#### Uploading Books

To upload a book using the CrossPoint plugin in Calibre:

1. On the device: File Transfer -> Calibre Wireless, then join a network.
2. Select one or more books.
3. Right-click on that selection.
4. Select "Send to Device" > "Send to main memory"

The CrossPoint plugin will connect to your device, create a folder for the book's author in the root folder (or the folder you configured for the plugin), then copy the book into that folder.

<img width="783" height="310" alt="Image" src="https://github.com/user-attachments/assets/741b0909-2e1d-4f16-8af0-2c43fbda5ce6" />

#### Removing a Book

Books cannot be removed from your device through Calibre. Use the web interface instead.

### 3.6 Settings

Settings are grouped into **System**, **Display**, **Reader**, **Controls**, **Library**, and **Connectivity**.

- **System**: Language, Keyboard Layouts, Setup Wizard, Keyboard Style (button devices), Show Hidden Files, Show File Extensions, Clock (RTC boards), Check for Updates, SD Firmware Update, and About.
- **Display**: Sleep Screen, Sleep Screen Cover Mode, Sleep Screen Cover Filter, Sleep Screen Refresh, Quick Resume on Timeout, Hide Battery %, Refresh Frequency, UI Theme, UI Font, Efficient Mode, Sunlight Fading Fix (X3/X4), Fast UI Refresh (X3), Restore Light on Wake (frontlight boards), Night Mode, and Time to Sleep.
- **Reader**: Text Settings (font family/size, spacing, margins, alignment, styles, hyphenation, anti-aliasing), Manage Fonts, Reading Orientation, Images, Reader Menu Style, Dictionary & Save Vocabulary Lookups (when a dictionary is installed), Daily Reading Goal, Customise Status Bar, and Clear Reading Cache.
- **Controls**: Global front/side button layouts, Remap Front Buttons, Per-App Controls, Reader Side Keys, board-specific haptics/slide-switch/tilt options, and submenus for Home button, Taps and gestures, Power button, and More button options.
- **Library**: Use Book Metadata, Hide New Files in Recent, Clear Read Books from Recent List, Move Finished Books to Read Folder, and Refresh Library.
- **Connectivity**: Wi-Fi Networks, Bluetooth Page Turner, CrossPoint Sync, OPDS Servers, Plugins, Weather (opt-in), and Hotspot Name.

#### 3.6.1 Display

- **Sleep Screen**: Which sleep screen to display when the device sleeps:
  - "Dark" (default) - The default dark logo sleep screen
  - "Light" - The default sleep screen on a white background
  - "Custom" - Custom images from the SD card; see [Sleep Screen](#37-sleep-screen) below
  - "Cover" - The book cover image
  - "Cover + Custom" - The book cover image while actively reading, falling back to "Custom" otherwise
  - "None" - A blank screen
  - "Quick resume" - Keeps the last page read visible with a moon icon on the edge of the screen for instant wake-and-read
  - "Transparent" - A transparent overlay image drawn over the current screen; see [Sleep Screen](#37-sleep-screen) below
  - "Cover + Transparent" - The transparent overlay drawn over the cover of the last opened book, falling back to "Transparent" if there is no book cover
  - "Daily Dashboard" - CrossDeck's wake-ready standby dashboard combining currently reading info, Anki/To-Do glance info, daily quotes/vocabulary from `/quotes`, and optional 14-day weather (with automatic midnight RTC refresh when available)
- **Sleep Screen Cover Mode**: How to display the book cover or custom sleep image:
  - "Fit" (default) - Scale the image to fit centered on the screen, padding with white borders as necessary
  - "Crop" - Scale the image and crop to fill the screen
- **Sleep Screen Cover Filter**: What filter is applied to the book cover when "Cover" sleep screen is selected:
  - "None" (default) - Grayscale conversion
  - "Contrast" - Black & white without grayscale conversion
  - "Inverted" - Inverted black & white
- **Sleep Screen Refresh** *(boards where fast and complete sleep cleans differ)*: Choose **Fast** (default, single-pass half clean) or **Complete** (full-waveform clean to clear faint ghosting before sleep).
- **Quick Resume on Timeout**: Automatically use the **Quick resume** sleep screen when sleeping due to inactivity (**Display → Time to Sleep**). Options are "OFF" (default) or "ON".
- **Hide Battery %**: Configure where to suppress the battery percentage next to the battery icon:
  - "Never" (default) - Always show battery percentage
  - "In Reader" - Hide percentage while reading
  - "Always" - Always hide battery percentage
- **Refresh Frequency**: How often the screen performs a full refresh while reading to clear ghosting; options are every **1**, **5**, **10**, **15** (default), **30** pages, or **Never**.
- **UI Theme**: Choose the home screen and chrome style:
  - "Deck" (default) - The CrossDeck Personal Hub home: Continue Reading hero card, glance strip (Anki, To-Do, optional Weather), and 6 tiles (**Library**, **Apps**, **File Transfer**, **Files**, **Anki**, **Settings**)
  - "Classic" - Original CrossPoint theme
  - "Lyra" - Rounded elements and menu icons
  - "Lyra Extended" - Lyra showing 3 recent books on Home
  - "RoundedRaff" - Rounded theme with additional visual styling
  - "Cover Grid" *(supported boards)* - Grid of recent book covers on Home

  Every theme's Home includes an **Apps** entry that opens the App Drawer.
- **UI Font**: Choose the font used for menus, library titles, and interface text. See [Menu Fonts](docs/sd-card-fonts.md#menu-fonts).
- **Efficient Mode**: Opt-in low-ink UI mode ("OFF" default, "ON" recommended in Setup Wizard) using crisp outline cards, triangle selection pointers, and zero-dither chrome to cut partial-refresh ink churn.
- **Sunlight Fading Fix** *(Xteink X3/X4)*: Software compensation for grayscale fading in direct sunlight; "OFF" (default) or "ON".
- **Fast UI Refresh** *(Xteink X3 only)*: Opt-in shortened single-phase Turbo UI LUT with automatic ~1.2 s idle settle pass for faster menu navigation; "OFF" (default) or "ON".
- **Restore Light on Wake** *(frontlight boards)*: Re-apply the previous frontlight on/off state when waking from sleep; "ON" (default) or "OFF".
- **Night Mode**: Invert display polarity (dark background, light text) across all screens; "OFF" (default) or "ON".
- **Time to Sleep**: Duration of inactivity before auto-sleep, adjustable from **1 to 30 minutes** in 1-minute steps (**10 minutes** default), or **Never**.

> [!NOTE]
> Reader status bar options live in **Settings → Reader → Customise Status Bar** (not under Display).

#### 3.6.2 Reader

Typography and layout controls are grouped under **Settings → Reader → Text Settings** (also reachable directly from the Reader Menu):

- **Reader Font Family**: Built-in **Noto Sans** (default) plus installed SD-card font families.
- **Reader Font Size**: Point size; built-in and direct TTF/OTF/TTC fonts offer **12**, **14** (default), **16**, and **18 pt**. A `.cpfont` family offers the sizes installed for that family.
- **Reader Line Spacing**: Space added between lines, as a percentage of font size: **0%**, **+10%**, **+20%** (default), **+30%**, **+45%**, **+60%**, or **+75%**.
- **Word Spacing**: Space width between words from **50%** to **200%** in 25% steps (**100%** default).
- **Character Spacing**: Additional inter-character tracking from **-2** to **+2 px** (**0** default).
- **Horizontal Margin** / **Vertical Margin**: Independent left/right and top/bottom reading margins from **5** to **40 px** in 5 px steps (**5 px** default).
- **Reader Paragraph Alignment**: **Justified** (default), **Left**, **Center**, **Right**, or **Book's Style** (follows the book's CSS alignment).
- **Embedded Style**: Use the EPUB's embedded HTML/CSS styling; **ON** (default) or **OFF**.
- **Publisher Fonts** *(PSRAM boards with vector-font support, under Text Settings → Style; requires Embedded Style ON)*:
  - **Off**: Always use your selected reading font.
  - **Ignore Body Font** (default): Keep your selected reading font for body text while allowing other embedded fonts from the book.
  - **All Text**: Use the book's embedded fonts wherever specified and supported, falling back to your reading font.
- **Focus Reading**: Bolds the first part of each word to create visual fixation points; **OFF** (default) or **ON**.
- **Hyphenation**: Soft-hyphenate words across line breaks; **OFF** (default) or **ON**. Korean text wraps only at spaces when OFF, and may also wrap between syllables or at Latin/digit/bracket boundaries when ON (no hyphen drawn).
- **Extra Paragraph Spacing**: Add vertical spacing between paragraphs; **ON** (default) or **OFF**.
- **Paragraph Indentation**: First-line paragraph indentation from **0 to 5 spaces** (**2** default).
- **Text Anti-Aliasing**: Smooth grayscale edges on reading text (slightly slower page turns); **ON** (default) or **OFF**.

Additional entries directly in **Settings → Reader**:

- **Manage Fonts**: Browse, download, and manage SD-card font families (see [Custom Fonts (SD Card)](#38-custom-fonts-sd-card)).
- **Reading Orientation**: **Portrait** (default), **Landscape CW**, **Portrait 180°**, or **Landscape CCW**.
- **Images**: How embedded JPG/PNG/GIF images in EPUBs are shown (GIFs show only the first frame; interlaced GIFs are unsupported):
  - **Display** (default): Grayscale images (adds a grayscale refresh on image pages).
  - **Placeholder**: Show alt text in place of the image.
  - **Suppress**: Omit images.
  - **Black & White**: Dithered 1-bit images (turns at text speed with no extra grayscale refresh).
- **Reader Menu Style**: Choose **List** (default full-screen menu) or **Toolbar** (top/bottom overlay bars with Contents / Text / More bottom sheets).
- **Dictionary** *(shown only when at least one dictionary folder exists under `/dictionaries/`)*: Select the StarDict dictionary for word lookups, or **None** (see [docs/dictionary.md](docs/dictionary.md)).
- **Save Vocabulary Lookups** *(shown when a dictionary is installed)*: Save looked-up words to vocabulary history; **OFF** (default) or **ON**.
- **Daily Reading Goal**: Daily reading target displayed in Reading Stats — **Off** (default), **10 min**, **20 min**, **30 min**, **45 min**, or **60 min**.
- **Customise Status Bar**: Live-preview editor with **Layout Preset** (**Button Guides** [default on 4-key button boards], **Standard** [default on touch], **Clean**, **Progress Bar**, **Hide**, or **Custom**) plus individual controls for **Button Guides** (*Off* / *Compact* / *Bottom Row* on 4-key button boards), **Chapter Page Count**, **Book Progress Percentage**, **Progress Bar** (*Book* / *Chapter* / *Hide*), **Progress Bar Thickness** (*Thin* / *Medium* / *Thick*), **Title** (*Book* / *Chapter* / *Hide*), **Battery**, **XTC Status Bar** (*Hide* / *Bottom* / *Top*), and **Clock** (*Hide* / *Right* / *Left* on RTC boards).
- **Clear Reading Cache**: Clears cached book layouts and saved reading positions (keeps bookmarks, clippings, and settings).

#### 3.6.3 Controls

**Settings → Controls** puts the primary global button settings right at the top, with device-specific options and secondary submenus (**Home button**, **Taps and gestures**, **Power button**, **More button options**) below. See [docs/controls.md](docs/controls.md) for X4 Pro Home-button and double-click details.

- **Front Buttons (All)** *(4-key button devices)*: Choose a bottom-edge layout preset — **Left / Sel / Back / Right** (CrossDeck default), **Left / Back / Sel / Right**, **Back / Sel / Left / Right** (CrossPoint classic), **Left / Right / Back / Sel**, **Back / Sel / Right / Left**, or **Custom**.
- **Side Keys (All)**: Choose how side buttons navigate menus — **Auto** (default: Left/Right on opposite-edge boards like X3, Up/Down on stacked-side boards like X4), **Left / Right**, or **Up / Down**.
- **Remap Front Buttons** *(4-key button devices)*: Customise the function of each physical bottom-edge button individually.
- **Per-App Controls**: Override button navigation mappings for specific built-in apps.
- **Layout (reader only)**: Side button order while reading — **Prev/Next** (default), **Next/Prev**, **Disabled**, **Next/Next** (both turn forward), or **Prev/Prev** (both turn back).
- **Vibration & Haptic Intensity** *(boards with haptics)*: **Touch**, **Touch + Page**, or **Off** (default), and intensity (**Low**, **Medium**, **High**).
- **Slide Switch** *(BOOX Picco)*: Bind the hardware slide switch to **Frontlight** (default), **Night Mode**, or **Touch controls while reading**.
- **Tilt Page Turn** *(Xteink X3 / IMU boards)*: **Off** (default), **Normal**, or **Inverted**.
- **Taps and gestures** *(touch devices)*:
  - **Touch controls while reading**: Master toggle (**ON** default).
  - **Touch Word Selection**: **Off**, **Long Press**, or **Standard** (default).
  - **Touch Palm Margin**: Outer bezel palm-rejection zone — **Off** (default), **12 px**, or **24 px**.
  - **Next Page Gesture** / **Previous Page Gesture**: **Tap and Swipe**, **Tap Only**, **Swipe Only** (default), **Inverted Tap**, or **Disabled**.
  - **Show Reader Menu** *(boards with a capacitive Home key)*: **Off**, **Tap** (default), or **Swipe Up**.
- **Power button → Short click**: Action for a short press of the power button:
  - Default is **Back / Home** on button-driven boards (X3/X4) and **Ignore** on touch boards.
  - Options: **Ignore**, **Sleep**, **Page Turn**, **Refresh**, **Links and Footnotes**, plus **Back / Home** and **Create Clipping** on button-only boards (or **Confirm** on touch boards, and **Bookmark**, **CrossPoint Sync**, and **Reader Menu** on touch boards without a home key and EEGO A4).
- **Power button → Double click** *(all boards where Power is not Confirm)*: Same actions as Short click plus **Frontlight** on frontlit boards (defaults to **Frontlight** on X4 Pro and EEGO A4, **Ignore** elsewhere).
- **More button options**:
  - **Orient Front Buttons** *(button-only devices)*: Rotate front-button directions with reading orientation (**OFF** default).
  - **Orient Side Buttons**: Reverse the reader's **Layout (reader only)** in both landscape modes (**OFF** default; normal portrait always keeps the layout and Portrait 180° always reverses it; `Next/Next`, `Prev/Prev`, and `Disabled` are unchanged).
  - **Short Back to File Browser** *(button-only devices)*: Swaps short and long Back press while reading so short Back opens Browse Files and long Back goes Home (**OFF** default).
  - **Page turn long press**: Action when holding a page-turn button while reading — **Off** (default), **Chapter Skip** (hold Next for next chapter, Previous for chapter start / previous chapter), or **Orientation Change** (rotate reading orientation).
  - **Menu long press** *(button-only devices; hidden on touch boards)*: Function bound to holding **Confirm** while reading an EPUB (a short press always opens the Reader Menu):
    - **Disabled** (default) - Long-press is ignored; only short-press opens the Reader Menu.
    - **Bookmark** - Hold Confirm (~0.4 s) to toggle a bookmark on the current page.
    - **CrossPoint Sync** - Hold Confirm (~1 s) to launch KOReader Sync directly.
    - **Dictionary** - Hold Confirm (~0.4 s) to start dictionary word selection on the current page.
    - **Create Clipping** - Hold Confirm (~0.4 s) to start clipping selection on the current page.
    - **Links and Footnotes** - Hold Confirm (~0.4 s) to open link selection (or return to the previous location after following a link).
    - **Reader Menu** *(only on boards with a Home key)*.

#### 3.6.4 System, Library & Connectivity

- **Language** (**Settings → System**): Set the UI language. CrossDeck builds with **35 languages**: Arabic, Azerbaijani, Belarusian, Bosnian, Bulgarian, Catalan, Czech, Danish, Dutch, English, Finnish, French, German, Hebrew, Hungarian, Indonesian, Italian, Kazakh, Lithuanian, Norwegian Bokmål, Orangutan, Persian, Polish, Portuguese (Brazil), Portuguese (Portugal), Romanian, Russian, Slovak, Slovenian, Spanish, Swedish, Turkish, Ukrainian, Valencian, and Vietnamese.
- **Keyboard Layouts** (**Settings → System**): Choose which character layouts are available on the on-screen keyboard.
- **Setup Wizard** (**Settings → System**): Re-run the first-boot setup wizard at any time.
- **Keyboard Style** (**Settings → System**, button devices): **Standard** (default), **4-Key Huffman**, or **D-Pad QWERTY**.
- **Show Hidden Files / Show File Extensions** (**Settings → System**): Control dotfile visibility (OFF default) and filename extension display (ON default) in Browse Files.
- **Clock** (**Settings → System**, RTC boards): Set timezone, DST rule, 12/24-hour format, header clock visibility, and NTP sync.
- **Check for updates / SD Firmware Update** (**Settings → System**): Check for CrossDeck releases over Wi-Fi (every download is verified against the release SHA-256 digest and rolls back automatically if the new image fails to boot) or flash a `firmware.bin` placed on the SD card. Neither option is available on the BOOX Picco, which is updated over USB.
- **About** (**Settings → System**): Shows hardware, firmware version, and storage info. On EEGO Reader A4, also shows the factory UID (or **Error** if unreadable).
- **Library Settings** (**Settings → Library**):
  - **Use Book Metadata** (ON default): Read embedded titles/authors when building the Library index; turn off to use filenames for faster rebuilds.
  - **Hide New Files in Recent** (OFF default): Restrict the Library's Recent tab to opened books only.
  - **Clear Read Books from Recent List** (OFF default): Remove finished books from Recent Books when reaching the End-of-Book screen.
  - **Move Finished Books to Read Folder** (OFF default): Move finished EPUBs to `/Read/`.
  - **Refresh Library**: Rescan the SD card for books while preserving arrival history.
- **Wi-Fi Networks** (**Settings → Connectivity**): Connect to and manage saved 2.4 GHz Wi-Fi networks.
- **Bluetooth Page Turner** (**Settings → Connectivity**): Enable Bluetooth, then open **Scan for Remotes** to connect a page turner. **Paired Remotes** lists saved remotes; selecting a row marked **Forget** removes it. Once connected, open **Map Buttons**, choose a page, chapter, Confirm, Back, reader menu, or clipping action, and press the remote button within 15 seconds. Release the button within 15 seconds: a hold of at least 0.7 seconds is mapped separately from its tap. If the remote never reports a release, learning waits 15 seconds and saves the press as a tap. Hold Confirm on an action, or long-press its row, to clear it. Back cancels learning or returns to the Bluetooth menu. Mapping is optional: without custom mappings, the default remote controls remain available. Each button gesture maps to one action; assigning it again replaces its previous action. Confirm and Back act like the device buttons while reading and in the reader list menu. Next/Previous Page navigate items while a reader menu is open and turn pages when it is closed. Bluetooth can also be toggled from the reader list menu or the toolbar's **More** menu.
- **CrossPoint Sync** (**Settings → Connectivity**): Sync book progress (and optional bookmarks/clippings/sessions) with CrossPoint Sync or a compatible KOSync server. **Smart sync** is the default for new configurations; existing migrated files keep **Ask every time**.
- **OPDS Servers** (**Settings → Connectivity**): Manage up to 8 OPDS [(Open Publication Distribution System)](https://en.wikipedia.org/wiki/Open_Publication_Distribution_System) catalogs. See [OPDS Servers (Multiple Libraries)](#365-opds-servers-multiple-libraries).
- **Plugins** (**Settings → Connectivity**): Enable or disable SD-card plugins. Clean installs start disabled; upgrades with existing plugins stay enabled automatically. Disabling plugins keeps all plugin files on the SD card but stops discovery and execution until re-enabled.
  - Enabling plugins adds **Plugins** to the Home screen (non-Deck themes) and exposes the **Plugins** tab in the built-in web UI.
  - Open **Plugins** to view installed plugins. Hold **Confirm** for 1 s (or long-press on touch) to uninstall a plugin. If Plugin Hub is not installed and not hidden, selecting its row offers **Install** (over Wi-Fi), **Hide**, or **Cancel**; re-enabling Plugins restores a hidden prompt.
  - Manual installation: extract `pluginhub` from [crosspoint-plugin-hub releases](https://github.com/crosspoint-reader/crosspoint-plugin-hub/releases) into `/.crosspoint/plugins/pluginhub/`, `/plugins/pluginhub/`, or `/.plugins/pluginhub/`.
- **Weather** (**Settings → Connectivity**): Opt-in 14-day Open-Meteo weather sync and display on Deck Home & Daily Dashboard sleep screen (**OFF** default on clean installs; automatically enabled on upgrade if `/.crossink/weather.json` already exists).
- **Hotspot Name** (**Settings → Connectivity**): Customize the suffix of the `CrossDeck-<id>` Wi-Fi hotspot SSID.

#### 3.6.5 OPDS Servers (Multiple Libraries)

CrossPoint supports saving multiple OPDS servers and switching between them when browsing catalogs. Browse them from **OPDS Browser** on the Home screen (plugin system off and a server saved), otherwise from **File Transfer -> OPDS Browser**.

1. Open **Settings -> Connectivity -> OPDS Servers**.

2. Select **Add Server** to create a new entry, or select an existing server to edit it.

3. Configure these fields:
   
   - **Server Name**: Optional display name (for example, "Home Calibre" or "Public Catalog").
   
   - **OPDS Server URL**: Full catalog root URL (for Calibre Content Server, usually ends with `/opds`).
   
   - **Username / Password**: Optional credentials for authenticated servers.

4. Use **Delete Server** inside a server entry to remove it.

Behavior notes:

- You can store up to 8 OPDS servers.
- OPDS authentication supports HTTP Basic auth. If you use Calibre Content Server with authentication enabled, set it to Basic (not Digest).

You can also manage OPDS servers from the web interface while in File Transfer mode:

1. Connect to the device web UI.
2. Open `http://<device-ip>/settings`.
3. Use the **OPDS Servers** card to add, edit, or delete entries.

For web-based Wi-Fi network management, see [Web Settings (Wi-Fi + OPDS)](#366-web-settings-wi-fi--opds).

#### 3.6.6 Web Settings (Wi-Fi + OPDS)

While in **File Transfer** mode, the web settings page includes management cards for both **Wi-Fi Networks** and **OPDS Servers**.

1. On device: open **File Transfer** and connect through **Join a Network** or **Create Hotspot**.
2. In a browser, open `http://<device-ip>/settings` or `http://crosspoint.local`.
3. In **Wi-Fi Networks**, add, edit, or delete saved network entries (SSID + optional password).
4. In **OPDS Servers**, add, edit, or delete OPDS catalogs.

Behavior notes:

- Passwords are never shown back in the web UI after saving.
- Leaving Password blank while editing keeps the existing saved password unchanged.
- The web UI can save hidden-network SSIDs, but connecting to hidden networks still depends on the device-side Wi-Fi connection flow.

#### 3.6.7 KOReader Sync Quick Setup

CrossPoint can sync reading progress with KOReader-compatible sync servers.
It also interoperates with KOReader apps/devices when they use the same server and credentials.

**Server Type** controls which progress and metadata format CrossPoint sends:

- **CrossPoint** - For the default service or a self-hosted CrossPoint-compatible sync server. Sends standard KOReader progress plus CrossPoint's richer reading position when available.
- **KoSync** - For standard KOReader Sync servers such as `sync.koreader.rocks` or `koreader/kosync`. Uses the strict standard payload without CrossPoint-specific rich position data.
- **Other** - For custom servers that explicitly support CrossPoint's enhanced payload. Rich position is enabled, and when **Send Metadata** is on CrossPoint may also send recognized ISBN, ASIN, series name, and series index in addition to title/author metadata.

**Send Metadata** remains the privacy switch for bibliographic data. Turn it off if you want to sync progress without sending title, author, ISBN/ASIN, or series information.

##### Option A: CrossPoint Sync Server (`sync.crosspointreader.com`, default)

When **Sync Server URL** is left empty, CrossPoint uses the free CrossPoint sync server at `https://sync.crosspointreader.com`. It speaks the standard KOReader sync protocol (so KOReader apps can use it too). CrossPoint records page starts as chapter-content offsets and sends the corresponding standard KOReader XPath, so devices with different fonts or layouts can return to the same text.

1. On each CrossPoint device:

   - Go to **Settings -> Connectivity -> CrossPoint Sync**.

   - Set **Username** and **Password** (enter the plain password; CrossPoint sends the MD5 `x-auth-key` hash for KOSync and only attaches HTTP Basic auth over verified `https://` connections for Calibre-Web-Automated compatibility — use the same credentials on all devices).

   - Leave **Sync Server URL** empty (or set it to `https://sync.crosspointreader.com`).

   - Set **Server Type** to **CrossPoint**.

   - On the first device, run **Sign Up** once to create the account directly from the device. On every other device, just run **Authenticate**.

Accounts are per server. Existing `sync.koreader.rocks` credentials do not exist on the CrossPoint server; either sign up again with the same username/password or use Option B to keep using the legacy server.

##### Option B: Legacy Public KOReader Server (`sync.koreader.rocks`)

Use this if you already sync KOReader devices against the official public server.

1. On each CrossPoint device:

   - Go to **Settings -> Connectivity -> CrossPoint Sync**.

   - Set **Sync Server URL** to `https://sync.koreader.rocks` (required; an empty URL now points at the CrossPoint server instead).

   - Set **Server Type** to **KoSync**.

   - Set **Username** and **Password** to your existing KOReader Sync credentials.

   - Run **Authenticate**.

2. If you do not have an account yet, run **Sign Up** on the device, or register once with curl:

```bash
USERNAME="user"
PASSWORD="pass"
PASSWORD_MD5="$(printf '%s' "$PASSWORD" | openssl md5 | awk '{print $2}')"

curl -i "https://sync.koreader.rocks/users/create" \
  -H "Accept: application/vnd.koreader.v1+json" \
  -H "Content-Type: application/json" \
  --data "{\"username\":\"$USERNAME\",\"password\":\"$PASSWORD_MD5\"}"
```

When this returns `HTTP 402` with `{"code":2002,"message":"Username is already registered."}`, pick a different username or use that existing account.

##### Option C: Self-Hosted Server (Docker Compose)

1. Start a sync server:

```bash
mkdir -p kosync-quickstart
cd kosync-quickstart

cat > compose.yaml <<'YAML'
services:
  kosync:
    image: koreader/kosync:latest
    ports:
      - "7200:7200"
      - "17200:17200"
    volumes:
      - ./data/redis:/var/lib/redis
    environment:
      - ENABLE_USER_REGISTRATION=true
    restart: unless-stopped
YAML

# Docker
docker compose up -d

# Podman (alternative)
podman compose up -d
```

> [!NOTE]
> `ENABLE_USER_REGISTRATION=true` is convenient for first setup. After creating your users, set it to `false` (or remove it) to avoid unexpected registrations.

2. Verify the server:

```bash
curl -H "Accept: application/vnd.koreader.v1+json" "http://<server-ip>:17200/healthcheck"
# Expected: {"state":"OK"}
```

3. Register a user once.
   CrossPoint authenticates against KOReader Sync (`koreader/kosync`) using an MD5 key, so register using the MD5 of your password:

> [!WARNING]
> Sending a reusable MD5-derived password over plain HTTP is insecure.
> Create unique sync-only credentials and do not reuse main account passwords.
> Prefer `https://<server-ip>:7200` whenever traffic leaves a fully trusted LAN or when using untrusted networks.
> Use `curl -k` only for self-signed certificate testing.

```bash
USERNAME="user"
PASSWORD="pass"
PASSWORD_MD5="$(printf '%s' "$PASSWORD" | openssl md5 | awk '{print $2}')"

curl -i "http://<server-ip>:17200/users/create" \
  -H "Accept: application/vnd.koreader.v1+json" \
  -H "Content-Type: application/json" \
  --data "{\"username\":\"$USERNAME\",\"password\":\"$PASSWORD_MD5\"}"
```

If this returns `HTTP 402` with `{"code":2002,"message":"Username is already registered."}`, the account already exists.

4. On each CrossPoint device:
   
   - Go to **Settings -> Connectivity -> CrossPoint Sync**.
   
   - Set **Username** and **Password** (enter the plain password; CrossPoint sends the MD5 `x-auth-key` hash for KOSync and only attaches HTTP Basic auth over verified `https://` connections for Calibre-Web-Automated compatibility — use the same credentials on all devices).
   
   - Set **Sync Server URL** to `http://<server-ip>:17200`.

   - Set **Server Type** to **KoSync**.
   
   - Run **Authenticate**.

If you use the HTTPS listener, use `https://<server-ip>:7200` (`curl -k` only for self-signed certificate testing).

##### Syncing While Reading

Once any of the options above is set up, press **Confirm** while reading to open the reader menu, then select **Sync Progress**. Alternatively, set **Settings -> Controls -> Front buttons -> Menu long press** to **CrossPoint Sync** and hold Confirm to launch sync directly.

- **Sync Clippings** is off by default. Enable it only for a compatible CrossPoint Sync server; manual **Sync Progress** then uploads and downloads this book’s clippings too. Leave it off for ordinary KOSync servers.
- With the server type set to **CrossPoint** or **Other**, manual **Sync Progress** also syncs this book's bookmarks and uploads your reading sessions, if the server offers these features. If it does not, or this step fails, progress sync still continues.
  - **Bookmarks:** each bookmark's position, text excerpt, and name are uploaded. Bookmarks added, renamed, or deleted on one device appear on your other devices after they sync.
  - **Reading sessions:** CrossPoint records each reading session in `/.crosspoint/reading_sessions.jsonl` on the SD card, even before sync is set up, and never trims that file. Each line also stores the book's path and title, which are not uploaded. A sync uploads sessions the server does not have yet, up to 200 per sync, so a long history is uploaded over several syncs. Each session carries the book id, start time, active reading time, time zone offset, and an id that includes this device's hardware address. On readers with a clock chip, start times come from the same clock as the status bar. When the reader's clock is set, each upload also sends its current time, so a compatible server can adjust sessions recorded while that clock was running fast.
- **Sync On Sleep** is off by default. When it is on and you put the device to sleep from an EPUB, CrossPoint joins a saved Wi-Fi network that is in range, preferring the last one you used (if the battery is at least 20%), and syncs that book after the sleep screen appears: bookmarks, reading sessions, clippings if enabled, and your position. Your position is uploaded only when the server is not further ahead; a further position on the server waits for a manual **Sync Progress**. Going to sleep takes a few seconds longer and uses more battery. If the network is not reachable, the device just sleeps.
- With **Sync Behavior** set to **Ask every time**, choose **Apply Remote** to jump to remote progress or **Upload Local** to push current progress.
- With **Sync Behavior** set to **Smart sync**, CrossPoint auto-resolves simple cases: upload when no remote progress exists, confirm and leave both unchanged when local and remote progress are already synchronized, upload when local progress is further ahead, or apply remote when remote progress is further ahead.

### 3.7 Sleep Screen

The **Sleep Screen** setting controls what is displayed when the device goes to sleep:

| Mode               | Behavior                                                                                                                     |
| ------------------ | ---------------------------------------------------------------------------------------------------------------------------- |
| **Dark** (default) | The CrossPoint logo on a dark background.                                                                                    |
| **Light**          | The CrossPoint logo on a white background.                                                                                   |
| **Custom**         | A custom image from the SD card (see below). Falls back to **Dark** if no custom image is found.                             |
| **Cover**          | The cover of the currently open book. Falls back to **Dark** if no book is open.                                             |
| **Cover + Custom** | The cover of the currently open book, shown only while actively reading. Falls back to **Custom** behavior when not reading. |
| **Transparent**    | A BMP or PNG overlay drawn over the current screen. Supports PNG and 32-bit BGRA alpha transparency, and treats white as transparent in regular BMPs. Falls back to **Dark** if no valid overlay image is found. |
| **Cover + Transparent** | The **Transparent** overlay drawn over the cover of the last opened book, from any screen. Falls back to **Transparent** behavior if there is no book cover, and to the plain cover if no valid overlay image is found. |
| **Quick resume**   | Keeps the last page read visible with a moon icon on the edge of the screen for instant resume on wake.                      |
| **Daily Dashboard** | Wake-ready standby screen showing current book, Anki/To-Do glance info, daily quotes from `/quotes`, and optional weather.  |
| **None**           | A blank screen.                                                                                                              |

#### Cover settings

When using **Custom**, **Cover**, **Cover + Custom** or **Cover + Transparent**, two additional settings apply:

- **Sleep Screen Cover Mode**: **Fit** (scale to fit, white borders) or **Crop** (scale and crop to fill the screen).
- **Sleep Screen Cover Filter**: **None** (grayscale), **Contrast** (black & white), or **Inverted** (inverted black & white).

#### Custom images

To use custom sleep images, set the sleep screen mode to **Custom** or **Cover + Custom**, then place images on the SD card:

- **Multiple Images (recommended):** Create a `.sleep` directory in the root of the SD card and place any number of `.bmp` images inside. One will be randomly selected each time the device sleeps. (A directory named `sleep` is also accepted as a fallback.)
- **Single Image:** Place a file named `sleep.bmp` in the root directory. This takes priority over the `.sleep`/`sleep` directories.

Like book covers, custom images are scaled to the screen using **Sleep Screen Cover Mode**. The first sleep with a new image takes longer while it is converted.

#### Transparent overlay images

To use transparent sleep overlays, set the sleep screen mode to **Transparent** or **Cover + Transparent**, then place BMP or PNG files on the SD card:

- **Multiple Images (recommended):** Create a `.sleep-overlay` directory in the root of the SD card and place any number of valid overlay `.bmp` or `.png` images inside. One will be randomly selected each time the device sleeps. A directory named `sleep-overlay` is also accepted as a fallback.
- **Single Image:** Place `sleep-overlay.bmp` or `sleep-overlay.png` in the root directory. A root BMP takes priority over a root PNG, and both take priority over the `.sleep-overlay`/`sleep-overlay` directories.

Transparent overlay files are intentionally separate from normal sleep images. Regular BMP formats supported by CrossPoint are accepted; white pixels leave the existing screen unchanged. For per-pixel alpha transparency, use a PNG with an alpha channel or a 32-bit BGRA BMP with both visible and non-opaque pixels. Opaque white pixels in alpha images erase the content behind them.

> [!TIP]
> For best results:
> - For non-transparent **Custom** mode, use uncompressed BMP files with 24-bit color depth.
> - For **Transparent** mode, use a PNG or uncompressed 32-bit BGRA BMP for per-pixel alpha, or a regular BMP for white-as-transparent artwork.
> - X4: Use a resolution of 480x800 pixels to match the device's screen resolution.
> - X3: Use a resolution of 528x792 pixels to match the device's screen resolution.

> [!TIP]
> You can set an image as the sleep screen cover directly from the BMP image viewer in the **[Browse Files](#33-browse-files-screen)** screen. On touch devices, long-press the image.

---

### 3.8 Custom Fonts (SD Card)

Noto Serif and OpenDyslexic are optional SD card fonts. Install `NotoSerif` to use
the former built-in serif family. On upgrade, an existing Noto Serif selection
uses `NotoSerif` if installed; otherwise, the reader switches to Noto Sans. After
installing the family later, select it in **Settings → Reader → Font Family**.

CrossPoint loads additional fonts from the SD card. Custom fonts can add Chinese, Japanese, Korean, and other scripts that the built-in reader fonts lack. If your device have external RAM, you can copy `.ttf`, `.otf`, and `.ttc` files directly. Otherwise, use `.cpfont` files made from those fonts. 

There are three ways to install fonts:

1. **Download from device (recommended):** Go to **Settings -> Reader -> Manage Fonts**, browse the available font families, and select one to download over Wi-Fi.
2. **Upload via web interface:** While in **File Transfer** mode, open the web UI and use the **Fonts** tab to upload `.cpfont` files. If your device has external RAM, the Fonts tab also accepts `.ttf` and `.otf` files. Choose the folder that contains the font family's files; the picker selects folders, not single files. The Fonts tab does not accept `.ttc` files; on devices with external RAM, copy those to the SD card instead (see item 3).
3. **Manual SD card copy:** Copy `.cpfont` families from the [crosspoint-fonts repository](https://github.com/crosspoint-reader/crosspoint-fonts) to `/.fonts/` or `/fonts/`. If your device have external RAM, you can also copy TTF/OTF/TTC files there without conversion.

Once installed, custom fonts appear in **Settings → Reader → Font Family** alongside the built-in fonts.

If the reader shows **Damaged font file**, a `.cpfont` file on the SD card is broken (for example, from an interrupted copy). The affected characters are drawn blank. Delete the font family's folder and install it again.

See [docs/sd-card-fonts.md](./docs/sd-card-fonts.md) for full installation details and SD card folder structure.

---

### 3.9 Built-in Apps, Games & WASM Apps

Open **Apps** from the Home screen to launch built-in CrossDeck apps, solo/P2P games, and installed WebAssembly apps, or open **App Manager** to pin, reorder, hide, or uninstall WASM apps:

- **Anki**: Native SM-2 spaced-repetition flashcards with a built-in Beginner Chinese starter deck. Drop `.tsv`, `.csv`, `.txt`, or `.jsonl` files into `/flashcards` on the SD card (auto-synced on device) or import `.apkg` SQLite decks via the Companion PWA.
- **Weather (Opt-In)**: Disabled by default on clean installs. Enable in **Settings → Connectivity → Weather** for cached 14-day Open-Meteo forecasts (including AQI, UV Index, and Pollen) shown on Deck Home and the Daily Dashboard sleep screen, updated over home Wi-Fi or via the Companion PWA.
- **Reading Stats**: Tracks reading time, streaks, and progress toward your **Daily Reading Goal** (**Settings → Reader → Daily Reading Goal**).
- **FreeBooks**: Browse and download public-domain EPUBs and classics directly to your SD card over Wi-Fi.
- **Neko-Lite**: MangaDex catalog downloader and manga reader optimized for e-ink.
- **Daily Quotes**: Browse daily quotes, vocabulary, and study snippets from `/quotes` (also surfaced on the Daily Dashboard sleep screen).
- **Calculator**: Scientific calculator with a scrollable history tape.
- **To-Do List**: Offline task list that syncs bidirectionally with the Companion PWA.
- **QR Wallet**: Store scannable links, Wi-Fi network QR codes, tickets, and passes (cleanable via the Companion PWA; Wi-Fi passwords are redacted in `/api/qr` reads).
- **Interactive Fiction (Z-Machine)**: Play classic `.z3` and `.z5` text adventures placed in `/games`, with save/restore snapshots stored in `/.crossink/zmachine_saves/`.
- **P2P & Solo Games**: Zero-router ESP-NOW peer-to-peer multiplayer (plus AI / solo modes) for **Chess**, **Battleship**, and **Tic-Tac-Toe**; plus solo **Code Breaker** (Mastermind), **Minesweeper**, and **Magic 8-Ball** (shake-enabled on IMU boards like X3).
- **Display Bench**: On-device hardware diagnostic suite covering refresh speed / Hz sweeps, 4-level grayscale and halftone ramps, sharpness/dead-pixel patterns, and live button/sensor tests.
- **WASM Apps (`wasm3`)**: Drop sandboxed WebAssembly apps (`app.json` + `app.wasm`, max 64 KB binary, 64 KB linear memory) into `/.crossink/apps/<id>/` or install them via the Companion PWA or Web Studio. Hold **Back** for **1.2 seconds** at any time for an un-overrideable emergency exit. See [docs/WASM_APP_SDK.md](./docs/WASM_APP_SDK.md).

---

## 4. Reading Mode

Once you have opened a book, the button layout changes to facilitate reading.

### Page Turning

| Action            | Buttons                              |
| ----------------- | ------------------------------------ |
| **Previous Page** | Press **Left** _or_ **Side Up**    |
| **Next Page**     | Press **Right** _or_ **Side Down** |

The role of the side buttons can be swapped or set to one-handed mode (`Next/Next` / `Prev/Prev`) in **[Controls Settings](#363-controls)**.

If **Settings → Controls → Power button → Short click** is set to **Page Turn**, you can also turn to the next page by briefly pressing the Power button.

In EPUB books, page-turn presses made while the screen is still refreshing are remembered, up to four in either direction. When the screen is free they are applied together: the reader goes straight to the page you asked for and draws only that one. Four quick presses can therefore show as two screen updates, the first page and then a jump of three.

### Chapter Navigation

When **Settings → Controls → More button options → Page turn long press** is set to **Chapter Skip** (it is **Off** by default):

* **Next Chapter:** Press and **hold** the **Right** (or **Side Down**) button briefly, then release.
* **Previous Chapter:** Press and **hold** the **Left** (or **Side Up**) button briefly, then release (returns to the start of the current chapter, or jumps to the previous chapter if already at the start).

You can also set **Page turn long press** to **Orientation Change**, or leave it **Off** to avoid accidental chapter jumps.

### Auto Page Turn

Auto Page Turn automatically advances pages at a set interval, useful for hands-free reading. This feature can be enabled and configured from the **[Reader Menu](#5-reader-menu)** while reading an EPUB.

### Tilt Page Turn (X3 only)

On the **Xteink X3** (and other boards with a gyroscope), tilting the device can turn pages. Enable it in **Settings → Controls → Tilt Page Turn** (**Off** by default).

### Links and footnotes

Internal EPUB links include chapter links, cross-references, and footnotes. Tap a link on a touchscreen device, or choose **Links and Footnotes** from the Reader Menu to select a link. Press **Back** to return to the previous location.

If the device sleeps or you close the book after following a link, the book reopens on the page you were viewing. Back still returns you to where you followed the link. The reader keeps the three most recent return positions.

### Dictionary Lookup

Words on the current page can be looked up in an offline StarDict dictionary stored on the SD card. Copy a dictionary to the `/dictionaries/` folder, select it in **Settings → Reader → Dictionary**, then start a lookup by choosing **Look Up** in the **[Reader Menu](#5-reader-menu)** (or by holding **Confirm**, if **Menu long press** in **[Controls Settings](#363-controls)** is set to **Dictionary**). Use **Left/Right** to highlight a word and press **Confirm** to show its definition.

See [docs/dictionary.md](docs/dictionary.md) for supported formats, setup, and where to find dictionaries.

### System Navigation

* **Return to Home:** Press **Back** to close the book and return to the **[Home](#31-home-screen-deck-home--personal-hub)** screen.
* **Return to Browse Files:** Press and hold **Back** to close the book and return to **[Browse Files](#33-browse-files-screen)**. *(Enable **Settings → Controls → More button options → Short Back to File Browser** to swap short and long Back press.)*
* **Reader Menu:** Press **Confirm** to open the **[Reader Menu](#5-reader-menu)**, which includes chapter navigation, bookmarks, typography, and more.
* **Long-press Confirm (opt-in, button devices):** By default, **Menu long press** is **Disabled**. Configure it in **Settings → Controls → More button options → Menu long press** to bind holding **Confirm** to **Bookmark**, **CrossPoint Sync**, **Dictionary**, **Create Clipping**, or **Links and Footnotes**. A short press always opens the Reader Menu.

### Supported Languages

CrossDeck renders text using the following Unicode character blocks, enabling support for a wide range of languages:

* **Latin Script (Basic, Supplement, Extended-A/B):** Covers English, German, French, Spanish, Portuguese, Italian, Dutch, Swedish, Norwegian, Danish, Finnish, Polish, Czech, Hungarian, Romanian, Slovak, Slovenian, Turkish, Catalan, and others.
* **Cyrillic Script (Standard and Extended):** Covers Russian, Ukrainian, Belarusian, Bulgarian, Serbian, Macedonian, Kazakh, Kyrgyz, Mongolian, and others.
* **Vietnamese:** Supported via extended Latin glyph coverage in the built-in reader fonts.

The UI includes Arabic and Hebrew (menus use built-in fonts with presentation-form coverage). Built-in **reader** fonts do not cover Chinese, Japanese, Korean, Arabic, Indic scripts (Hindi, Bengali, Tamil, ...), Greek, Hebrew, or Farsi for book text. **CJK, Hebrew, Arabic, Indic, Greek, and other extended scripts can be enabled for reading by installing custom SD card fonts** — see [Custom Fonts (SD Card)](#38-custom-fonts-sd-card). Devanagari, Bengali, Gurmukhi, Gujarati, Odia, Tamil, Telugu, Kannada, Malayalam and Sinhala text is fully shaped (conjuncts, reph and vowel-sign placement) with the matching `NotoSans…` or `NotoSerif…` download fonts; see [docs/sd-card-fonts.md](docs/sd-card-fonts.md#indic-scripts).

---

## 5. Reader Menu

Press **Confirm** while reading to open the Reader Menu (choose **List** [default] or **Toolbar** style in **Settings → Reader → Reader Menu Style**).

The list menu remembers the selected entry while the book stays open. If that entry is no longer available, the cursor returns to the first entry. Closing the book resets the selection.

Available options in the list menu:

- **Select Chapter** – Open the table of contents to jump to a specific chapter (see [Chapter Selection](#51-chapter-selection) below).
- **Links and Footnotes** – Select an internal link on the current page *(shown when the page contains links)*.
- **Bookmarks** – View and jump to saved bookmarks *(shown when the book has at least one bookmark)*.
- **Toggle Bookmark** – Add a bookmark on the current page, or remove it if this page is already bookmarked.
- **Create Clipping** – Select a range of text on the current page and save it as a highlighted clipping (or look up / bookmark it).
- **View Clippings** – Open this book's saved clippings *(shown after the first clipping is saved)*.
- **Night Mode** – Toggle inverted display polarity *(hidden if a hardware slide switch owns Night Mode)*.
- **Frontlight** – Toggle the frontlight on or off *(shown on frontlit boards unless a hardware slide switch owns the frontlight)*.
- **Bluetooth Page Turner** – Toggle Bluetooth for the saved remote *(shown after pairing a remote in **Settings → Connectivity → Bluetooth Page Turner**)*.
- **Look Up** – Select a word on the current page and show its dictionary definition *(shown when a dictionary is selected in **Settings → Reader → Dictionary**)*.
- **Reading Orientation** – Change screen orientation without leaving the reader.
- **Auto Turn (Pages Per Minute)** – Configure automatic page turn speed for hands-free reading.
- **Go to %** – Jump to a specific position in the book by percentage.
- **Take screenshot** – Save a screenshot of the current page to the `screenshots/` folder.
- **Show page as QR** – Display a QR code encoding the current reading position.
- **Go Home** – Close the book and return to the Home screen.
- **Sync Progress** – Push or pull reading progress with a KOReader sync server (see [KOReader Sync Quick Setup](#367-koreader-sync-quick-setup)). Shown when sync credentials are saved or an enabled plugin subscribes to device events.
- **Delete Book Cache** – Clear the cached layout data for the current book, forcing a re-index on next open.
- **Text Settings** – Adjust font family, size, spacing, margins, alignment, and style without leaving the book.
- **Status Bar** – Open **Customise Status Bar** with a live preview.

Press **Back** at any time to close the menu and return to your current page.

### 5.1 Chapter Selection

Accessible by selecting **Select Chapter** from the Reader Menu.

1. Use **Left** (or **Side Up**), or **Right** (or **Side Down**) to highlight the desired chapter.
2. Press **Confirm** to jump to that chapter.
3. *Alternatively, press **Back** to cancel and return to your current page.*

---

### 5.2 Bookmarks

Bookmarks let you quickly save and restore your place in a book.

- **Add or remove a bookmark:** Open the **Reader Menu** (press **Confirm**) and select **Toggle Bookmark** (you can also bookmark a passage from **Create Clipping**). If you prefer a one-button shortcut on button devices, set **Settings → Controls → More button options → Menu long press** to **Bookmark** (it is **Disabled** by default), then hold **Confirm** (~0.4 s) while reading to toggle a bookmark on the current page. On touch devices, you can also assign **Bookmark** to a Home-button or Power-button shortcut where supported.
- **Open or delete bookmarks:** Press **Confirm** to open the Reader Menu and select **Bookmarks** *(shown when the book has saved bookmarks)*. Press **Confirm** on a bookmark to jump to it, or hold **Confirm** for ~0.7 s to confirm deletion.

Bookmarks are stored under `/.crosspoint/bookmarks/` in JSON format.

### 5.3 Clippings and Highlights

Select **Create Clipping** from the Reader Menu, move to the first word, and press **Confirm**. Move to the last word and press **Select** again to choose **Look Up**, **Clip**, or **Bookmark**. **Back** closes that popup without losing the selection. On touch devices, press and hold a word in the reader to select it. Drag either selection handle to adjust the range, then tap **Look Up**, **Clip**, or **Bookmark** above it. Hold the ending handle at the bottom edge or over the final word for one second to extend onto the next preloaded page. Selection covers up to three pages in the same chapter, subject to the 240 selectable-word limit. The toolbar overlays the page without shifting the text. Releasing a handle keeps the selection open; tapping outside the text dismisses it. **Look Up** searches the selected text in your dictionary; **Bookmark** toggles the bookmark on the selection’s final page. Saved ranges with source offsets remain highlighted after changes to font, spacing, orientation, or pagination. Ranges without source offsets can only be highlighted when their saved layout still matches. Press and hold highlighted text to remove that clipping; its deletion is sent on the next manual sync when **Sync Clippings** is enabled.

Select **View Clippings** to browse saved excerpts for the current book. Press **Confirm** to choose **Open** or **Go to Passage**, or hold **Confirm** for about 0.7 seconds to delete it. **Go to Passage** uses the saved text offset and is available for new, source-anchored clippings. Older clippings can still be read or deleted. Touch devices can open a clipping with a tap or delete it with a long press.

Each book can store up to **1,024 clippings on ESP32-S3 devices** or **256 on ESP32-C3 devices**. These limits also apply to clippings downloaded through sync.

The structured clipping store under `.crosspoint/clippings` keeps up to **4 KiB of UTF-8 text per clipping**. Longer selections must be shortened before saving. CrossPoint also appends up to **2,000 UTF-8 bytes** of each saved excerpt to `My Clippings.txt` in the root of the SD card, using Kindle-compatible formatting. If that export fails, the clipping remains saved and the message reports the export failure.

Local book and folder moves carry clipping data with them. Deleting a local book removes its local clipping data; it does not delete already synced server copies or historical entries in `My Clippings.txt`. Deleting an individual clipping likewise leaves the text export untouched, but queues its server deletion for the next enabled manual sync. `My Clippings.txt` is an independent append-only export, not the source used to restore or sync highlights.

## 6. Current Limitations & Roadmap

Please note that this firmware is currently in active development. The following features are **not yet supported** but are planned for future updates:

* **Cover Images:** Large cover images embedded into EPUB require several seconds (~10s for ~2000 pixel tall image) to convert for sleep screen and home screen thumbnail. Consider optimizing the EPUB with e.g. https://github.com/bigbag/epub-to-xtc-converter to speed this up.
* **Image Support:** Most JPG, PNG and non-interlaced GIF images in EPUBs render correctly, including book covers. Animated GIFs show only the first frame. Interlaced GIFs are not supported and use an outlined image placeholder.

---

## 7. Troubleshooting Issues & Escaping Bootloop

If an issue or crash is encountered while using CrossDeck, feel free to open a GitHub issue ticket and attach the logs.

**Crash reports on SD card:** After a crash, CrossDeck automatically saves a crash report to the SD card (no USB connection needed). Check the root of the SD card for `crash_report.txt` and include it with any bug report.

**Serial monitor logs:** For more detailed debugging, connect the device to a computer and run the custom debugging monitor script (requires Python 3 with `pyserial`, `colorama`, and `matplotlib`; install via `pip3 install pyserial colorama matplotlib`):

```
python3 scripts/debugging_monitor.py
```

The script auto-detects the serial port. You can also specify one explicitly:

```
python3 scripts/debugging_monitor.py /dev/ttyACM0        # Linux
python3 scripts/debugging_monitor.py /dev/tty.usbmodem1  # macOS
python3 scripts/debugging_monitor.py COM7                # Windows
```

**Features:**

- Color-coded log output by category (errors, memory, display, EPUB parsing, etc.)
- Live memory usage graph (free RAM, total RAM, max contiguous allocation) updated every second
- Interactive command prompt — type a command and press Enter to send it to the device
- Screenshot capture — saves the current display to `screenshot.bmp` when triggered by the device

**Options:**

| Option               | Description                                               |
| -------------------- | --------------------------------------------------------- |
| `--baud RATE`        | Baud rate (default: 115200)                               |
| `--filter KEYWORD`   | Show only lines containing the keyword (case-insensitive) |
| `--suppress KEYWORD` | Hide lines containing the keyword (case-insensitive)      |

**Examples:**

```
# Show only memory-related log lines
python3 scripts/debugging_monitor.py --filter MEM

# Hide noisy SD card log lines
python3 scripts/debugging_monitor.py --suppress "[SD]"
```

Press **Ctrl-C** or close the graph window to exit.

If the device is stuck in a bootloop, press and release the Reset button. Then, press and hold on to the configured Back button and the Power Button to boot to the Home Screen.

If the affected book opens, select Delete Book Cache in the Reader Menu. This clears the cache for that book only and saves your current reading position again. Reopen the book from Home.

If the book does not open or the problem continues, use Settings → Reader → Clear Reading Cache. This clears all saved reading positions, but keeps bookmarks and clippings. It does not reset device configuration or startup state.

If `settings.json` causes the problem, move only `/.crosspoint/settings.json` from the SD card to your computer. This resets device configuration to the defaults. If `state.json` causes the problem, move only `/.crosspoint/state.json` to your computer. This resets startup state, including which book CrossPoint opens on startup. Restart the device after you move the affected file.

Do not delete the `.crosspoint` directory. That folder also holds your bookmarks, clippings, and device settings.
