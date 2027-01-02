package org.xboxrecomp.app;

import android.app.Activity;
import android.app.AlertDialog;
import android.graphics.Color;
import android.graphics.Typeface;
import android.graphics.drawable.GradientDrawable;
import android.graphics.drawable.StateListDrawable;
import android.text.InputType;
import android.util.TypedValue;
import android.view.Gravity;
import android.view.KeyEvent;
import android.view.View;
import android.view.ViewGroup;
import android.widget.EditText;
import android.widget.FrameLayout;
import android.widget.LinearLayout;
import android.widget.ScrollView;
import android.widget.SeekBar;
import android.widget.TextView;

import java.util.HashMap;
import java.util.Map;

/*
 * The in-game menu: a panel down the right of the screen, opened with Back.
 * Resume, Settings and Quit game; Settings are the ones the runtime can
 * change while the title runs, plus two read at start, named "(requires
 * restart)".
 *
 * Plain views, built in code (the APK has no layout resources), focusable so
 * a pad's d-pad moves through them, A chooses and B goes back. While it is
 * open the title is held at its next frame (RecompActivity.nativeMenu), so
 * the last frame stays on screen behind it.
 */
final class GameMenu {
    interface Host {
        String settings();                    // key=value;...
        void set(String key, String value);
        void opened(boolean open);
        void quit();
    }

    // The launcher's colours (Theme).
    private static final int PANEL = 0xF00A1208;
    private static final int TEXT = Theme.TEXT;
    private static final int MUTED = Theme.TEXT_DIM;
    private static final int ACCENT = Theme.GREEN;

    private static final String[] CAPS = { "adaptive", "60", "30", "off" };
    private static final String[] CAP_NAMES = { "Adaptive", "60 fps", "30 fps", "Off" };
    private static final String[] TOUCH = { "auto", "on", "off" };
    private static final String[] TOUCH_NAMES = { "Automatic", "On", "Off" };
    private static final String[] SYSLINK = { "off", "host", "join", "udp" };
    private static final String[] SYSLINK_NAMES = { "Off", "Host", "Join", "UDP Bridge (XLink)" };
    private static final String[] ANISO = { "0", "1", "2", "4", "8", "16" };
    private static final String[] ANISO_NAMES = { "Off", "1x", "2x", "4x", "8x", "16x" };
    private static final String[] GYRO_MODES = { "off", "ads", "always" };
    private static final String[] GYRO_NAMES = { "Off", "ADS Only (LT)", "Always On" };
    private static final String[] GYRO_NOTES = {
        "Disabled (default, zero sensor overhead)",
        "Active while holding aim (LT or Spartan R3)",
        "Always adds handheld/pad gyro to right stick"
    };

    private static final String[] PORTS = { "0", "1", "2", "3" };
    private static final String[] PORT_NAMES = { "Player 1", "Player 2", "Player 3", "Player 4" };
    private static final String[] PROFILES = { "0", "1", "2", "3" };
    private static final String[] PROFILE_NAMES = { "Profile 1", "Profile 2", "Profile 3", "Profile 4" };
    private static final String[] PRESETS = { "classic", "duty_calls", "spartan", "tactical", "ps2_classic" };
    private static final String[] PRESET_NAMES = { "Classic", "Duty Calls", "Spartan", "Tactical", "PS2 Classic" };
    private static final String[] PRESET_NOTES = {
        "Native Xbox: RT Fire, LT Aim, B Crouch, L3 Crouch, R3 Aim",
        "LT Aim \u00B7 RT Fire \u00B7 X Reload \u00B7 B Crouch (RB/LB intact)",
        "R3 Zoom (LT\u2194R3) \u00B7 RT Fire \u00B7 X Reload \u00B7 L3 Crouch",
        "L3\u2194R3 (crouch on R3, aim/zoom on L3)",
        "RT\u2194RB \u00B7 LT\u2194LB (R1/L1 fire & aim)"
    };
    private static final String[] INVERTS = { "default", "invert", "normal" };
    private static final String[] INVERT_NAMES = { "Game Default", "Force Invert", "Force Normal" };
    private static final String[] INVERT_NOTES = {
        "Uses the game's own pitch setting",
        "Always inverted (flips TSFP; keeps TS2)",
        "Always non-inverted (un-inverts TS2)"
    };
    private static final String[] LAYOUTS = { "default", "southpaw", "legacy", "tsfp_radical" };
    private static final String[] LAYOUT_NAMES = { "Default", "Southpaw", "Legacy", "TSFP Radical" };
    private static final String[] LAYOUT_NOTES = {
        "L: Move/Strafe \u00B7 R: Look/Turn",
        "L: Look/Turn \u00B7 R: Move/Strafe",
        "L: Move/Turn \u00B7 R: Look/Strafe (LX\u2194RX)",
        "Legacy Southpaw: L: Look/Strafe \u00B7 R: Move/Turn"
    };
    private static final String[] RESPONSES = { "default", "tight", "smooth", "custom" };
    private static final String[] RESPONSE_NAMES = { "Game Default", "Tight", "Smooth", "Custom" };
    private static final String[] RESPONSE_NOTES = {
        "RP5 default: 1600 dz / 1.05 curve",
        "Snappy linear: 1000 dz / 1.00 curve",
        "Fine center: 2800 dz / 1.50 curve",
        "Uses live Deadzone & Curve sliders below"
    };

