package org.xboxrecomp.app;

import android.app.Activity;
import android.app.AlertDialog;
import android.content.Intent;
import android.content.SharedPreferences;
import android.content.pm.ApplicationInfo;
import android.content.pm.PackageManager;
import android.net.Uri;
import android.os.Build;
import android.os.Bundle;
import android.os.Environment;
import android.provider.DocumentsContract;
import android.provider.Settings;
import android.text.InputType;
import android.text.TextUtils;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.TextView;

import java.io.BufferedReader;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.RandomAccessFile;
import java.nio.charset.StandardCharsets;
import java.security.MessageDigest;
import java.text.SimpleDateFormat;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Date;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Locale;
import java.util.Map;
import java.util.zip.ZipEntry;
import java.util.zip.ZipInputStream;
import java.util.zip.ZipOutputStream;
import org.json.JSONObject;

/*
 * The app's first screen: which copy of the game to build from. The APK
 * carries no game; the player's own copy is read where it is, and the game is
 * built from it on the device (BuildActivity).
 *
 * A copy chosen before, still there, goes straight on. Otherwise a full
 * screen in the launcher's look (Theme), with:
 *
 *   - Choose game folder / Choose disc image: Android's own file picker (the
 *     storage access framework), as other emulators use it. What it returns is
 *     a document link; with all-files access, one on the device's storage or an
 *     SD card is a path the pipeline and the engine can read, which is what is
 *     kept.
 *   - Found on this device: folders under the usual places whose boot XBE
 *     is one of the release's images (the manifest's xboxrecomp.xbe_sha1), and
 *     disc images (checked when they are built).
 *   - Allow access to files, while the app does not have it.
 *
 * Nothing is written to the game's folder: E: and the saves are the app's own
 * (android_main.c).
 */
public class SetupActivity extends Activity {
    static final String PREFS = "xboxrecomp";
    static final String KEY_GAME = "game_dir";
    static final String KEY_UNLOCK_ALL = "unlock_all";
    static final String KEY_RES_SCALE = "res_scale_v2";
    static final String KEY_DYN_RES = "dyn_res_v2";
    static final String KEY_WIDESCREEN_2D = "widescreen_2d";
    static final String KEY_HUD_EDGE_PIN = "hud_edge_pin";
    static final String KEY_FRAME_INTERP = "frame_interp";
    static final String KEY_FPS_CAP = "fps_cap";
    static final String KEY_ANISO = "anisotropy";
    static final String KEY_TS2_FOV = "ts2_fov";
    static final String KEY_TS2_WFOV = "ts2_wfov";
    static final String KEY_TSFP_FOV = "tsfp_fov";
    static final String KEY_TSFP_WFOV = "tsfp_wfov";
    private static final int MAX_DEPTH = 4;
    private static final int PICK_FOLDER = 1, PICK_IMAGE = 2, PICK_DRIVER_ZIP = 3;

    private LinearLayout found;
    private TextView foundTitle, message, pickerStatus, activeDriverTitle;
    private View folderButton, imageButton, accessButton;
    private File collectionOwnDir;
    private volatile int scanGeneration;

    @Override
    protected void onCreate(Bundle state) {
        super.onCreate(state);
        String saved = getSharedPreferences(PREFS, MODE_PRIVATE).getString(KEY_GAME, null);
        if (hasGame(saved)) {
            start(saved);
            return;
        }
        File own = getExternalFilesDir(null);
        if (own != null && showCollectionPicker(own)) {
            return;
        }
        if (own != null && new File(own, "libgame.so").isFile() && hasGame(new File(own, "game").getPath())) {
            launchRecomp(own, "ts2", new File(own, "game").getPath(), new File(own, "libgame.so").getPath());
            return;
        }
        if (own != null && hasGame(new File(own, "game").getPath())) {
            start(new File(own, "game").getPath());       // a copy pushed for development
            return;
        }
        build();
    }

    private boolean showCollectionPicker(File own) {
        File ts2Lib = new File(own, "ts2/libgame.so");
        String ts2Game = new File(own, "ts2/game").getPath();
        boolean hasTs2 = ts2Lib.isFile() && hasGame(ts2Game);

        File tsfpLib = new File(own, "tsfp/libgame.so");
        String tsfpGame = new File(own, "tsfp/game").getPath();
        boolean hasTsfp = tsfpLib.isFile() && hasGame(tsfpGame);

        if (!hasTs2 && !hasTsfp)
            return false;

        collectionOwnDir = own;

        ScrollView scroll = new ScrollView(this);
        scroll.setBackground(Theme.background());
        scroll.setFillViewport(true);
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setGravity(Gravity.CENTER_HORIZONTAL);
        int pad = dp(32);
        box.setPadding(pad, dp(36), pad, pad);
        scroll.addView(box);

        box.addView(Theme.text(this, getApplicationInfo().loadLabel(getPackageManager()).toString(),
                               28, Theme.TEXT, true));
        TextView sub = Theme.text(this, "Select a title to play", 16, Theme.GREEN, false);
        sub.setPadding(0, dp(8), 0, dp(14));
        box.addView(sub);

        pickerStatus = Theme.text(this, "", 13, Theme.WARN, false);
        pickerStatus.setPadding(dp(6), dp(4), dp(6), dp(12));
        pickerStatus.setGravity(Gravity.START);
        pickerStatus.setVisibility(View.GONE);
        box.addView(pickerStatus, wide());
        showLastLaunchError(own);

        View firstBtn = null;
        if (hasTs2) {
            View b = button("TimeSplitters 2", "1080p60 Turnip Vulkan • Story, Arcade & MapMaker",
                            v -> launchRecomp(own, "ts2", ts2Game, ts2Lib.getPath()));
            LinearLayout.LayoutParams lp = wide();
            lp.setMargins(dp(6), dp(8), dp(6), dp(8));
            box.addView(b, lp);
            firstBtn = b;
        }
        if (hasTsfp) {
            View b = button("TimeSplitters: Future Perfect", "1080p60 Turnip Vulkan • Story, Arcade & MapMaker",
                            v -> launchRecomp(own, "tsfp", tsfpGame, tsfpLib.getPath()));
            LinearLayout.LayoutParams lp = wide();
            lp.setMargins(dp(6), dp(8), dp(6), dp(8));
            box.addView(b, lp);
            if (firstBtn == null)
                firstBtn = b;
        }

        boolean unlockOn = getSharedPreferences(PREFS, MODE_PRIVATE).getBoolean(KEY_UNLOCK_ALL, true);
        View unlockBtn = button("100% Unlock Test Profile: " + (unlockOn ? "ON" : "OFF"),
                                "All characters, maps & modes unlocked (isolated test saves)",
                                null);
        TextView unlockTitle = (TextView) ((LinearLayout) unlockBtn).getChildAt(0);
        unlockBtn.setOnClickListener(v -> {
            boolean cur = getSharedPreferences(PREFS, MODE_PRIVATE).getBoolean(KEY_UNLOCK_ALL, true);
            boolean next = !cur;
            getSharedPreferences(PREFS, MODE_PRIVATE).edit().putBoolean(KEY_UNLOCK_ALL, next).apply();
            unlockTitle.setText("100% Unlock Test Profile: " + (next ? "ON" : "OFF"));
        });
        LinearLayout.LayoutParams ulp = wide();
        ulp.setMargins(dp(6), dp(14), dp(6), dp(6));
        box.addView(unlockBtn, ulp);

        seedSettingsFromEnv(own);
        SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);

