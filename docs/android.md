# Blast Corps on Android

The Blast Corps port for Android. It has been played on one device, the
Retroid Pocket Duo; other recent Android handhelds with a 64-bit ARM chip and
Vulkan may work too, and the log the game writes helps to find out why if they
don't. The game files are not included: you need your own ROM.

## What you need

- An Android device with Android 10 or later, a 64-bit ARM chip, Vulkan and a
  game controller (built in or connected). There are no on-screen controls.
- The APK file, `BlastDecorps-<version>-android.apk`, from the
  [Releases](https://github.com/Jrsegrist/Blast-Decorps/releases) page.
- Your own ROM of **Blast Corps (USA) (Rev 1)**, also called v1.1, as a
  `.z64`, `.v64` or `.n64` file.
- A way to get both files onto the device: a USB cable and a computer
  (Windows: File Explorer is enough), or an SD card, cloud drive or
  download.

## 1. Allow installing the APK

On the device, Android asks once, when you open the APK file:

1. Copy the APK to the device (see step 2 for how), then open it from the
   device's **Files** app (or your file manager).
2. Android says the app can't install apps from this source: tap
   **Settings**, turn on **Allow from this source**, go back.
3. Tap **Install**. If Google Play Protect warns about an unknown app, tap
   **More details** then **Install anyway** (it knows apps from the Play
   Store, and this one isn't there).

**Updating:** open the newer APK the same way, without uninstalling the old
version: the ROM, saves and settings stay. Uninstalling deletes them. If
Android says the app can't be installed over the one you have (a test build,
or one you built yourself, has another signature), copy the `saves` folder
off the device first (where it is: step 3), then uninstall.

## 2. Copy the APK and the ROM to the device

Over USB:

1. Connect the device to the computer with the USB cable.
2. On the device, pull down the notification shade, tap the USB
   notification and choose **File transfer**.
3. On the computer, the device shows up as a drive (Windows: in File
   Explorer under "This PC").
4. Copy the APK and the ROM anywhere, for example both into `Download`.
   Install the APK (step 1).

## 3. Give the game your ROM (once)

1. **Start the game.** The first time, it opens Android's file picker
   ("Open from"). If it shows recent files only, tap the menu (☰) at the top
   left and choose the device (or the SD card), then `Download` (or wherever
   you put the ROM).
2. Tap your ROM file. The game checks it is Blast Corps (USA) (Rev 1),
   copies it into its own folder and starts. From then on it starts straight
   away; you can delete the copy in `Download` if you like.
3. If the file is the wrong one (another version or region, or not a ROM),
   the game says so: tap **Choose the ROM file** and pick another. If you
   closed the picker without choosing, the same button opens it again.

The other way, still working: copy the ROM file yourself into the game's
own folder,

`Internal shared storage > Android > data > io.github.jrsegrist.blastdecorps > files`

(the folder exists once the game has been started; if the computer doesn't
show it, unplug and replug the cable). Most file managers on the device
can't open that folder on Android 11 and later, which is why the picker is
there.

## 4. Playing

The game runs fullscreen and sideways (landscape). The built-in controls
work as a game controller, as a pad does on the PC version: left stick to
drive, A as A, B (or X) as B, the triggers as Z, the shoulder buttons as L
and R, the right stick as the C buttons, the D-pad as the D-pad, Start to
pause. Saves (`saves` folder), settings (`bc.ini`) and the log are in the
same folder as the ROM.

**The settings menu: hold Select and press Start** (Back + Start on an Xbox
pad), or use Android's Back (button or swipe). The game waits while it is
open; the same again closes it and saves what you changed. It has, among
others:

- the picture: internal resolution, anti-aliasing, widescreen (16:9 suits
  the Duo's screen), where the HUD sits;
- the frame rate: **original** is the game's own 20 to 30 pictures a second,
  **display** fills in pictures up to the screen's rate (120 on the Duo);
- the camera: the game's own, or a free one on the right stick;
- the frame-rate counter, sound, the controller's buttons.

More pixels and more pictures a second cost battery and heat: if the game
gets choppy, lower the resolution or the frame rate first.

In the menu, with the controller: the D-pad or left stick moves, A chooses
(on a slider: A, then left and right, then A or B), B goes back and, with
nothing open, closes the menu, L1 and R1 change the tab, the right stick
scrolls, and holding Y tells what a setting does. With a finger: tap, drag
up and down to scroll, drag a slider sideways, tap (?) for what a setting
does.

**Switching away** (Home, the recent-apps list, the power button): the game
stands still and goes on where it was when you come back. It comes back
running, not paused, so press Start before you leave in the middle of a
level. Android may close a game left in the background for long; what the
game had saved by then is kept.

**To quit**, use "Quit the game" in the settings menu, or close it from the
recent-apps list.

### The second screen: a live map

On a device with two screens (the Retroid Pocket Duo), the other screen shows
the level from above while you play:

- you (the yellow arrow) and the vehicles you can take (blue, with names);
- the missile carrier (red) and its route, what stands in its way (orange),
  a ring on what it reaches next, and how long until it gets there;
- the other buildings (blue; darker as they take damage), RDUs (purple, green
  once lit), TNT (red squares), ammo crates (green squares), communication
  points (light blue squares) and the exit (green);
- at the top, the level's counts, and the time left where there is a limit.

Drag to look around, pinch to zoom. The buttons: **Find me** follows you
again, **Whole level** shows all of it, **Turn with view** keeps the direction
you look in at the top, **Unfound RDUs** shows or hides the ones you haven't
lit. The game's controls keep working while you touch the map. To switch it
off: the settings menu, Video, "Level map on the second screen" (bc.ini:
`second_screen`).

If the map doesn't appear, `bc.log` says why (lines with "second screen", and
the list of displays).

## 5. Reporting a problem

Open an issue on the
[project's page](https://github.com/Jrsegrist/Blast-Decorps/issues), say which
device you have, and attach these files from the game's folder
(`Android/data/io.github.jrsegrist.blastdecorps/files`; copy them with a
computer). Never attach the ROM.

- `bc.log` (it says which graphics chip and driver the device has, and how far
  the game got),
- any `bc-crash-*.txt` file (only there if the game crashed).

A photo of the screen helps if the picture looks wrong.

`bc.log` is replaced each time the game starts, so copy it right after the
problem.
