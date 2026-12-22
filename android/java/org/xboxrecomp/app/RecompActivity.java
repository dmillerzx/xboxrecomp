package org.xboxrecomp.app;

import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.system.ErrnoException;
import android.system.Os;
import android.util.Log;
import android.view.InputDevice;
import android.view.KeyEvent;

import org.libsdl.app.SDLActivity;

/*
 * The game: SDL's activity, with the engine and the title in one library.
 * SDL is linked statically into libmain.so, so there is no libSDL3.so to load
 * first; SDLActivity calls SDL_main in it, which is src/host/android_main.c.
 *
 * SetupActivity says where the game is (the extra "game_dir"); it reaches the
 * engine as RECOMP_GAME_DIR, set before SDL_main runs. Started without one
 * (adb, during development) the engine looks in the app's own folder.
 *
 * Back opens the in-game menu (GameMenu). Back from a controller is left to
 * the game, whose pad has its own Back button.
 */
public class RecompActivity extends SDLActivity implements GameMenu.Host {
    public static final String KEY_TITLE_LIB = "title_lib";
    public static final String KEY_UNLOCK_ALL = "unlock_all";
    public static final String KEY_SAVE_DIR = "save_dir";
    // src/host/android_main.c
    static native void nativeMenu(boolean open);
    static native String nativeSettings();
    static native void nativeSet(String key, String value);

    private GameMenu menu;
    private boolean padSelectHeld;
    private boolean padStartHeld;
    private boolean padL3Held;
    private boolean padR3Held;
    private boolean ignoreComboRelease;

    @Override
    protected void onCreate(Bundle state) {
        String dir = getIntent() != null ? getIntent().getStringExtra(SetupActivity.KEY_GAME) : null;
        if (dir != null) {
            try {
                Os.setenv("RECOMP_GAME_DIR", dir, true);
            } catch (ErrnoException e) {
                Log.e("xboxrecomp", "cannot pass the game folder: " + e);
            }
        }
        String titleLib = getIntent() != null ? getIntent().getStringExtra(KEY_TITLE_LIB) : null;
        if (titleLib != null) {
            try {
                Os.setenv("RECOMP_ANDROID_TITLE_LIB_SRC", titleLib, true);
            } catch (ErrnoException e) {
                Log.e("xboxrecomp", "cannot pass the title library: " + e);
            }
        }
        boolean unlockAll = getIntent() != null && getIntent().getBooleanExtra(KEY_UNLOCK_ALL, false);
        try {
            Os.setenv("RECOMP_UNLOCK_ALL", unlockAll ? "1" : "0", true);
            String saveDir = getIntent() != null ? getIntent().getStringExtra(KEY_SAVE_DIR) : null;
            if (saveDir != null)
                Os.setenv("RECOMP_SAVE_DIR", saveDir, true);
        } catch (ErrnoException e) {
            Log.e("xboxrecomp", "cannot pass unlock/save settings: " + e);
        }
        super.onCreate(state);
        menu = new GameMenu(this, this);
    }

    @Override
    protected String[] getLibraries() {
        return new String[] { "main" };
    }

    private static boolean fromPad(KeyEvent e) {
        int s = e.getSource();
        return (s & InputDevice.SOURCE_GAMEPAD) == InputDevice.SOURCE_GAMEPAD ||
               (s & InputDevice.SOURCE_JOYSTICK) == InputDevice.SOURCE_JOYSTICK;
    }

    private static boolean isComboKey(int code) {
        return code == KeyEvent.KEYCODE_BUTTON_SELECT ||
               code == KeyEvent.KEYCODE_BUTTON_START ||
               code == KeyEvent.KEYCODE_BUTTON_THUMBL ||
               code == KeyEvent.KEYCODE_BUTTON_THUMBR;
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        int code = e.getKeyCode();
        int action = e.getAction();
        if (menu != null && code == KeyEvent.KEYCODE_BACK && !fromPad(e)) {
            if (action == KeyEvent.ACTION_UP)
                menu.toggle();
            return true;
        }
        if (menu != null && isComboKey(code)) {
            if (action == KeyEvent.ACTION_DOWN) {
                if (code == KeyEvent.KEYCODE_BUTTON_SELECT) padSelectHeld = true;
                else if (code == KeyEvent.KEYCODE_BUTTON_START) padStartHeld = true;
                else if (code == KeyEvent.KEYCODE_BUTTON_THUMBL) padL3Held = true;
                else if (code == KeyEvent.KEYCODE_BUTTON_THUMBR) padR3Held = true;

                if ((padSelectHeld && padStartHeld) || (padL3Held && padR3Held)) {
                    if (!ignoreComboRelease) {
                        ignoreComboRelease = true;
                        menu.toggle();
                    }
                    return true;
                }
            } else if (action == KeyEvent.ACTION_UP) {
                if (code == KeyEvent.KEYCODE_BUTTON_SELECT) padSelectHeld = false;
                else if (code == KeyEvent.KEYCODE_BUTTON_START) padStartHeld = false;
                else if (code == KeyEvent.KEYCODE_BUTTON_THUMBL) padL3Held = false;
                else if (code == KeyEvent.KEYCODE_BUTTON_THUMBR) padR3Held = false;

                if (ignoreComboRelease) {
                    if (!padSelectHeld && !padStartHeld && !padL3Held && !padR3Held)
                        ignoreComboRelease = false;
                    return true;
                }
            }
        }
        if (menu != null && menu.isOpen())
            return menu.onKey(e);
        return super.dispatchKeyEvent(e);
    }

    @Override
    public void onBackPressed() {
        // The gesture, on systems that send it this way rather than as a key.
        if (menu != null)
            menu.toggle();
    }

    @Override
    protected void onPause() {
        padSelectHeld = padStartHeld = padL3Held = padR3Held = ignoreComboRelease = false;
        super.onPause();
    }

    @Override
    protected void onResume() {
        super.onResume();
        // Coming back with the menu open: it still holds the title.
        if (menu != null && menu.isOpen())
            nativeMenu(true);
    }

    // ---- GameMenu.Host ----

    @Override public String settings() { return nativeSettings(); }
    @Override public void set(String key, String value) { nativeSet(key, value); }
    @Override
    public void opened(boolean open) {
        // The game's surface holds the focus, and takes the d-pad with it, so
        // it cannot have the focus while the menu is open.
        if (mSurface != null) {
            mSurface.setFocusable(!open);
            mSurface.setFocusableInTouchMode(!open);
            if (!open)
                mSurface.requestFocus();
        }
        nativeMenu(open);
    }

    @Override
    public void quit() {
        // Closing the game window on a desktop ends the process; this is the
        // same. The title is held at a frame boundary while the menu is open.
        finishAndRemoveTask();
        new Handler(Looper.getMainLooper()).postDelayed(
            () -> android.os.Process.killProcess(android.os.Process.myPid()), 300);
    }
}
