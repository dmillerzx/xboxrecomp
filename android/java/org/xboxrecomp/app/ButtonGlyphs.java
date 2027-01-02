package org.xboxrecomp.app;

import android.content.Context;
import android.content.SharedPreferences;

/*
 * Opt-in controller button-prompt glyph formatting for Android launcher,
 * GameMenu, Controls, and Help overlays.
 *
 * Styles:
 *   - "xbox" (default): Xbox A/B/X/Y, LB/RB, LT/RT, Back/Start
 *   - "rp5"           : RP5 Classic (Nintendo ABXY silkscreen: B=South, A=East, Y=West, X=North; L1/R1/L2/R2)
 *   - "ps"            : PlayStation (\u00D7/\u25CB/\u25A1/\u25B3, L1/R1/L2/R2, Select/Start)
 *
 * Note: Applies cleanly to all Android UI / Controls / Help overlays.
 * In-game XBE texture atlases (packed inside retail TS2/TSFP .pak archives)
 * remain untouched Xbox textures.
 */
final class ButtonGlyphs {
    static final String PREF_KEY = "button_glyphs";
    static final String STYLE_XBOX = "xbox";
    static final String STYLE_RP5 = "rp5";
    static final String STYLE_PS = "ps";

    static final String[] STYLES = { STYLE_XBOX, STYLE_RP5, STYLE_PS };
    static final String[] STYLE_NAMES = { "Xbox", "RP5 Classic", "PlayStation" };
    static final String[] STYLE_NOTES = {
        "Xbox labels: A/B/X/Y \u00B7 LB/RB \u00B7 LT/RT (UI & overlays)",
        "RP5 silkscreen: B/A/Y/X \u00B7 L1/R1 \u00B7 L2/R2 (UI & overlays)",
        "PlayStation: \u00D7/\u25CB/\u25A1/\u25B3 \u00B7 L1/R1 \u00B7 L2/R2 (UI & overlays)"
    };

    private ButtonGlyphs() {}

    static String normalize(String style) {
        if (STYLE_RP5.equals(style) || STYLE_PS.equals(style))
            return style;
        return STYLE_XBOX;
    }

    static String next(String style) {
        String s = normalize(style);
        if (STYLE_XBOX.equals(s)) return STYLE_RP5;
        if (STYLE_RP5.equals(s)) return STYLE_PS;
        return STYLE_XBOX;
    }

    static String label(String style) {
        String s = normalize(style);
        if (STYLE_RP5.equals(s)) return "RP5 Classic";
        if (STYLE_PS.equals(s)) return "PlayStation";
        return "Xbox";
    }

    static String read(Context ctx) {
        SharedPreferences prefs = ctx.getSharedPreferences(SetupActivity.PREFS, Context.MODE_PRIVATE);
        return normalize(prefs.getString(PREF_KEY, STYLE_XBOX));
    }

    static void write(Context ctx, String style) {
        ctx.getSharedPreferences(SetupActivity.PREFS, Context.MODE_PRIVATE)
            .edit()
            .putString(PREF_KEY, normalize(style))
            .apply();
    }

    static String confirm(String style) {
        String s = normalize(style);
        if (STYLE_RP5.equals(s)) return "B";
        if (STYLE_PS.equals(s)) return "\u00D7";
        return "A";
    }

    static String cancel(String style) {
        String s = normalize(style);
        if (STYLE_RP5.equals(s)) return "A";
        if (STYLE_PS.equals(s)) return "\u25CB";
        return "B";
    }

    static String west(String style) {
        String s = normalize(style);
        if (STYLE_RP5.equals(s)) return "Y";
        if (STYLE_PS.equals(s)) return "\u25A1";
        return "X";
    }

    static String north(String style) {
        String s = normalize(style);
        if (STYLE_RP5.equals(s)) return "X";
        if (STYLE_PS.equals(s)) return "\u25B3";
        return "Y";
    }

    static String lb(String style) { return STYLE_XBOX.equals(normalize(style)) ? "LB" : "L1"; }
    static String rb(String style) { return STYLE_XBOX.equals(normalize(style)) ? "RB" : "R1"; }
    static String lt(String style) { return STYLE_XBOX.equals(normalize(style)) ? "LT" : "L2"; }
    static String rt(String style) { return STYLE_XBOX.equals(normalize(style)) ? "RT" : "R2"; }
    static String back(String style) { return STYLE_XBOX.equals(normalize(style)) ? "Back" : "Select"; }

    static String launcherControlsHint(String style) {
        String s = normalize(style);
        return "Controls: Press " + back(s) + "+Start (or L3+R3 / Back) in-game \u2192 Controls \u00B7 Confirm: "
            + confirm(s) + " \u00B7 Back: " + cancel(s);
    }

    static String menuHint(String style) {
        String s = normalize(style);
        return "Menu hotkey: " + back(s) + "+Start \u00B7 L3+R3 \u00B7 Back   |   "
            + confirm(s) + " Select \u00B7 " + cancel(s) + " Resume";
    }

    static String[] presetNotes(String style) {
        String s = normalize(style);
        String lt = lt(s), rt = rt(s), lb = lb(s), rb = rb(s);
        String crouch = cancel(s), reload = west(s);
        return new String[] {
            "Native Xbox: " + rt + " Fire, " + lt + " Aim, " + crouch + " Crouch, L3 Crouch, R3 Aim",
            lt + " Aim \u00B7 " + rt + " Fire \u00B7 " + reload + " Reload \u00B7 " + crouch + " Crouch (" + rb + "/" + lb + " intact)",
            "R3 Zoom (" + lt + "\u2194R3) \u00B7 " + rt + " Fire \u00B7 " + reload + " Reload \u00B7 L3 Crouch",
            "L3\u2194R3 (crouch on R3, aim/zoom on L3)",
            rt + "\u2194" + rb + " \u00B7 " + lt + "\u2194" + lb + " (R1/L1 fire & aim)"
        };
    }

    static String flipBumpersNote(String style) {
        String s = normalize(style);
        return "Swaps " + lb(s) + "\u2194" + lt(s) + " and " + rb(s) + "\u2194" + rt(s) + " on any preset";
    }

    static String bumpersAsTriggersNote(String style) {
        String s = normalize(style);
        return lb(s) + "/" + rb(s) + " also pull " + lt(s) + "/" + rt(s) + " (clears Black/White)";
    }

    static String[] gyroNames(String style) {
        String s = normalize(style);
        return new String[] { "Off", "ADS Only (" + lt(s) + ")", "Always On" };
    }

    static String[] gyroNotes(String style) {
        String s = normalize(style);
        return new String[] {
            "Disabled (default, zero sensor overhead)",
            "Active while holding aim (" + lt(s) + " or Spartan R3)",
            "Always adds handheld/pad gyro to right stick"
        };
    }

    static String legendLine(String style) {
        String s = normalize(style);
        return "Glyphs (" + label(s) + "): "
            + confirm(s) + "=A  " + cancel(s) + "=B  " + west(s) + "=X  " + north(s) + "=Y  "
            + lb(s) + "/" + rb(s) + "=LB/RB  " + lt(s) + "/" + rt(s) + "=LT/RT\n"
            + "Applies to Android UI & Controls overlays (in-game XBE textures stay Xbox).";
    }
}
