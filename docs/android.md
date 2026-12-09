# Blast Corps on Android (test build)

This is the first Android build of the Blast Corps port, for a test on a
Retroid Pocket Duo (or another recent Android handheld with a 64-bit ARM
chip and Vulkan). It should start and show the title screen. It may not:
the point of this build is to find out, and the log it writes tells us what
happened. The game files are not included: you need your own ROM.

## What you need

- The APK file: `BlastDecorps-<version>-debug.apk`.
- Your own ROM of **Blast Corps (USA) (Rev 1)**, also called v1.1, as a
  `.z64`, `.v64` or `.n64` file.
- A USB cable and a computer (Windows: File Explorer is enough).

## 1. Allow installing the APK

On the device, Android asks once, when you open the APK file:

1. Copy the APK to the device (see step 2 for how), then open it from the
   device's **Files** app (or your file manager).
2. Android says the app can't install apps from this source: tap
   **Settings**, turn on **Allow from this source**, go back.
3. Tap **Install**. If Google Play Protect warns about an unknown app, tap
   **More details** then **Install anyway** (the build is signed with a test
   key, not a store key).

## 2. Copy the APK and the ROM over USB

1. Connect the device to the computer with the USB cable.
2. On the device, pull down the notification shade, tap the USB
   notification and choose **File transfer**.
3. On the computer, the device shows up as a drive (Windows: in File
   Explorer under "This PC").
4. Copy the APK anywhere, for example into `Download`. Install it (step 1).
5. **Start the game once.** It shows a message saying where to put the ROM,
   and creates its folder. Close the message.
6. Copy the ROM file into the game's folder:

   `Internal shared storage > Android > data > io.github.jrsegrist.blastdecorps > files`

   (If the computer doesn't show the `files` folder, unplug and replug the
   cable after starting the game once; Windows sometimes needs that to see
   new folders.)
7. Start the game again.

## 3. Playing

The game runs fullscreen and sideways (landscape). The built-in controls
work as a game controller, as a pad does on the PC version: left stick to
drive, A as A, B (or X) as B, the triggers as Z, the shoulder buttons as L
and R, the right stick as the C buttons, the D-pad as the D-pad, Start to
pause. Settings (`bc.ini`), saves (`saves` folder) and the log are in the
same folder as the ROM.

This test build doesn't yet handle being switched away from: avoid the
Home button and app switching while it runs. To quit, or if it stops
responding after you switched away, close it from the recent-apps list and
start it again.

## 4. What to send back

After a test (whether it worked or not), copy these files from the game's
folder (`Android/data/io.github.jrsegrist.blastdecorps/files`) to the
computer and send them:

- `bc.log` (always: it says which graphics chip and driver the device has,
  and how far the game got),
- any `bc-crash-*.txt` file (only there if the game crashed).

A photo of the screen helps if the picture looks wrong.

`bc.log` is replaced each time the game starts, so copy it right after the
test you want to report.