    private final Activity activity;
    private final Host host;
    private final FrameLayout root;
    private final LinearLayout panel;
    private boolean open;
    private boolean inSubPage;      // Settings: Back returns to the main page
    private View modal;             // the quit question, over everything; null when not shown
    private View quitButton;
    private Map<String, String> values = new HashMap<>();

    GameMenu(Activity activity, Host host) {
        this.activity = activity;
        this.host = host;
        root = new FrameLayout(activity);
        root.setBackgroundColor(0x66000000);
        root.setVisibility(View.GONE);
        root.setOnClickListener(v -> close());      // a tap beside the panel closes it
        // Clickable views take the focus by default (Android 8 on); the
        // shade and the panel are only there to be tapped, never focused.
        root.setFocusable(false);
        panel = new LinearLayout(activity);
        panel.setOrientation(LinearLayout.VERTICAL);
        {
            // A launcher slab down the right, rimmed in the green on its open side.
            GradientDrawable bg = new GradientDrawable(GradientDrawable.Orientation.LEFT_RIGHT,
                                                       new int[] { 0xF0101A0C, PANEL });
            panel.setBackground(bg);
        }
        panel.setClickable(true);                    // taps on the panel stay there
        panel.setFocusable(false);
        int pad = dp(20);
        panel.setPadding(pad, pad, pad, pad);
        FrameLayout.LayoutParams lp = new FrameLayout.LayoutParams(
            Math.min(dp(460), (int)(activity.getResources().getDisplayMetrics().widthPixels * 0.48f)),
            ViewGroup.LayoutParams.MATCH_PARENT, Gravity.END);
        root.addView(panel, lp);
        activity.addContentView(root, new ViewGroup.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
    }

    boolean isOpen() { return open; }

    void toggle() {
        if (open) {
            if (modal != null) closeModal();
            else if (inSubPage) showMain();
            else close();
        } else {
            openMenu();
        }
    }

    void openMenu() {
        open = true;
        host.opened(true);
        showMain();
        root.setVisibility(View.VISIBLE);
        root.bringToFront();
    }

    void close() {
        if (!open) return;
        closeModal();
        open = false;
        root.setVisibility(View.GONE);
        host.opened(false);
    }

    /* A key while the menu is open (a pad's, or a keyboard's). The menu moves
     * its own focus: SDL's activity takes the arrow keys before Android's
     * focus movement would see them. Up/down (and left/right outside a
     * slider) go to the next row that way, A or Enter presses the focused
     * row, B goes back a page or closes, Start closes. Always used here. */
    boolean onKey(KeyEvent e) {
        int code = e.getKeyCode();
        boolean up = e.getAction() == KeyEvent.ACTION_UP;
        View focus = root.findFocus();

        switch (code) {
        case KeyEvent.KEYCODE_BUTTON_B:
            if (up) toggle();
            return true;
        case KeyEvent.KEYCODE_BUTTON_START:
            if (up) close();
            return true;
        case KeyEvent.KEYCODE_BUTTON_A:
        case KeyEvent.KEYCODE_DPAD_CENTER:
        case KeyEvent.KEYCODE_ENTER:
            if (up && focus != null) focus.performClick();
            else if (up) focusFirst();
            return true;
        case KeyEvent.KEYCODE_DPAD_UP:
        case KeyEvent.KEYCODE_DPAD_DOWN:
        case KeyEvent.KEYCODE_DPAD_LEFT:
        case KeyEvent.KEYCODE_DPAD_RIGHT: {
            if (up) return true;
            boolean sideways = code == KeyEvent.KEYCODE_DPAD_LEFT || code == KeyEvent.KEYCODE_DPAD_RIGHT;
            if (focus instanceof SeekBar && sideways) {
                SeekBar bar = (SeekBar)focus;
                int step = bar.getMax() <= 50 ? 1 : Math.max(1, bar.getMax() / 18);
                bar.setProgress(bar.getProgress() + (code == KeyEvent.KEYCODE_DPAD_RIGHT ? step : -step), true);
                return true;
            }
            if (focus == null) {
                focusFirst();
                return true;
            }
            int dir = code == KeyEvent.KEYCODE_DPAD_UP ? View.FOCUS_UP :
                      code == KeyEvent.KEYCODE_DPAD_DOWN ? View.FOCUS_DOWN :
                      code == KeyEvent.KEYCODE_DPAD_LEFT ? View.FOCUS_LEFT : View.FOCUS_RIGHT;
            View next = focus.focusSearch(dir);
            // Stay inside what is showing: the question while it is up.
            if (next != null && (modal == null || isInside(next, modal)))
                next.requestFocus();
            return true;
        }
        default:
            return true;                // nothing reaches the game while the menu is open
        }
    }

    private void focusFirst() {
        View top = modal != null ? modal : panel;
        java.util.ArrayList<View> all = top.getFocusables(View.FOCUS_DOWN);
        if (!all.isEmpty()) all.get(0).requestFocus();
    }

    private static boolean isInside(View v, View parent) {
        for (android.view.ViewParent p = v.getParent(); p != null; p = p.getParent())
            if (p == parent) return true;
        return false;
    }

    // ---- pages ----

    private void showMain() {
        inSubPage = false;
        panel.removeAllViews();
        panel.addView(title("Paused"));
        View resume = button("Resume", v -> close());
        panel.addView(resume);
        panel.addView(button("Controls", v -> showControls()));
        panel.addView(button("Settings", v -> showSettings()));
        quitButton = button("Quit game", v -> showQuit());
        panel.addView(quitButton);
        TextView hint = text(ButtonGlyphs.menuHint(ButtonGlyphs.read(activity)), 12, MUTED, false);
        hint.setPadding(dp(12), dp(20), dp(12), 0);
        panel.addView(hint);
        resume.requestFocus();
    }

    private void showControls() {
        inSubPage = true;
        values = parse(host.settings());
        panel.removeAllViews();
        panel.addView(title("Controls"));
        ScrollView scroll = new ScrollView(activity);
        LinearLayout list = new LinearLayout(activity);
        list.setOrientation(LinearLayout.VERTICAL);
        scroll.addView(list);
        panel.addView(scroll, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        final boolean[] syncing = { false };

        list.addView(section("Per-Player Profile"));
        int portIdx = indexOf(PORTS, values.get("ctl_port"));
        TextView portVal = valueText(PORT_NAMES[portIdx]);
        View first = row("Player Port", "Assigns a profile slot to P1\u2013P4", portVal);
        first.setOnClickListener(v -> {
            int next = (indexOf(PORTS, values.get("ctl_port")) + 1) % PORTS.length;
            host.set("ctl_port", PORTS[next]);
            showControls();
        });
        list.addView(first);

        int profIdx = indexOf(PROFILES, values.get("ctl_profile"));
        TextView profVal = valueText(PROFILE_NAMES[profIdx]);
        View profRow = row("Control Profile", "Active slot for " + PORT_NAMES[portIdx] + " (saved per game)", profVal);
        profRow.setOnClickListener(v -> {
            int next = (indexOf(PROFILES, values.get("ctl_profile")) + 1) % PROFILES.length;
            host.set("ctl_profile", PROFILES[next]);
            showControls();
        });
        list.addView(profRow);

        String glyphStyle = ButtonGlyphs.read(activity);

        list.addView(section("Buttons & Aim"));
        int glyphIdx = indexOf(ButtonGlyphs.STYLES, glyphStyle);
        TextView glyphVal = valueText(ButtonGlyphs.STYLE_NAMES[glyphIdx]);
        TextView glyphNote = text(ButtonGlyphs.STYLE_NOTES[glyphIdx], 12, MUTED, false);
        View glyphRow = rowWithNoteView("Button Prompt Glyphs", glyphNote, glyphVal);
        glyphRow.setOnClickListener(v -> {
            String next = ButtonGlyphs.next(ButtonGlyphs.read(activity));
            ButtonGlyphs.write(activity, next);
            showControls();
        });
        list.addView(glyphRow);

        dynamicChoiceRow(list, "Button Preset", "ctl_preset", PRESETS, PRESET_NAMES,
                         ButtonGlyphs.presetNotes(glyphStyle));
        dynamicChoiceRow(list, "Invert Y-Axis", "ctl_invert_y", INVERTS, INVERT_NAMES, INVERT_NOTES);
        toggleRow(list, "Flip Bumpers / Triggers", ButtonGlyphs.flipBumpersNote(glyphStyle), "ctl_flip_bumpers");
        toggleRow(list, "Bumpers as Triggers", ButtonGlyphs.bumpersAsTriggersNote(glyphStyle), "ctl_bumpers_as_triggers");
        dynamicChoiceRow(list, "Stick Layout", "ctl_stick_layout", LAYOUTS, LAYOUT_NAMES, LAYOUT_NOTES);

        list.addView(section("Handheld Gyro Aim"));
        dynamicChoiceRow(list, "Gyro Aim", "ctl_gyro_mode", GYRO_MODES,
                         ButtonGlyphs.gyroNames(glyphStyle), ButtonGlyphs.gyroNotes(glyphStyle));
        int gsensNow = clampInt(parseInt(values.get("ctl_gyro_sens"), 100), 20, 300);
        final TextView gsensLabel = text("Gyro Sensitivity  " + gsensNow + "%", 16, TEXT, false);
        final SeekBar gsensBar = new SeekBar(activity);
        gsensBar.setMax(28); // 20..300 step 10
        gsensBar.setProgress(Math.round((gsensNow - 20) / 10f));
        gsensBar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar s, int p, boolean fromUser) {
                int sens = 20 + p * 10;
                gsensLabel.setText("Gyro Sensitivity  " + sens + "%");
                values.put("ctl_gyro_sens", String.valueOf(sens));
                host.set("ctl_gyro_sens", String.valueOf(sens));
            }
            @Override public void onStartTrackingTouch(SeekBar s) { }
            @Override public void onStopTrackingTouch(SeekBar s) { }
        });
        list.addView(wrapSlider(gsensLabel, gsensBar));

