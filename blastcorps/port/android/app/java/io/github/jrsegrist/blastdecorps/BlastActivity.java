/* Blast Decorps for Android: SDL2's activity (org.libsdl.app.SDLActivity, from SDL2's source release)
 * with the port's libraries.  SDLActivity loads libSDL2.so and libmain.so (the loader,
 * port/android/loader/bc_loader.c) and runs its SDL_main on its own thread; the loader loads the game
 * (libbcgame.so) itself, at its link address.  The game's window is fullscreen and landscape (the
 * manifest); the device's built-in controls reach the game as an SDL game controller.  StartActivity (the
 * launcher's) starts it once the ROM is in the files folder. */
package io.github.jrsegrist.blastdecorps;

import org.libsdl.app.SDLActivity;

public class BlastActivity extends SDLActivity {
    @Override
    protected String[] getLibraries() {
        return new String[] { "SDL2", "main" };
    }
}