        TextView hdr = Theme.text(this, "DISPLAY & CAMERA SETTINGS", 13, Theme.GREEN, true);
        hdr.setPadding(dp(6), dp(18), dp(6), dp(6));
        hdr.setGravity(Gravity.START);
        box.addView(hdr, wide());

        View dynBtn = button("Dynamic Resolution: " + (prefs.getBoolean(KEY_DYN_RES, false) ? "ON" : "OFF"),
                             "Auto-scales 3D target resolution under heavy GPU load (RECOMP_DYN_RES)",
                             null);
        TextView dynTitle = (TextView) ((LinearLayout) dynBtn).getChildAt(0);

        String curRes = prefs.getString(KEY_RES_SCALE, "Display");
        View resBtn = button("Resolution Scale: " + curRes,
                             "Cycles Display (1080p) / 1x (480p) / 2x (960p) / 3x (1440p)",
                             null);
        TextView resTitle = (TextView) ((LinearLayout) resBtn).getChildAt(0);
        resBtn.setOnClickListener(v -> {
            String cur = prefs.getString(KEY_RES_SCALE, "Display");
            String next = "Display".equals(cur) ? "1x"
                        : "1x".equals(cur) ? "2x"
                        : "2x".equals(cur) ? "3x" : "Display";
            prefs.edit().putString(KEY_RES_SCALE, next).apply();
            resTitle.setText("Resolution Scale: " + next);
        });
        LinearLayout.LayoutParams rlp = wide();
        rlp.setMargins(dp(6), dp(4), dp(6), dp(4));
        box.addView(resBtn, rlp);

        dynBtn.setOnClickListener(v -> {
            boolean next = !prefs.getBoolean(KEY_DYN_RES, false);
            prefs.edit().putBoolean(KEY_DYN_RES, next).apply();
            dynTitle.setText("Dynamic Resolution: " + (next ? "ON" : "OFF"));
        });
        LinearLayout.LayoutParams dlp = wide();
        dlp.setMargins(dp(6), dp(4), dp(6), dp(4));
        box.addView(dynBtn, dlp);

        String curHud = prefs.getString(KEY_WIDESCREEN_2D, "side");
        View hudBtn = button("Widescreen 2D HUD: " + hudLabel(curHud),
                             "Anchors 2D HUD/menus in 16:9 (side / centre / stretch)",
                             null);
        TextView hudTitle = (TextView) ((LinearLayout) hudBtn).getChildAt(0);
        hudBtn.setOnClickListener(v -> {
            String cur = prefs.getString(KEY_WIDESCREEN_2D, "side");
            String next = "side".equals(cur) ? "centre"
                        : "centre".equals(cur) ? "auto" : "side";
            prefs.edit().putString(KEY_WIDESCREEN_2D, next).apply();
            hudTitle.setText("Widescreen 2D HUD: " + hudLabel(next));
        });
        LinearLayout.LayoutParams hlp = wide();
        hlp.setMargins(dp(6), dp(4), dp(6), dp(4));
        box.addView(hudBtn, hlp);

        boolean curHudPin = prefs.getBoolean(KEY_HUD_EDGE_PIN, true);
        View hudPinBtn = button("HUD Edge Pinning: " + (curHudPin ? "ON" : "OFF"),
                                "Pins 4:3 HUD elements to 16:9 screen edges (RECOMP_HUD_EDGE_PIN)",
                                null);
        TextView hudPinTitle = (TextView) ((LinearLayout) hudPinBtn).getChildAt(0);
        hudPinBtn.setOnClickListener(v -> {
            boolean next = !prefs.getBoolean(KEY_HUD_EDGE_PIN, true);
            prefs.edit().putBoolean(KEY_HUD_EDGE_PIN, next).apply();
            File envFile = new File(own, "recomp_env.txt");
            Map<String, String> env = readEnvFile(envFile);
            env.put("RECOMP_HUD_EDGE_PIN", next ? "1" : "0");
            saveEnvMap(envFile, env);
            hudPinTitle.setText("HUD Edge Pinning: " + (next ? "ON" : "OFF"));
        });
        LinearLayout.LayoutParams hplp = wide();
        hplp.setMargins(dp(6), dp(4), dp(6), dp(4));
        box.addView(hudPinBtn, hplp);

        int curInterp = prefs.getInt(KEY_FRAME_INTERP, 1);
        View interpBtn = button("Frame Interpolation: " + (curInterp == 2 ? "120Hz (2x)" : "OFF (1x)"),
                                "Doubles presented frames for 120Hz+ displays (RECOMP_FRAME_INTERP)",
                                null);
        TextView interpTitle = (TextView) ((LinearLayout) interpBtn).getChildAt(0);
        interpBtn.setOnClickListener(v -> {
            int next = prefs.getInt(KEY_FRAME_INTERP, 1) == 1 ? 2 : 1;
            prefs.edit().putInt(KEY_FRAME_INTERP, next).apply();
            interpTitle.setText("Frame Interpolation: " + (next == 2 ? "120Hz (2x)" : "OFF (1x)"));
        });
        LinearLayout.LayoutParams ilp = wide();
        ilp.setMargins(dp(6), dp(4), dp(6), dp(4));
        box.addView(interpBtn, ilp);

        String curCap = prefs.getString(KEY_FPS_CAP, "adaptive");
        View capBtn = button("FPS Cap: " + capLabel(curCap),
                             "Cycles Adaptive / 60 / 120 / Uncapped (RECOMP_FPS_CAP)",
                             null);
        TextView capTitle = (TextView) ((LinearLayout) capBtn).getChildAt(0);
        capBtn.setOnClickListener(v -> {
            String cur = prefs.getString(KEY_FPS_CAP, "adaptive");
            String next = "adaptive".equals(cur) ? "60"
                        : "60".equals(cur) ? "120"
                        : "120".equals(cur) ? "0" : "adaptive";
            prefs.edit().putString(KEY_FPS_CAP, next).apply();
            capTitle.setText("FPS Cap: " + capLabel(next));
        });
        LinearLayout.LayoutParams clp = wide();
        clp.setMargins(dp(6), dp(4), dp(6), dp(4));
        box.addView(capBtn, clp);

        String curAniso = normalizeAniso(prefs.getString(KEY_ANISO, "0"));
        View anisoBtn = button("Texture Sharpness (AF): " + anisoLabel(curAniso),
                               "0 (Off, game filtering) or 1x / 2x / 4x / 8x / 16x (RECOMP_ANISO)",
                               null);
        TextView anisoTitle = (TextView) ((LinearLayout) anisoBtn).getChildAt(0);
        anisoBtn.setOnClickListener(v -> {
            String cur = normalizeAniso(prefs.getString(KEY_ANISO, "0"));
            String next = "0".equals(cur) ? "1"
                        : "1".equals(cur) ? "2"
                        : "2".equals(cur) ? "4"
                        : "4".equals(cur) ? "8"
                        : "8".equals(cur) ? "16" : "0";
            prefs.edit().putString(KEY_ANISO, next).apply();
            anisoTitle.setText("Texture Sharpness (AF): " + anisoLabel(next));
        });
        LinearLayout.LayoutParams alp = wide();
        alp.setMargins(dp(6), dp(4), dp(6), dp(4));
        box.addView(anisoBtn, alp);

