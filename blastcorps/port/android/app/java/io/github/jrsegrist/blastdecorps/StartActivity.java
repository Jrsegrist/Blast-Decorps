/* Blast Decorps for Android: the app's start (the launcher's activity), before SDL and the game.
 *
 * The game reads the ROM from the app's files folder (/sdcard/Android/data/<package>/files: the loader's
 * SDL_AndroidGetExternalStoragePath, or the internal folder without one; live_android.cpp findRom).  On
 * Android 11+ most file managers can't open that folder, so this activity looks there first and, when no
 * file there is Blast Corps (USA) (Rev 1), opens the system file picker (the Storage Access Framework,
 * ACTION_OPEN_DOCUMENT: no storage permission).  The chosen file is read, put into the .z64 byte order
 * (rdram.c rom_normalise: .v64 = bytes swapped in pairs, .n64 = little-endian words), checked by its SHA-1
 * (live_setup.cpp romCheck's kSupportedSha1) and written to the files folder as blastcorps.z64; then
 * BlastActivity (SDL and the game) starts.  Later starts find it there and go straight to the game.
 *
 * Copying a ROM into the folder by hand still works: any .z64/.v64/.n64 file there that is the right game
 * is used as before.  A file there this check doesn't accept (a ROM from the shiftable build, say) can still
 * be handed to the game ("Start anyway"), whose own check (romCheck) decides. */
package io.github.jrsegrist.blastdecorps;

import android.app.Activity;
import android.content.Intent;
import android.database.Cursor;
import android.graphics.Color;
import android.net.Uri;
import android.os.Bundle;
import android.provider.OpenableColumns;
import android.util.Log;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.Button;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.TextView;

import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.security.MessageDigest;
import java.util.Arrays;
import java.util.Locale;

public class StartActivity extends Activity {
    private static final String TAG = "BlastDecorps";
    private static final int PICK_ROM = 1;
    /* SHA-1 of Blast Corps (USA) (Rev 1) as .z64 (live_setup.cpp kSupportedSha1) */
    private static final String SUPPORTED_SHA1 = "483f7161aea39de8b45c9fbc70a2c3883c4dea8c";
    private static final String[][] OTHER_ROMS = {
        {"185a6ef7ba1adb243278062c81a7d4e119bda58c", "Blast Corps (USA), the first release (v1.0)"},
        {"b147fdbeb661c89107c440b00dc4810508f58636", "Blastdozer (Japan)"},
        {"460212600f8b9f0da95219c4c7330f2e626d9a7e", "Blast Corps (Europe)"},
    };
    private static final String WANT =
        "Blast Decorps runs only Blast Corps (USA) (Rev 1), also known as v1.1, as a .z64, .v64 or .n64 file.";
    private static final String NEED = "Blast Corps needs your own copy of the game: a ROM image of Blast Corps (USA) "
        + "(Rev 1) as a .z64, .v64 or .n64 file. Choose it with the button below.";
    private static final long MAX_ROM = 0x4000000L;   /* 64 MB, as romCheck */
    private static final String ROM_NAME = "blastcorps.z64";

    private File dir;
    private boolean asked;     /* the picker was opened once in this start */
    private int gen;           /* the latest background job; an older one's result is dropped */
    private TextView text;
    private Button pick, anyway;

    @Override
    protected void onCreate(Bundle saved) {
        super.onCreate(saved);
        if (saved != null) asked = saved.getBoolean("asked");
        dir = getExternalFilesDir(null);
        if (dir == null) dir = getFilesDir();
        buildUi();
        show("Looking for the game's ROM...", false, false);
        final int g = ++gen;
        new Thread(new Runnable() {
            public void run() {
                final String[] why = new String[1];
                final boolean ok = folderHasRom(why);
                runOnUiThread(new Runnable() {
                    public void run() {
                        if (g != gen || isFinishing()) return;   /* a picked file came back meanwhile */
                        if (ok) startGame();
                        else noRom(why[0]);
                    }
                });
            }
        }).start();
    }

    @Override
    protected void onSaveInstanceState(Bundle out) {
        super.onSaveInstanceState(out);
        out.putBoolean("asked", asked);
    }