        list.addView(section("Stick Feel (Live)"));
        int respIdx = indexOf(RESPONSES, values.get("ctl_stick_response"));
        final TextView respVal = valueText(RESPONSE_NAMES[respIdx]);
        final TextView respNote = text(RESPONSE_NOTES[respIdx], 12, MUTED, false);

        int dzNow = clampInt(parseInt(values.get("ctl_deadzone"), 1600), 500, 5000);
        float curveNow = clampFloat(parseFloat(values.get("ctl_stick_curve"), 1.05f), 0.80f, 2.00f);

        final TextView dzLabel = text(formatDeadzone(dzNow), 16, TEXT, false);
        final SeekBar dzBar = new SeekBar(activity);
        dzBar.setMax(45); // 500..5000 step 100
        dzBar.setProgress(Math.round((dzNow - 500) / 100f));

        final TextView curveLabel = text(formatCurve(curveNow), 16, TEXT, false);
        final SeekBar curveBar = new SeekBar(activity);
        curveBar.setMax(24); // 0.80..2.00 step 0.05
        curveBar.setProgress(Math.round((curveNow - 0.80f) / 0.05f));

        View respRow = rowWithNoteView("Stick Response", respNote, respVal);
        respRow.setOnClickListener(v -> {
            int next = (indexOf(RESPONSES, values.get("ctl_stick_response")) + 1) % RESPONSES.length;
            values.put("ctl_stick_response", RESPONSES[next]);
            respVal.setText(RESPONSE_NAMES[next]);
            respNote.setText(RESPONSE_NOTES[next]);
            host.set("ctl_stick_response", RESPONSES[next]);
            if (next < 3) {
                int targetDz = next == 1 ? 1000 : next == 2 ? 2800 : 1600;
                float targetCurve = next == 1 ? 1.00f : next == 2 ? 1.50f : 1.05f;
                syncing[0] = true;
                dzBar.setProgress((targetDz - 500) / 100);
                dzLabel.setText(formatDeadzone(targetDz));
                curveBar.setProgress(Math.round((targetCurve - 0.80f) / 0.05f));
                curveLabel.setText(formatCurve(targetCurve));
                values.put("ctl_deadzone", String.valueOf(targetDz));
                values.put("ctl_stick_curve", String.format(java.util.Locale.US, "%.2f", targetCurve));
                syncing[0] = false;
            }
        });
        list.addView(respRow);