        if (hasTs2) {
            box.addView(fovSlider("TS2 World FOV", KEY_TS2_FOV, 45, 120), sliderLp());
            box.addView(fovSlider("TS2 Weapon FOV", KEY_TS2_WFOV, 30, 90), sliderLp());
        }
        if (hasTsfp) {
            box.addView(fovSlider("TSFP World FOV", KEY_TSFP_FOV, 45, 120), sliderLp());
            box.addView(fovSlider("TSFP Weapon FOV", KEY_TSFP_WFOV, 30, 90), sliderLp());
        }

        TextView drvHdr = Theme.text(this, "GPU DRIVER & SAVES", 13, Theme.GREEN, true);
        drvHdr.setPadding(dp(6), dp(18), dp(6), dp(6));
        drvHdr.setGravity(Gravity.START);
        box.addView(drvHdr, wide());

        String curDrv = currentAdrenoDriver(own);
        View drvCycleBtn = button("Active GPU Driver: " + driverDisplayLabel(curDrv),
                                  "Cycles installed drivers in files/gpu_driver/ or System Default",
                                  null);
        activeDriverTitle = (TextView) ((LinearLayout) drvCycleBtn).getChildAt(0);
        drvCycleBtn.setOnClickListener(v -> cycleAdrenoDriver(own));
        LinearLayout.LayoutParams dclp = wide();
        dclp.setMargins(dp(6), dp(4), dp(6), dp(4));
        box.addView(drvCycleBtn, dclp);

        View drvImportBtn = button("Import Turnip / GPU Driver (.zip)",
                                   "Pick an AdrenoTools Vulkan driver .zip (reads meta.json libraryName)",
                                   v -> pickDriverZip());
        LinearLayout.LayoutParams dilp = wide();
        dilp.setMargins(dp(6), dp(4), dp(6), dp(4));
        box.addView(drvImportBtn, dilp);

        View backupBtn = button("Backup Saves (TS2 + TSFP)",
                                "Exports UDATA, 100% test saves & controls to save_backups/ (and Downloads)",
                                v -> backupSaves(own));
        LinearLayout.LayoutParams blp = wide();
        blp.setMargins(dp(6), dp(4), dp(6), dp(4));
        box.addView(backupBtn, blp);

        TextView netHdr = Theme.text(this, "SYSTEM LINK & XLINK KAI", 13, Theme.GREEN, true);
        netHdr.setPadding(dp(6), dp(18), dp(6), dp(6));
        netHdr.setGravity(Gravity.START);
        box.addView(netHdr, wide());

        Map<String, String> netEnv = readEnvFile(new File(own, "recomp_env.txt"));
        String curSl = normalizeSyslinkMode(netEnv.get("RECOMP_SYSLINK"));
        View slModeBtn = button("System Link Mode: " + syslinkModeLabel(curSl),
                                "Cycles Off / Host / Join / UDP Bridge (XLink Kai)",
                                null);
        TextView slModeTitle = (TextView) ((LinearLayout) slModeBtn).getChildAt(0);
        slModeBtn.setOnClickListener(v -> {
            File envFile = new File(own, "recomp_env.txt");
            Map<String, String> env = readEnvFile(envFile);
            String cur = normalizeSyslinkMode(env.get("RECOMP_SYSLINK"));
            String next = "off".equals(cur) ? "host"
                        : "host".equals(cur) ? "join"
                        : "join".equals(cur) ? "udp" : "off";
            if ("off".equals(next)) {
                env.remove("RECOMP_SYSLINK");
            } else {
                env.put("RECOMP_SYSLINK", next);
                String h = env.get("RECOMP_SYSLINK_HOST");
                if ("udp".equals(next) && h != null && !h.isEmpty())
                    env.put("RECOMP_SYSLINK_REMOTE", h);
            }
            saveEnvMap(envFile, env);
            slModeTitle.setText("System Link Mode: " + syslinkModeLabel(next));
        });
        LinearLayout.LayoutParams sllp = wide();
        sllp.setMargins(dp(6), dp(4), dp(6), dp(4));
        box.addView(slModeBtn, sllp);

        String curHost = netEnv.get("RECOMP_SYSLINK_HOST");
        if ((curHost == null || curHost.isEmpty()) && "udp".equals(curSl))
            curHost = netEnv.get("RECOMP_SYSLINK_REMOTE");
        View slHostBtn = button("System Link Host / Bridge IP: " + (curHost == null || curHost.isEmpty() ? "Not set" : curHost),
                                "Peer IP or host:port for Join / XLink Kai UDP bridge",
                                null);
        TextView slHostTitle = (TextView) ((LinearLayout) slHostBtn).getChildAt(0);
        slHostBtn.setOnClickListener(v -> {
            File envFile = new File(own, "recomp_env.txt");
            Map<String, String> env = readEnvFile(envFile);
            String existing = env.get("RECOMP_SYSLINK_HOST");
            if (existing == null || existing.isEmpty()) existing = env.get("RECOMP_SYSLINK_REMOTE");
            EditText input = new EditText(this);
            input.setSingleLine(true);
            input.setHint("e.g. 192.168.1.20 or 192.168.1.20:9002");
            input.setInputType(InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
            if (existing != null) {
                input.setText(existing);
                input.setSelection(existing.length());
            }
            new AlertDialog.Builder(this)
                .setTitle("System Link Host / Bridge IP")
                .setView(input)
                .setPositiveButton("Save", (d, w) -> {
                    String val = input.getText() != null ? input.getText().toString().trim() : "";
                    if (val.isEmpty()) {
                        env.remove("RECOMP_SYSLINK_HOST");
                        env.remove("RECOMP_SYSLINK_REMOTE");
                    } else {
                        env.put("RECOMP_SYSLINK_HOST", val);
                        if ("udp".equals(normalizeSyslinkMode(env.get("RECOMP_SYSLINK"))))
                            env.put("RECOMP_SYSLINK_REMOTE", val);
                    }
                    saveEnvMap(envFile, env);
                    slHostTitle.setText("System Link Host / Bridge IP: " + (val.isEmpty() ? "Not set" : val));
                })
                .setNegativeButton("Cancel", null)
                .show();
        });
        LinearLayout.LayoutParams slhlp = wide();
        slhlp.setMargins(dp(6), dp(4), dp(6), dp(4));
        box.addView(slHostBtn, slhlp);

        boolean curXlinkSafe = "1".equals(netEnv.get("RECOMP_XLINK_SAFE"));
        View xlBtn = button("XLink-Safe Mode: " + (curXlinkSafe ? "ON" : "OFF"),
                            "Retail Xbox/xemu lobby safety (bypasses non-retail restorations)",
                            null);
        TextView xlTitle = (TextView) ((LinearLayout) xlBtn).getChildAt(0);
        xlBtn.setOnClickListener(v -> {
            File envFile = new File(own, "recomp_env.txt");
            Map<String, String> env = readEnvFile(envFile);
            boolean next = !"1".equals(env.get("RECOMP_XLINK_SAFE"));
            env.put("RECOMP_XLINK_SAFE", next ? "1" : "0");
            saveEnvMap(envFile, env);
            xlTitle.setText("XLink-Safe Mode: " + (next ? "ON" : "OFF"));
        });
        LinearLayout.LayoutParams xllp = wide();
        xllp.setMargins(dp(6), dp(4), dp(6), dp(4));
        box.addView(xlBtn, xllp);

        TextView ctlNote = Theme.text(
            this,
            ButtonGlyphs.launcherControlsHint(ButtonGlyphs.read(this)),
            12, Theme.TEXT_DIM, false);

        String curGlyph = ButtonGlyphs.read(this);
        View glyphBtn = button("Button Prompt Glyphs: " + ButtonGlyphs.label(curGlyph),
                               "Cycles Xbox / RP5 Classic / PlayStation labels for Android UI & overlays",
                               null);
        TextView glyphTitle = (TextView) ((LinearLayout) glyphBtn).getChildAt(0);
        glyphBtn.setOnClickListener(v -> {
            String next = ButtonGlyphs.next(ButtonGlyphs.read(this));
            ButtonGlyphs.write(this, next);
            glyphTitle.setText("Button Prompt Glyphs: " + ButtonGlyphs.label(next));
            ctlNote.setText(ButtonGlyphs.launcherControlsHint(next));
        });
        LinearLayout.LayoutParams glp = wide();
        glp.setMargins(dp(6), dp(12), dp(6), dp(4));
        box.addView(glyphBtn, glp);

        ctlNote.setPadding(dp(6), dp(10), dp(6), dp(6));
        ctlNote.setGravity(Gravity.START);
        box.addView(ctlNote, wide());

        setContentView(scroll);
        if (firstBtn != null)
            firstBtn.requestFocus();
        return true;
    }