    private void buildUi() {
        LinearLayout col = new LinearLayout(this);
        col.setOrientation(LinearLayout.VERTICAL);
        col.setGravity(Gravity.CENTER_HORIZONTAL);
        int pad = (int) (24 * getResources().getDisplayMetrics().density);
        col.setPadding(pad, pad, pad, pad);
        col.setBackgroundColor(Color.BLACK);
        TextView title = new TextView(this);
        title.setText("Blast Decorps");
        title.setTextColor(Color.WHITE);
        title.setTextSize(24);
        title.setGravity(Gravity.CENTER);
        col.addView(title);
        text = new TextView(this);
        text.setTextColor(Color.WHITE);
        text.setTextSize(16);
        text.setPadding(0, pad / 2, 0, pad / 2);
        col.addView(text);
        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER);
        pick = new Button(this);
        pick.setText("Choose the ROM file");
        pick.setOnClickListener(new View.OnClickListener() {
            public void onClick(View v) { openPicker(); }
        });
        anyway = new Button(this);
        anyway.setText("Start anyway");
        anyway.setOnClickListener(new View.OnClickListener() {
            public void onClick(View v) { startGame(); }
        });
        row.addView(pick);
        row.addView(anyway);
        col.addView(row, new LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT,
                                                       ViewGroup.LayoutParams.WRAP_CONTENT));
        ScrollView sv = new ScrollView(this);
        sv.setFillViewport(true);
        sv.setBackgroundColor(Color.BLACK);
        sv.addView(col);
        setContentView(sv);
    }

    private void show(String msg, boolean canPick, boolean canStart) {
        text.setText(msg);
        pick.setVisibility(canPick ? View.VISIBLE : View.GONE);
        anyway.setVisibility(canStart ? View.VISIBLE : View.GONE);
        if (canPick) pick.requestFocus();
    }

    /* the device's A button presses the focused button (the D-pad moves between them) */
    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        if (e.getKeyCode() == KeyEvent.KEYCODE_BUTTON_A) {
            View f = getCurrentFocus();
            if (f != null && e.getAction() == KeyEvent.ACTION_UP) f.performClick();
            return true;
        }
        return super.dispatchKeyEvent(e);
    }

    private String folderText() {
        return "\n\nYou can also copy it into this folder yourself (USB file transfer from a computer works):\n"
            + dir.getAbsolutePath();
    }

    /* no ROM in the folder: open the picker the first time, else say so with a button */
    private void noRom(String why) {
        boolean others = why != null;
        if (!asked) {
            show("Choose your Blast Corps ROM file...", false, false);
            openPicker();
            return;
        }
        show(NEED + folderText() + (others ? "\n\nFiles found in that folder:\n\n" + why : ""), true, others);
    }

    private void openPicker() {
        asked = true;
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("*/*");
        try {
            startActivityForResult(i, PICK_ROM);
        } catch (Exception e) {
            Log.w(TAG, "no file picker: " + e);
            show("This device has no file picker to open.\n\nCopy your Blast Corps (USA) (Rev 1) ROM into the "
                 + "app's folder and start the game again." + folderText(), false, false);
        }
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (request != PICK_ROM) return;
        final Uri uri = (result == RESULT_OK && data != null) ? data.getData() : null;
        final int g = ++gen;
        if (uri == null) {
            show("No file chosen.\n\n" + NEED + folderText(), true, false);
            return;
        }
        show("Checking the file...", false, false);
        new Thread(new Runnable() {
            public void run() {
                final String bad = copyPicked(uri);
                runOnUiThread(new Runnable() {
                    public void run() {
                        if (g != gen || isFinishing()) return;
                        if (bad == null) startGame();
                        else show(bad + "\n\nChoose another file.", true, false);
                    }
                });
            }
        }).start();
    }

    private void startGame() {
        ++gen;
        startActivity(new Intent(this, BlastActivity.class));
        finish();
    }

    /* ---- the check (live_setup.cpp romCheck, without the shiftable build's ROMs) ---- */

    private static boolean romName(String n) {
        String l = n.toLowerCase(Locale.ROOT);
        return l.endsWith(".z64") || l.endsWith(".v64") || l.endsWith(".n64");
    }

    /* whether a ROM-named file in the folder is the right game (the one the game will take: the first by name
     * that its check accepts, live_android.cpp findRom); WHY[0] gets the others' reasons, or null if there are
     * no ROM-named files */
    private boolean folderHasRom(String[] why) {
        File[] files = dir.listFiles();
        if (files == null) return false;
        Arrays.sort(files);
        StringBuilder sb = null;
        for (File f : files) {
            if (f.isDirectory() || !romName(f.getName())) continue;
            String bad;
            try {
                bad = f.length() > MAX_ROM ? "is too big to be an N64 ROM." : check(readAll(new FileInputStream(f)));
            } catch (IOException e) {
                bad = "can't be read (" + e.getMessage() + ").";
            }
            Log.i(TAG, "start: ROM candidate " + f + ": " + (bad == null ? "Blast Corps (USA) (Rev 1)" : bad));
            if (bad == null) return true;
            if (sb == null) sb = new StringBuilder();
            sb.append(f.getName()).append(' ').append(bad).append("\n\n");
        }
        why[0] = sb == null ? null : sb.toString().trim();
        return false;
    }

    /* the picked file into the folder as blastcorps.z64 if it is the right game; null, or what is wrong */
    private String copyPicked(Uri uri) {
        String name = null;
        try {
            Cursor c = getContentResolver().query(uri, new String[] {OpenableColumns.DISPLAY_NAME}, null, null, null);
            if (c != null) {
                try {
                    if (c.moveToFirst()) name = c.getString(0);
                } finally {
                    c.close();
                }
            }
        } catch (Exception e) {
            /* the name is only for the message */
        }
        if (name == null) name = uri.getLastPathSegment();
        if (name == null) name = "The file";
        if (name.lastIndexOf('/') >= 0) name = name.substring(name.lastIndexOf('/') + 1);
        if (name.lastIndexOf(':') >= 0) name = name.substring(name.lastIndexOf(':') + 1);
        byte[] rom;
        try {
            InputStream in = getContentResolver().openInputStream(uri);
            if (in == null) return name + " can't be opened.";
            rom = readAll(in);
        } catch (IOException e) {
            return name + " can't be read (" + e.getMessage() + ").";
        } catch (SecurityException e) {
            return name + " can't be read (" + e.getMessage() + ").";
        }
        if (rom == null) return name + " is too big to be an N64 ROM.\n\n" + WANT;
        String bad = check(rom);   /* rom is now in .z64 order if it is a ROM */
        Log.i(TAG, "start: picked " + uri + ": " + (bad == null ? "Blast Corps (USA) (Rev 1)" : bad));
        if (bad != null) return name + " " + bad;
        File tmp = new File(dir, ROM_NAME + ".tmp"), out = new File(dir, ROM_NAME);
        try {
            FileOutputStream os = new FileOutputStream(tmp);
            try {
                os.write(rom);
                os.getFD().sync();
            } finally {
                os.close();
            }
            if (!tmp.renameTo(out)) throw new IOException("can't rename " + tmp + " to " + out);
        } catch (IOException e) {
            tmp.delete();
            return "Can't copy the ROM into " + dir + " (" + e.getMessage() + ").";
        }
        Log.i(TAG, "start: ROM copied to " + out);
        return null;
    }

    /* the whole stream, or null past 64 MB */
    private static byte[] readAll(InputStream in) throws IOException {
        try {
            ByteArrayOutputStream bo = new ByteArrayOutputStream(16 << 20);
            byte[] buf = new byte[1 << 16];
            int n;
            while ((n = in.read(buf)) > 0) {
                bo.write(buf, 0, n);
                if (bo.size() > MAX_ROM) return null;
            }
            return bo.toByteArray();
        } finally {
            in.close();
        }
    }

    /* rdram.c rom_normalise: P into .z64 byte order; false if it isn't an N64 ROM image */
    private static boolean normalise(byte[] p) {
        if (p.length < 4) return false;
        int b0 = p[0] & 0xFF, b1 = p[1] & 0xFF, b2 = p[2] & 0xFF, b3 = p[3] & 0xFF;
        if (b0 == 0x80 && b1 == 0x37 && b2 == 0x12 && b3 == 0x40) return true;
        if (b0 == 0x37 && b1 == 0x80 && b2 == 0x40 && b3 == 0x12) {   /* .v64 */
            for (int i = 0; i + 1 < p.length; i += 2) {
                byte t = p[i]; p[i] = p[i + 1]; p[i + 1] = t;
            }
            return true;
        }
        if (b0 == 0x40 && b1 == 0x12 && b2 == 0x37 && b3 == 0x80) {   /* .n64 */
            for (int i = 0; i + 3 < p.length; i += 4) {
                byte t0 = p[i], t1 = p[i + 1];
                p[i] = p[i + 3]; p[i + 1] = p[i + 2]; p[i + 2] = t1; p[i + 3] = t0;
            }
            return true;
        }
        return false;
    }

    /* null if ROM (normalised in place) is Blast Corps (USA) (Rev 1); else what it is, and what is wanted */
    private static String check(byte[] rom) {
        if (rom == null) return "is too big to be an N64 ROM.\n\n" + WANT;
        if (rom.length < 0x100 || !normalise(rom)) return "is not an N64 ROM image.\n\n" + WANT;
        String hex;
        try {
            byte[] d = MessageDigest.getInstance("SHA-1").digest(rom);
            StringBuilder sb = new StringBuilder();
            for (byte b : d) sb.append(String.format(Locale.ROOT, "%02x", b & 0xFF));
            hex = sb.toString();
        } catch (Exception e) {
            return "can't be checked (" + e + ").";
        }
        if (hex.equals(SUPPORTED_SHA1)) return null;
        for (String[] k : OTHER_ROMS)
            if (hex.equals(k[0])) return "is " + k[1] + ".\n\n" + WANT;
        StringBuilder t = new StringBuilder();
        for (int i = 0x20; i < 0x34; i++) {
            int c = rom[i] & 0xFF;
            if (c == 0) break;
            t.append(c >= 0x20 && c <= 0x7E ? (char) c : '?');
        }
        String title = t.toString().trim();
        return "is an N64 ROM (\"" + title + "\", SHA-1 " + hex + "), but not Blast Corps (USA) (Rev 1).\n\n" + WANT;
    }
}