        dzBar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar s, int p, boolean fromUser) {
                if (syncing[0]) return;
                int dz = 500 + p * 100;
                dzLabel.setText(formatDeadzone(dz));
                values.put("ctl_deadzone", String.valueOf(dz));
                values.put("ctl_stick_response", "custom");
                respVal.setText(RESPONSE_NAMES[3]);
                respNote.setText(RESPONSE_NOTES[3]);
                host.set("ctl_deadzone", String.valueOf(dz));
            }
            @Override public void onStartTrackingTouch(SeekBar s) { }
            @Override public void onStopTrackingTouch(SeekBar s) { }
        });
        list.addView(wrapSlider(dzLabel, dzBar));

        curveBar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar s, int p, boolean fromUser) {
                if (syncing[0]) return;
                float c = 0.80f + p * 0.05f;
                String cs = String.format(java.util.Locale.US, "%.2f", c);
                curveLabel.setText(formatCurve(c));
                values.put("ctl_stick_curve", cs);
                values.put("ctl_stick_response", "custom");
                respVal.setText(RESPONSE_NAMES[3]);
                respNote.setText(RESPONSE_NOTES[3]);
                host.set("ctl_stick_curve", cs);
            }
            @Override public void onStartTrackingTouch(SeekBar s) { }
            @Override public void onStopTrackingTouch(SeekBar s) { }
        });
        list.addView(wrapSlider(curveLabel, curveBar));

        View resetBtn = button("Reset This Profile", v -> {
            host.set("ctl_reset", "1");
            showControls();
        });
        list.addView(resetBtn);

        TextView glyphLegend = text(ButtonGlyphs.legendLine(glyphStyle), 11, MUTED, false);
        glyphLegend.setPadding(dp(12), dp(10), dp(12), dp(8));
        list.addView(glyphLegend);

        panel.addView(button("Back", v -> showMain()));
        first.requestFocus();
    }

    private View dynamicChoiceRow(LinearLayout list, String name, final String key,
                                  final String[] keys, final String[] names, final String[] notes) {
        int cur = indexOf(keys, values.get(key));
        final TextView value = valueText(names[cur]);
        final TextView note = text(notes[cur], 12, MUTED, false);
        View row = rowWithNoteView(name, note, value);
        row.setOnClickListener(v -> {
            int next = (indexOf(keys, values.get(key)) + 1) % keys.length;
            values.put(key, keys[next]);
            value.setText(names[next]);
            note.setText(notes[next]);
            host.set(key, keys[next]);
        });
        list.addView(row);
        return row;
    }

    private View rowWithNoteView(String name, TextView noteView, TextView value) {
        LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(12), dp(10), dp(12), dp(10));
        row.setFocusable(true);
        row.setClickable(true);
        row.setBackground(rowBackground());
        LinearLayout words = new LinearLayout(activity);
        words.setOrientation(LinearLayout.VERTICAL);
        words.addView(text(name, 16, TEXT, false));
        if (noteView != null) words.addView(noteView);
        row.addView(words, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        row.addView(value);
        return row;
    }

    private LinearLayout wrapSlider(TextView label, SeekBar bar) {
        LinearLayout box = new LinearLayout(activity);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(12), dp(8), dp(12), dp(8));
        box.addView(label);
        box.addView(bar);
        return box;
    }

    private static String formatDeadzone(int dz) {
        int pct = Math.round(dz * 100f / 32767f);
        return "Deadzone  " + dz + " (" + pct + "%)";
    }

    private static String formatCurve(float c) {
        return String.format(java.util.Locale.US, "Stick Curve  %.2f", c);
    }

    private static int parseInt(String s, int fallback) {
        try { return s == null ? fallback : Integer.parseInt(s); } catch (NumberFormatException e) { return fallback; }
    }

    private static int clampInt(int v, int lo, int hi) {
        return v < lo ? lo : v > hi ? hi : v;
    }

    private static float clampFloat(float v, float lo, float hi) {
        return v < lo ? lo : v > hi ? hi : v;
    }

    /* Asked first, in a box over the middle of the screen: a quit loses
     * whatever the game has not saved, and Quit game sits one press below
     * Settings. No has the focus, so a stray A press is harmless; B, Back or
     * a tap outside the box is No as well. */
    private void showQuit() {
        if (modal != null) return;
        FrameLayout shade = new FrameLayout(activity);
        shade.setBackgroundColor(0x99000000);
        shade.setClickable(true);
        shade.setOnClickListener(v -> closeModal());
        shade.setFocusable(false);

        LinearLayout card = new LinearLayout(activity);
        card.setOrientation(LinearLayout.VERTICAL);
        card.setClickable(true);                     // taps on the box stay there
        card.setFocusable(false);
        int pad = dp(24);
        card.setPadding(pad, pad, pad, dp(16));
        GradientDrawable bg = new GradientDrawable();
        bg.setColor(PANEL);
        bg.setCornerRadius(dp(16));
        card.setBackground(bg);

        TextView ask = text("Are you sure?", 22, TEXT, true);
        ask.setGravity(Gravity.CENTER_HORIZONTAL);
        card.addView(ask);
        TextView why = text("Quitting loses anything you haven't saved in the game.", 15, MUTED, false);
        why.setGravity(Gravity.CENTER_HORIZONTAL);
        why.setPadding(0, dp(8), 0, dp(20));
        card.addView(why);

        LinearLayout buttons = new LinearLayout(activity);
        buttons.setOrientation(LinearLayout.HORIZONTAL);
        View no = button("No", v -> closeModal());
        View yes = button("Yes", v -> host.quit());
        ((TextView)no).setGravity(Gravity.CENTER);
        ((TextView)yes).setGravity(Gravity.CENTER);
        no.setBackground(boxBackground());
        yes.setBackground(boxBackground());
        LinearLayout.LayoutParams half = new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f);
        half.setMargins(dp(6), 0, dp(6), 0);
        buttons.addView(no, half);
        buttons.addView(yes, new LinearLayout.LayoutParams(half));
        card.addView(buttons);

        int width = Math.min(dp(440), (int)(activity.getResources().getDisplayMetrics().widthPixels * 0.8f));
        shade.addView(card, new FrameLayout.LayoutParams(width, ViewGroup.LayoutParams.WRAP_CONTENT, Gravity.CENTER));
        root.addView(shade, new FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT));
        // The menu behind cannot take the focus while the question is up.
        panel.setDescendantFocusability(ViewGroup.FOCUS_BLOCK_DESCENDANTS);
        modal = shade;
        no.requestFocus();
    }

    private void closeModal() {
        if (modal == null) return;
        root.removeView(modal);
        modal = null;
        panel.setDescendantFocusability(ViewGroup.FOCUS_AFTER_DESCENDANTS);
        if (quitButton != null) quitButton.requestFocus();
    }

    private void showSettings() {
        inSubPage = true;
        values = parse(host.settings());
        panel.removeAllViews();
        panel.addView(title("Settings"));
        ScrollView scroll = new ScrollView(activity);
        LinearLayout list = new LinearLayout(activity);
        list.setOrientation(LinearLayout.VERTICAL);
        scroll.addView(list);
        panel.addView(scroll, new LinearLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f));

        list.addView(section("Display"));
        View first = toggleRow(list, "Frame rate counter", null, "fps_overlay");
        choiceRow(list, "Frame rate limit", null, "frame_cap", CAPS, CAP_NAMES);
        // Read when the game starts, so a change shows from the next start.
        toggleRow(list, "Widescreen (requires restart)", null, "widescreen");
        toggleRow(list, "HUD edge pinning", "Pins 4:3 HUD elements to 16:9 screen edges", "hud_edge_pin");
        choiceRow(list, "Resolution (requires restart)", null,
                  "resolution_scale", new String[] { "display", "1", "2", "3", "4" },
                  new String[] { "Display (1080p)", "Native (1x)", "2x", "3x", "4x" });
        choiceRow(list, "Texture sharpness (requires restart)",
                  "Off leaves the game's own filtering; 1x\u201316x forces AF",
                  "anisotropy", ANISO, ANISO_NAMES);

        list.addView(section("Touch controls"));
        choiceRow(list, "Show", "Automatic: shown with no controller connected",
                  "touch_controls", TOUCH, TOUCH_NAMES);
        sliderRow(list, "Opacity", "touch_opacity", 10, 100);
        sliderRow(list, "Size", "touch_scale", 50, 200);

        list.addView(section("System Link (requires restart)"));
        choiceRow(list, "Mode", "Host/Join UDP relay or XLink Kai UDP bridge",
                  "syslink", SYSLINK, SYSLINK_NAMES);
        String curHost = values.get("syslink_host");
        TextView hostVal = valueText(curHost == null || curHost.isEmpty() ? "Not set" : curHost);
        View hostRow = row("Host / Bridge IP", "Target peer IP or host:port (Join / UDP Bridge)", hostVal);
        hostRow.setOnClickListener(v -> promptText(
            "System Link Host / Bridge IP",
            "Enter IP or host:port (e.g. 192.168.1.20 or 192.168.1.20:9002)",
            values.get("syslink_host"),
            false,
            newVal -> {
                String clean = newVal.trim();
                values.put("syslink_host", clean);
                hostVal.setText(clean.isEmpty() ? "Not set" : clean);
                host.set("syslink_host", clean);
            }));
        list.addView(hostRow);

        String curPort = values.get("syslink_port");
        if (curPort == null || curPort.isEmpty()) curPort = "27610";
        TextView portVal = valueText(curPort);
        View portRow = row("UDP Port", "Default 27610 (Host listen & Join target)", portVal);
        portRow.setOnClickListener(v -> promptText(
            "System Link UDP Port",
            "Port number (1-65535, default 27610)",
            values.get("syslink_port"),
            true,
            newVal -> {
                int p = clampInt(parseInt(newVal.trim(), 27610), 1, 65535);
                String ps = String.valueOf(p);
                values.put("syslink_port", ps);
                portVal.setText(ps);
                host.set("syslink_port", ps);
            }));
        list.addView(portRow);

        toggleRow(list, "XLink-Safe Mode", "Retail Xbox/xemu lobby safety (disables non-retail mods)",
                  "xlink_safe");

        panel.addView(button("Back", v -> showMain()));
        first.requestFocus();
    }

    private interface TextCallback { void onText(String value); }

    private void promptText(String title, String hint, String current, boolean numeric, TextCallback cb) {
        final EditText input = new EditText(activity);
        input.setSingleLine(true);
        input.setHint(hint);
        input.setInputType(numeric ? InputType.TYPE_CLASS_NUMBER
                                   : InputType.TYPE_CLASS_TEXT | InputType.TYPE_TEXT_VARIATION_URI);
        if (current != null && !current.isEmpty()) {
            input.setText(current);
            input.setSelection(current.length());
        }
        new AlertDialog.Builder(activity)
            .setTitle(title)
            .setView(input)
            .setPositiveButton("Save", (d, w) -> cb.onText(input.getText() != null ? input.getText().toString() : ""))
            .setNegativeButton("Cancel", null)
            .show();
    }

    // ---- rows ----

    private View toggleRow(LinearLayout list, String name, String note, final String key) {
        final TextView value = valueText(on(key) ? "On" : "Off");
        View row = row(name, note, value);
        row.setOnClickListener(v -> {
            boolean now = !on(key);
            values.put(key, now ? "1" : "0");
            value.setText(now ? "On" : "Off");
            host.set(key, now ? "1" : "0");
        });
        list.addView(row);
        return row;
    }

    private View choiceRow(LinearLayout list, String name, String note, final String key,
                           final String[] keys, final String[] names) {
        final TextView value = valueText(names[indexOf(keys, values.get(key))]);
        View row = row(name, note, value);
        row.setOnClickListener(v -> {
            int next = (indexOf(keys, values.get(key)) + 1) % keys.length;
            values.put(key, keys[next]);
            value.setText(names[next]);
            host.set(key, keys[next]);
        });
        list.addView(row);
        return row;
    }

    private void sliderRow(LinearLayout list, String name, final String key, final int min, final int max) {
        LinearLayout box = new LinearLayout(activity);
        box.setOrientation(LinearLayout.VERTICAL);
        box.setPadding(dp(12), dp(8), dp(12), dp(8));
        final TextView label = text(name, 16, TEXT, false);
        box.addView(label);
        final SeekBar bar = new SeekBar(activity);
        bar.setMax(max - min);
        int now = Math.round(parseFloat(values.get(key), 1f) * 100f);
        bar.setProgress(Math.max(0, Math.min(max - min, now - min)));
        label.setText(name + "  " + now + "%");
        bar.setOnSeekBarChangeListener(new SeekBar.OnSeekBarChangeListener() {
            @Override public void onProgressChanged(SeekBar s, int p, boolean fromUser) {
                int pct = p + min;
                label.setText(name + "  " + pct + "%");
                String v = String.valueOf(pct / 100f);
                values.put(key, v);
                host.set(key, v);
            }
            @Override public void onStartTrackingTouch(SeekBar s) { }
            @Override public void onStopTrackingTouch(SeekBar s) { }
        });
        box.addView(bar);
        list.addView(box);
    }

    private View row(String name, String note, TextView value) {
        LinearLayout row = new LinearLayout(activity);
        row.setOrientation(LinearLayout.HORIZONTAL);
        row.setGravity(Gravity.CENTER_VERTICAL);
        row.setPadding(dp(12), dp(10), dp(12), dp(10));
        row.setFocusable(true);
        row.setClickable(true);
        row.setBackground(rowBackground());
        LinearLayout words = new LinearLayout(activity);
        words.setOrientation(LinearLayout.VERTICAL);
        words.addView(text(name, 16, TEXT, false));
        if (note != null) words.addView(text(note, 12, MUTED, false));
        row.addView(words, new LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f));
        row.addView(value);
        return row;
    }

    private View button(String name, View.OnClickListener click) {
        TextView b = text(name, 18, TEXT, true);
        b.setPadding(dp(14), dp(14), dp(14), dp(14));
        b.setFocusable(true);
        b.setClickable(true);
        b.setBackground(rowBackground());
        b.setOnClickListener(click);
        return b;
    }

    private TextView title(String s) {
        TextView t = text(s, 26, TEXT, true);
        t.setPadding(dp(12), 0, dp(12), dp(14));
        return t;
    }

    private TextView section(String s) {
        TextView t = text(s.toUpperCase(), 12, MUTED, true);
        t.setLetterSpacing(0.08f);
        t.setPadding(dp(12), dp(16), dp(12), dp(4));
        return t;
    }

    private TextView valueText(String s) {
        return text(s, 15, ACCENT, true);
    }

    private TextView text(String s, int sp, int color, boolean bold) {
        TextView t = new TextView(activity);
        t.setText(s);
        t.setTextSize(TypedValue.COMPLEX_UNIT_SP, sp);
        t.setTextColor(color);
        if (bold) t.setTypeface(Typeface.DEFAULT_BOLD);
        return t;
    }

    /* A button that looks like one: a launcher panel, lit with the focus. */
    private StateListDrawable boxBackground() {
        return Theme.panel(activity);
    }

    /* A row: nothing at rest, a lit launcher panel with the focus. */
    private StateListDrawable rowBackground() {
        StateListDrawable d = new StateListDrawable();
        d.addState(new int[] { android.R.attr.state_focused }, Theme.slab(activity, true));
        d.addState(new int[] { android.R.attr.state_pressed }, Theme.slab(activity, true));
        d.addState(new int[] { }, new GradientDrawable());
        return d;
    }

    // ---- values ----

    private boolean on(String key) { return "1".equals(values.get(key)); }

    private static int indexOf(String[] keys, String v) {
        for (int i = 0; i < keys.length; i++)
            if (keys[i].equals(v)) return i;
        return 0;
    }

    private static float parseFloat(String s, float fallback) {
        try { return s == null ? fallback : Float.parseFloat(s); } catch (NumberFormatException e) { return fallback; }
    }

    private static Map<String, String> parse(String s) {
        Map<String, String> m = new HashMap<>();
        if (s == null) return m;
        for (String kv : s.split(";")) {
            int eq = kv.indexOf('=');
            if (eq > 0) m.put(kv.substring(0, eq), kv.substring(eq + 1));
        }
        return m;
    }

    private int dp(int v) {
        return Math.round(v * activity.getResources().getDisplayMetrics().density);
    }
}