    private LinearLayout.LayoutParams sliderLp() {
        LinearLayout.LayoutParams lp = wide();
        lp.setMargins(dp(6), dp(4), dp(6), dp(4));
        return lp;
    }

    private static String hudLabel(String mode) {
        if ("centre".equals(mode)) return "Centre (4:3)";
        if ("auto".equals(mode)) return "Stretch";
        return "Side (16:9)";
    }

    private static String capLabel(String cap) {
        if ("60".equals(cap)) return "60 FPS";
        if ("120".equals(cap)) return "120 FPS";
        if ("0".equals(cap)) return "Uncapped";
        return "Adaptive";
    }

    private static String normalizeAniso(String a) {
        if (a == null) return "0";
        String s = a.trim().toLowerCase(Locale.US);
        if ("1".equals(s) || "2".equals(s) || "4".equals(s) || "8".equals(s) || "16".equals(s))
            return s;
        return "0";
    }

    private static String anisoLabel(String a) {
        String n = normalizeAniso(a);
        return "0".equals(n) ? "Off" : (n + "x");
    }

    private static String normalizeSyslinkMode(String m) {
        if (m == null) return "off";
        String s = m.trim().toLowerCase(Locale.US);
        if ("host".equals(s) || "join".equals(s) || "udp".equals(s))
            return s;
        return "off";
    }

    private static String syslinkModeLabel(String mode) {
        if ("host".equals(mode)) return "Host";
        if ("join".equals(mode)) return "Join";
        if ("udp".equals(mode)) return "UDP Bridge (XLink)";
        return "Off";
    }

    private View fovSlider(String label, String prefKey, int minVal, int maxVal) {
        SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        int saved = prefs.getInt(prefKey, 0);
        if (saved != 0 && (saved < minVal || saved > maxVal))
            saved = 0;

        LinearLayout panel = new LinearLayout(this);
        panel.setOrientation(LinearLayout.VERTICAL);
        panel.setPadding(dp(18), dp(10), dp(18), dp(10));
        panel.setBackground(Theme.panel(this));

        TextView title = Theme.text(this, formatFov(label, saved), 15, Theme.TEXT, true);
        title.setGravity(Gravity.START);
        panel.addView(title);

        SeekBar bar = new SeekBar(this);
        bar.setMax(maxVal - minVal + 1);
        bar.setProgress(saved == 0 ? 0 : (saved - minVal + 1));
        bar.setFocusable(true);
        bar.setPadding(0, dp(6), 0, dp(2));
        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override
            public void onProgressChanged(SeekBar sb, int progress, boolean fromUser) {
                int val = progress == 0 ? 0 : (minVal + progress - 1);
                title.setText(formatFov(label, val));
                if (fromUser)
                    prefs.edit().putInt(prefKey, val).apply();
            }
            @Override public void onStartTrackingTouch(SeekBar sb) {}
            @Override public void onStopTrackingTouch(SeekBar sb) {}
        });
        panel.addView(bar, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT));
        return panel;
    }

    private static String formatFov(String label, int val) {
        return label + ": " + (val == 0 ? "Default" : (val + "\u00B0"));
    }

    private static Map<String, String> readEnvFile(File envFile) {
        Map<String, String> map = new LinkedHashMap<>();
        if (!envFile.isFile())
            return map;
        try (BufferedReader br = new BufferedReader(
                new InputStreamReader(new FileInputStream(envFile), StandardCharsets.UTF_8))) {
            String line;
            while ((line = br.readLine()) != null) {
                String t = line.trim();
                if (t.isEmpty() || t.startsWith("#"))
                    continue;
                int eq = t.indexOf('=');
                if (eq > 0) {
                    String k = t.substring(0, eq).trim();
                    String v = t.substring(eq + 1).trim();
                    map.put(k, v);
                }
            }
        } catch (Exception ignored) {
        }
        return map;
    }

    private void seedSettingsFromEnv(File own) {
        SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        Map<String, String> env = readEnvFile(new File(own, "recomp_env.txt"));
        SharedPreferences.Editor ed = prefs.edit();
        String hep = env.get("RECOMP_HUD_EDGE_PIN");
        if (hep != null && !hep.isEmpty()) {
            ed.putBoolean(KEY_HUD_EDGE_PIN, !"0".equals(hep) && !"off".equalsIgnoreCase(hep));
        } else if (!prefs.contains(KEY_HUD_EDGE_PIN)) {
            ed.putBoolean(KEY_HUD_EDGE_PIN, true);
        }
        if (prefs.contains(KEY_RES_SCALE) && prefs.contains(KEY_WIDESCREEN_2D)) {
            ed.apply();
            return;
        }
        if (!prefs.contains(KEY_RES_SCALE)) {
            String rs = env.get("RECOMP_RES_SCALE");
            boolean dyn = "1".equals(env.get("RECOMP_DYN_RES"));
            String preset = "Display";
            if ("1".equals(rs)) preset = "1x";
            else if ("2".equals(rs)) preset = "2x";
            else if ("3".equals(rs)) preset = "3x";
            ed.putString(KEY_RES_SCALE, preset);
            if (!prefs.contains(KEY_DYN_RES))
                ed.putBoolean(KEY_DYN_RES, dyn);
        }
        if (!prefs.contains(KEY_WIDESCREEN_2D)) {
            String hud = env.get("RECOMP_WIDESCREEN_2D");
            if ("side".equals(hud) || "centre".equals(hud) || "auto".equals(hud))
                ed.putString(KEY_WIDESCREEN_2D, hud);
        }
        if (!prefs.contains(KEY_FRAME_INTERP)) {
            String fi = env.get("RECOMP_FRAME_INTERP");
            if ("2".equals(fi)) ed.putInt(KEY_FRAME_INTERP, 2);
        }
        if (!prefs.contains(KEY_FPS_CAP)) {
            String fc = env.get("RECOMP_FPS_CAP");
            if ("adaptive".equals(fc) || "60".equals(fc) || "120".equals(fc) || "0".equals(fc))
                ed.putString(KEY_FPS_CAP, fc);
        }
        if (!prefs.contains(KEY_ANISO)) {
            String an = env.get("RECOMP_ANISO");
            if (an != null)
                ed.putString(KEY_ANISO, normalizeAniso(an));
        }
        ed.apply();
    }

    private void writeEnvSettings(File own, String titleId) {
        File envFile = new File(own, "recomp_env.txt");
        Map<String, String> env = readEnvFile(envFile);

        // Safeguard: never leave audio muted in recomp_env.txt.
        String gain = env.get("RECOMP_AUDIO_GAIN");
        if ("0".equals(gain) || "0.0".equals(gain))
            env.remove("RECOMP_AUDIO_GAIN");

        SharedPreferences prefs = getSharedPreferences(PREFS, MODE_PRIVATE);
        String resPreset = prefs.getString(KEY_RES_SCALE, "Display");
        boolean dynRes = prefs.getBoolean(KEY_DYN_RES, false);
        String resScale = "1x".equals(resPreset) ? "1"
                        : "2x".equals(resPreset) ? "2"
                        : "3x".equals(resPreset) ? "3" : "display";
        String hudMode = prefs.getString(KEY_WIDESCREEN_2D, "side");
        boolean hudEdgePin = prefs.getBoolean(KEY_HUD_EDGE_PIN, true);
        int frameInterp = prefs.getInt(KEY_FRAME_INTERP, 1);
        String fpsCap = prefs.getString(KEY_FPS_CAP, "adaptive");
        String aniso = normalizeAniso(prefs.getString(KEY_ANISO, "0"));

        boolean isTsfp = "tsfp".equals(titleId);
        int fov = prefs.getInt(isTsfp ? KEY_TSFP_FOV : KEY_TS2_FOV, 0);
        int wfov = prefs.getInt(isTsfp ? KEY_TSFP_WFOV : KEY_TS2_WFOV, 0);

        env.put("RECOMP_RES_SCALE", resScale);
        env.put("RECOMP_DYN_RES", dynRes ? "1" : "0");
        env.put("RECOMP_WIDESCREEN_2D", hudMode);
        env.put("RECOMP_HUD_EDGE_PIN", hudEdgePin ? "1" : "0");
        env.put("RECOMP_FRAME_INTERP", String.valueOf(frameInterp));
        env.put("RECOMP_FPS_CAP", fpsCap);
        env.put("RECOMP_ANISO", aniso);
        env.put("RECOMP_FOV", String.valueOf(fov));
        env.put("RECOMP_WEAPON_FOV", String.valueOf(wfov));
        // Controls are now managed live per-game/per-profile in GameMenu -> Controls.
        env.remove("RECOMP_CONTROL_PRESET");
        env.remove("RECOMP_INVERT_Y");
        env.remove("RECOMP_FLIP_BUMPERS");
        env.remove("RECOMP_STICK_LAYOUT");
        env.remove("RECOMP_STICK_RESPONSE");

        StringBuilder sb = new StringBuilder();
        for (Map.Entry<String, String> e : env.entrySet()) {
            sb.append(e.getKey()).append('=').append(e.getValue()).append('\n');
        }
        try (FileOutputStream fos = new FileOutputStream(envFile, false)) {
            fos.write(sb.toString().getBytes(StandardCharsets.UTF_8));
        } catch (Exception ignored) {
        }
    }

    private void launchRecomp(File own, String titleId, String gameDir, String titleLib) {
        new File(own, "last_launch_error.txt").delete();
        writeEnvSettings(own, titleId);
        boolean unlockOn = getSharedPreferences(PREFS, MODE_PRIVATE).getBoolean(KEY_UNLOCK_ALL, true);
        Intent i = new Intent(this, RecompActivity.class);
        i.putExtra(KEY_GAME, gameDir);
        i.putExtra(RecompActivity.KEY_TITLE_LIB, titleLib);
        i.putExtra(RecompActivity.KEY_UNLOCK_ALL, unlockOn);
        if (unlockOn) {
            File saveDir = new File(own, "user/test_saves_100pct/" + titleId);
            saveDir.mkdirs();
            i.putExtra(RecompActivity.KEY_SAVE_DIR, saveDir.getPath());
        }
        startActivity(i);
        finish();
    }

    @Override
    protected void onResume() {
        super.onResume();
        if (collectionOwnDir != null)
            showLastLaunchError(collectionOwnDir);
        if (found != null)
            refresh();                                    // back from the access screen
    }

    // ---- GPU driver importer, save backup & launch diagnostics ----

    private void showPickerStatus(String msg, boolean isError) {
        if (pickerStatus == null)
            return;
        pickerStatus.setTextColor(isError ? Theme.WARN : Theme.GREEN);
        pickerStatus.setText(msg);
        pickerStatus.setVisibility(msg == null || msg.isEmpty() ? View.GONE : View.VISIBLE);
    }

    private void showLastLaunchError(File own) {
        File errFile = new File(own, "last_launch_error.txt");
        if (!errFile.isFile())
            return;
        try (BufferedReader br = new BufferedReader(
                new InputStreamReader(new FileInputStream(errFile), StandardCharsets.UTF_8))) {
            StringBuilder sb = new StringBuilder();
            String line;
            while ((line = br.readLine()) != null) {
                if (sb.length() > 0) sb.append('\n');
                sb.append(line);
            }
            String text = sb.toString().trim();
            if (!text.isEmpty())
                showPickerStatus("Last launch failed: " + text, true);
        } catch (Exception ignored) {
        }
    }

    private static String driverDisplayLabel(String name) {
        return (name == null || name.isEmpty()) ? "System Default" : name;
    }

    private static String currentAdrenoDriver(File own) {
        Map<String, String> env = readEnvFile(new File(own, "recomp_env.txt"));
        String v = env.get("RECOMP_ADRENO_DRIVER");
        return v == null ? "" : v.trim();
    }

    private static void saveEnvMap(File envFile, Map<String, String> env) {
        StringBuilder sb = new StringBuilder();
        for (Map.Entry<String, String> e : env.entrySet()) {
            sb.append(e.getKey()).append('=').append(e.getValue()).append('\n');
        }
        try (FileOutputStream fos = new FileOutputStream(envFile, false)) {
            fos.write(sb.toString().getBytes(StandardCharsets.UTF_8));
        } catch (Exception ignored) {
        }
    }

    private void setActiveAdrenoDriver(File own, String driverName) {
        File envFile = new File(own, "recomp_env.txt");
        Map<String, String> env = readEnvFile(envFile);
        if (driverName == null || driverName.isEmpty())
            env.remove("RECOMP_ADRENO_DRIVER");
        else
            env.put("RECOMP_ADRENO_DRIVER", driverName);
        saveEnvMap(envFile, env);
        if (activeDriverTitle != null)
            activeDriverTitle.setText("Active GPU Driver: " + driverDisplayLabel(driverName));
    }

    private void cycleAdrenoDriver(File own) {
        File drvDir = new File(own, "gpu_driver");
        List<String> choices = new ArrayList<>();
        choices.add(""); // System Default
        File[] kids = drvDir.listFiles();
        if (kids != null) {
            List<String> sos = new ArrayList<>();
            for (File k : kids) {
                if (k.isFile() && k.getName().toLowerCase(Locale.US).endsWith(".so"))
                    sos.add(k.getName());
            }
            Collections.sort(sos);
            choices.addAll(sos);
        }
        String cur = currentAdrenoDriver(own);
        int idx = choices.indexOf(cur);
        String next = choices.get((idx + 1) % choices.size());
        setActiveAdrenoDriver(own, next);
        showPickerStatus("GPU driver set to " + driverDisplayLabel(next), false);
    }

    private void pickDriverZip() {
        Intent i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
        i.addCategory(Intent.CATEGORY_OPENABLE);
        i.setType("application/zip");
        i.putExtra(Intent.EXTRA_MIME_TYPES, new String[] { "application/zip", "application/octet-stream", "*/*" });
        try {
            startActivityForResult(i, PICK_DRIVER_ZIP);
        } catch (Exception e) {
            showPickerStatus("No file picker available to select a driver .zip.", true);
        }
    }

    private void importDriverZipUri(File own, Uri uri) {
        showPickerStatus("Importing GPU driver package...", false);
        new Thread(() -> {
            String err = null;
            String installedName = null;
            try {
                String metaLibName = null;
                Map<String, byte[]> soBlobs = new LinkedHashMap<>();
                try (InputStream is = getContentResolver().openInputStream(uri)) {
                    if (is == null)
                        throw new Exception("Unable to open selected .zip");
                    try (ZipInputStream zis = new ZipInputStream(is)) {
                        ZipEntry entry;
                        byte[] buf = new byte[65536];
                        while ((entry = zis.getNextEntry()) != null) {
                            if (entry.isDirectory())
                                continue;
                            String rawName = entry.getName().replace('\\', '/');
                            if (rawName.contains(".."))
                                continue;
                            String base = new File(rawName).getName();
                            if ("meta.json".equalsIgnoreCase(base)) {
                                ByteArrayOutputStream bos = new ByteArrayOutputStream();
                                int n;
                                while ((n = zis.read(buf)) > 0 && bos.size() < 262144)
                                    bos.write(buf, 0, n);
                                JSONObject obj = new JSONObject(new String(bos.toByteArray(), StandardCharsets.UTF_8));
                                String ln = obj.optString("libraryName", "").trim();
                                if (!ln.isEmpty() && !ln.contains("/") && !ln.contains("\\") && !ln.contains(".."))
                                    metaLibName = ln;
                            } else if (base.toLowerCase(Locale.US).endsWith(".so")) {
                                ByteArrayOutputStream bos = new ByteArrayOutputStream();
                                int n;
                                while ((n = zis.read(buf)) > 0)
                                    bos.write(buf, 0, n);
                                soBlobs.put(base, bos.toByteArray());
                            }
                        }
                    }
                }
                if (soBlobs.isEmpty())
                    throw new Exception("No .so Vulkan driver library found inside .zip");
                String chosen = (metaLibName != null && soBlobs.containsKey(metaLibName))
                    ? metaLibName : soBlobs.keySet().iterator().next();
                File drvDir = new File(own, "gpu_driver");
                drvDir.mkdirs();
                File outFile = new File(drvDir, chosen);
                try (FileOutputStream fos = new FileOutputStream(outFile, false)) {
                    fos.write(soBlobs.get(chosen));
                }
                installedName = chosen;
            } catch (Exception e) {
                err = e.getMessage() != null ? e.getMessage() : e.toString();
            }
            final String fErr = err;
            final String fName = installedName;
            runOnUiThread(() -> {
                if (fErr != null) {
                    showPickerStatus("Driver import failed: " + fErr, true);
                } else {
                    setActiveAdrenoDriver(own, fName);
                    showPickerStatus("Imported & activated GPU driver: " + fName, false);
                }
            });
        }, "import-driver").start();
    }

    private void backupSaves(File own) {
        showPickerStatus("Backing up TS2 & TSFP saves...", false);
        new Thread(() -> {
            String err = null;
            String summary = null;
            try {
                String stamp = new SimpleDateFormat("yyyyMMdd_HHmmss", Locale.US).format(new Date());
                String zipName = "ts_saves_" + stamp + ".zip";
                File backupDir = new File(own, "save_backups");
                backupDir.mkdirs();
                File outZip = new File(backupDir, zipName);
                int[] count = { 0 };
                try (ZipOutputStream zos = new ZipOutputStream(new FileOutputStream(outZip))) {
                    addDirToZip(new File(own, "hdd/UDATA/4553000a"), "hdd/UDATA/4553000a", zos, count);
                    addDirToZip(new File(own, "hdd/UDATA/45410066"), "hdd/UDATA/45410066", zos, count);
                    addDirToZip(new File(own, "user/test_saves_100pct"), "user/test_saves_100pct", zos, count);
                    addDirToZip(new File(own, "user/controls"), "user/controls", zos, count);
                }
                if (count[0] == 0) {
                    outZip.delete();
                    throw new Exception("No save or control files found yet.");
                }
                String mirrorNote = "";
                if (haveAccess()) {
                    File dlDir = Environment.getExternalStoragePublicDirectory(Environment.DIRECTORY_DOWNLOADS);
                    if (dlDir != null && (dlDir.isDirectory() || dlDir.mkdirs())) {
                        File mirror = new File(dlDir, zipName);
                        copyFile(outZip, mirror);
                        mirrorNote = " + Downloads/" + zipName;
                    }
                }
                summary = "Backed up " + count[0] + " files to save_backups/" + zipName + mirrorNote;
            } catch (Exception e) {
                err = e.getMessage() != null ? e.getMessage() : e.toString();
            }
            final String fErr = err;
            final String fSummary = summary;
            runOnUiThread(() -> {
                if (fErr != null) showPickerStatus("Save backup failed: " + fErr, true);
                else showPickerStatus(fSummary, false);
            });
        }, "backup-saves").start();
    }

    private static void addDirToZip(File dir, String prefix, ZipOutputStream zos, int[] count) throws Exception {
        if (!dir.isDirectory())
            return;
        File[] kids = dir.listFiles();
        if (kids == null)
            return;
        Arrays.sort(kids);
        byte[] buf = new byte[65536];
        for (File k : kids) {
            String rel = prefix + "/" + k.getName();
            if (k.isDirectory()) {
                addDirToZip(k, rel, zos, count);
            } else if (k.isFile()) {
                zos.putNextEntry(new ZipEntry(rel));
                try (FileInputStream fis = new FileInputStream(k)) {
                    int n;
                    while ((n = fis.read(buf)) > 0)
                        zos.write(buf, 0, n);
                }
                zos.closeEntry();
                count[0]++;
            }
        }
    }

    private static void copyFile(File src, File dst) throws Exception {
        byte[] buf = new byte[65536];
        try (FileInputStream fis = new FileInputStream(src);
             FileOutputStream fos = new FileOutputStream(dst, false)) {
            int n;
            while ((n = fis.read(buf)) > 0)
                fos.write(buf, 0, n);
        }
    }

    // ---- the screen ----

    private void build() {
        ScrollView scroll = new ScrollView(this);
        scroll.setBackground(Theme.background());
        scroll.setFillViewport(true);
        LinearLayout box = new LinearLayout(this);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setGravity(Gravity.CENTER_HORIZONTAL);
        int pad = dp(32);
        box.setPadding(pad, dp(28), pad, pad);
        scroll.addView(box);

        box.addView(Theme.text(this, getApplicationInfo().loadLabel(getPackageManager()).toString(),
                               28, Theme.TEXT, true));
        TextView sub = Theme.text(this, "Choose your copy of the game", 18, Theme.GREEN, false);
        sub.setPadding(0, dp(10), 0, dp(4));
        box.addView(sub);
        TextView how = Theme.text(this, "A folder holding " + bootXbe() + ", or a disc image (.iso). "
                                  + "It is only read: the game is built from it on this device, once.",
                                  14, Theme.TEXT_DIM, false);
        how.setPadding(0, 0, 0, dp(18));
        box.addView(how);

        message = Theme.text(this, "", 14, Theme.WARN, false);
        message.setPadding(0, 0, 0, dp(12));
        message.setVisibility(View.GONE);
        box.addView(message);

        accessButton = button("Allow access to files",
                              "Needed to read your game where it is", v -> askAccess());
        LinearLayout.LayoutParams alp = wide();
        alp.setMargins(dp(6), dp(6), dp(6), dp(6));
        box.addView(accessButton, alp);

        LinearLayout row = new LinearLayout(this);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER);
        folderButton = button("Choose game folder", "The folder with " + bootXbe(), v -> pick(PICK_FOLDER));
        imageButton = button("Choose disc image", "An .iso of the game", v -> pick(PICK_IMAGE));
        LinearLayout.LayoutParams half = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        half.setMargins(dp(6), dp(6), dp(6), dp(6));
        row.addView(folderButton, half);
        row.addView(imageButton, new LinearLayout.LayoutParams(half));
        box.addView(row, wide());

        foundTitle = Theme.text(this, "", 12, Theme.TEXT_DIM, true);
        foundTitle.setLetterSpacing(0.08f);
        foundTitle.setGravity(Gravity.START);
        foundTitle.setPadding(dp(6), dp(22), 0, dp(6));
        box.addView(foundTitle, wide());
        found = new LinearLayout(this);
        found.setOrientation(LinearLayout.VERTICAL);
        box.addView(found, wide());

        setContentView(scroll);
        refresh();
    }

    private LinearLayout.LayoutParams wide() {
        LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
            Math.min(dp(760), getResources().getDisplayMetrics().widthPixels - dp(64)),
            ViewGroup.LayoutParams.WRAP_CONTENT);
        lp.gravity = Gravity.CENTER_HORIZONTAL;
        return lp;
    }

    private boolean haveAccess() {
        return Build.VERSION.SDK_INT < 30 || Environment.isExternalStorageManager();
    }

    /* Shows what fits the access the app has now, and looks for copies. */
    private void refresh() {
        boolean access = haveAccess();
        accessButton.setVisibility(access ? View.GONE : View.VISIBLE);
        folderButton.setEnabled(access);
        imageButton.setEnabled(access);
        folderButton.setAlpha(access ? 1f : 0.4f);
        imageButton.setAlpha(access ? 1f : 0.4f);
        found.removeAllViews();
        (access ? folderButton : accessButton).requestFocus();
        if (!access) {
            foundTitle.setText("");
            return;
        }
        foundTitle.setText("LOOKING FOR COPIES ON THIS DEVICE…");
        final int gen = ++scanGeneration;
        new Thread(() -> {
            List<String> copies = scan();
            runOnUiThread(() -> {
                if (gen != scanGeneration) return;
                foundTitle.setText(copies.isEmpty()
                    ? "NO COPIES FOUND IN roms/, Download/, games/ OR ON AN SD CARD"
                    : "FOUND ON THIS DEVICE");
                for (String c : copies) {
                    File f = new File(c);
                    View b = button(f.getName(), (f.isFile() ? "Disc image · " : "Folder · ") + f.getParent(),
                                    v -> choose(c));
                    LinearLayout.LayoutParams lp = new LinearLayout.LayoutParams(
                        ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT);
                    lp.setMargins(dp(6), dp(4), dp(6), dp(4));
                    found.addView(b, lp);
                }
            });
        }, "find-copies").start();
    }

    private void askAccess() {
        startActivity(new Intent(Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                                 Uri.parse("package:" + getPackageName())));
    }

    private void say(String s) {
        message.setText(s);
        message.setVisibility(s.isEmpty() ? View.GONE : View.VISIBLE);
    }

    // ---- Android's file picker ----

    private void pick(int what) {
        say("");
        Intent i;
        if (what == PICK_FOLDER) {
            i = new Intent(Intent.ACTION_OPEN_DOCUMENT_TREE);
        } else {
            i = new Intent(Intent.ACTION_OPEN_DOCUMENT);
            i.addCategory(Intent.CATEGORY_OPENABLE);
            // An .iso has no agreed MIME type; providers give it several.
            i.setType("*/*");
        }
        try {
            startActivityForResult(i, what);
        } catch (Exception e) {
            say("This device has no file picker. Choose a copy found below.");
        }
    }

    @Override
    protected void onActivityResult(int request, int result, Intent data) {
        super.onActivityResult(request, result, data);
        if (result != RESULT_OK || data == null || data.getData() == null)
            return;
        Uri uri = data.getData();
        if (request == PICK_DRIVER_ZIP) {
            if (collectionOwnDir != null)
                importDriverZipUri(collectionOwnDir, uri);
            return;
        }
        String path = request == PICK_FOLDER ? treePath(uri) : documentPath(uri);
        if (path == null) {
            say("That place does not give the app a file path. In the picker, choose it from "
                + "the device's own storage or SD card (its menu lists them), not from Recent or Downloads.");
            return;
        }
        if (request == PICK_FOLDER && !new File(path, bootXbe()).isFile()) {
            say("There is no " + bootXbe() + " in " + path + ". Choose the game's own folder, the one holding it.");
            return;
        }
        if (request == PICK_IMAGE && !new File(path).isFile()) {
            say("Cannot read " + path + ".");
            return;
        }
        choose(path);
    }

    /* A folder chosen in the picker, as a path: the external storage
     * provider names it volume:relative ("primary:roms/xbox/Game"). */
    private static String treePath(Uri uri) {
        try {
            return idPath(DocumentsContract.getTreeDocumentId(uri));
        } catch (Exception e) {
            return null;
        }
    }

    private static String documentPath(Uri uri) {
        try {
            String id = DocumentsContract.getDocumentId(uri);
            if (id.startsWith("raw:"))                      // the Downloads provider, sometimes
                return id.substring(4);
            if ("com.android.externalstorage.documents".equals(uri.getAuthority()))
                return idPath(id);
        } catch (Exception e) {
            // fall through
        }
        return null;
    }

    private static String idPath(String id) {
        int colon = id.indexOf(':');
        if (colon < 0)
            return null;
        String volume = id.substring(0, colon), rel = id.substring(colon + 1);
        String root = "primary".equalsIgnoreCase(volume)
            ? Environment.getExternalStorageDirectory().getPath() : "/storage/" + volume;
        return rel.isEmpty() ? root : root + "/" + rel;
    }

    // ---- copies found without asking ----

    private String meta(String key) {
        try {
            ApplicationInfo ai = getPackageManager().getApplicationInfo(
                getPackageName(), PackageManager.GET_META_DATA);
            if (ai.metaData != null)
                return ai.metaData.getString(key);
        } catch (PackageManager.NameNotFoundException e) {
            // fall through
        }
        return null;
    }

    private String expectedSha1() {
        // The release's images, comma separated (PAL, USA, ...).
        String s = meta("xboxrecomp.xbe_sha1");
        return s != null && s.length() >= 40 ? s.toLowerCase() : null;
    }

    /* The XBE the game boots: default.xbe unless the recipe names another
     * (Gladius's gladius_eng.xbe beside a language launcher). */
    private String bootXbe() {
        if (bootXbe == null) {
            String s = meta("xboxrecomp.xbe");
            bootXbe = s != null && !s.isEmpty() ? s : "default.xbe";
        }
        return bootXbe;
    }

    private String bootXbe;

    private List<String> scan() {
        String want = expectedSha1();
        List<String> out = new ArrayList<>();
        File root = Environment.getExternalStorageDirectory();
        // Shared storage ignores case: roms/ and ROMs/ are one folder.
        for (String d : new String[] { "roms", "Download", "games" })
            look(new File(root, d), 0, want, out);
        File[] cards = new File("/storage").listFiles();
        if (cards != null)
            for (File c : cards)
                if (!c.getName().equals("emulated") && !c.getName().equals("self"))
                    look(c, 0, want, out);                 // an SD card
        return out;
    }

    private void look(File dir, int depth, String want, List<String> out) {
        if (depth > MAX_DEPTH || dir == null || !dir.isDirectory())
            return;
        File xbe = new File(dir, bootXbe());
        if (xbe.isFile()) {
            String digest = sha1(xbe);
            if (want == null || (!digest.isEmpty() && want.contains(digest)))
                add(out, dir.getPath());
            return;
        }
        File[] kids = dir.listFiles();
        if (kids == null)
            return;
        for (File k : kids) {
            if (k.isDirectory() && !k.getName().startsWith("."))
                look(k, depth + 1, want, out);
            else if (k.isFile() && isImage(k) && isXboxImage(k))
                add(out, k.getPath());
        }
    }

    private static void add(List<String> out, String path) {
        for (String p : out)
            if (p.equalsIgnoreCase(path))
                return;
        out.add(path);
    }

    private static String sha1(File f) {
        try (InputStream in = new FileInputStream(f)) {
            MessageDigest md = MessageDigest.getInstance("SHA-1");
            byte[] buf = new byte[1 << 16];
            int n;
            while ((n = in.read(buf)) > 0)
                md.update(buf, 0, n);
            StringBuilder sb = new StringBuilder();
            for (byte b : md.digest())
                sb.append(String.format("%02x", b));
            return sb.toString();
        } catch (Exception e) {
            return "";
        }
    }

    /* A folder holding the game, or a disc image of it. */
    private boolean hasGame(String dir) {
        if (dir == null)
            return false;
        File f = new File(dir);
        if (f.isFile())
            return isImage(f);
        return new File(f, bootXbe()).isFile();
    }

    /* Whether a disc image is an Xbox one: its XDVDFS volume descriptor, at
     * sector 32 of the game partition, starts with the magic. The bases are
     * the ones tools/xiso/xdvdfs.py tries, for bare and full-disc dumps. */
    private static final long[] XISO_BASES = { 0x00000000L, 0x0000FD90L, 0x00030600L,
                                               0x0FD90000L, 0x18300000L };
    private static final byte[] XISO_MAGIC = "MICROSOFT*XBOX*MEDIA".getBytes();

    private static boolean isXboxImage(File f) {
        try (RandomAccessFile r = new RandomAccessFile(f, "r")) {
            byte[] b = new byte[XISO_MAGIC.length];
            for (long base : XISO_BASES) {
                long at = base + 32L * 2048L;
                if (at + b.length > r.length())
                    continue;
                r.seek(at);
                r.readFully(b);
                if (java.util.Arrays.equals(b, XISO_MAGIC))
                    return true;
            }
        } catch (Exception e) {
            // not readable: not offered
        }
        return false;
    }

    private static boolean isImage(File f) {
        String n = f.getName().toLowerCase();
        return n.endsWith(".iso") || n.endsWith(".xiso");
    }

    // ---- going on ----

    private void choose(String path) {
        getSharedPreferences(PREFS, MODE_PRIVATE).edit().putString(KEY_GAME, path).apply();
        start(path);
    }

    /* The game is built from this copy on the device first (BuildActivity),
     * or found built already, and then started. */
    private void start(String path) {
        Intent i = new Intent(this, BuildActivity.class);
        i.putExtra(BuildActivity.EXTRA_SOURCE, path);
        startActivity(i);
        finish();
    }

    @Override
    public boolean dispatchKeyEvent(KeyEvent e) {
        // A pad's B leaves, as Back does.
        if (e.getKeyCode() == KeyEvent.KEYCODE_BUTTON_B) {
            if (e.getAction() == KeyEvent.ACTION_UP)
                finish();
            return true;
        }
        return super.dispatchKeyEvent(e);
    }

    // ---- views ----

    /* A big button: a title and a line under it, on a launcher panel that
     * lights with the focus (a pad) or the press (a finger). */
    private View button(String title, String line, View.OnClickListener click) {
        LinearLayout b = new LinearLayout(this);
        b.setOrientation(LinearLayout.VERTICAL);
        b.setPadding(dp(18), dp(14), dp(18), dp(14));
        b.setFocusable(true);
        b.setClickable(true);
        b.setOnClickListener(click);
        b.setBackground(Theme.panel(this));
        TextView t = Theme.text(this, title, 17, Theme.TEXT, true);
        t.setGravity(Gravity.START);
        b.addView(t);
        TextView l = Theme.text(this, line, 13, Theme.TEXT_DIM, false);
        l.setGravity(Gravity.START);
        l.setSingleLine(true);
        l.setEllipsize(TextUtils.TruncateAt.MIDDLE);
        b.addView(l);
        return b;
    }

    private int dp(int v) {
        return Theme.dp(this, v);
    }
}
