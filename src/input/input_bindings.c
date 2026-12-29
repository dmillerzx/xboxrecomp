/*
 * input_bindings.c -- read the binding config, and sample the four ports.
 *
 * Structure:
 *   CONTROLS[]   the 24 Xbox inputs, by the names the config file uses
 *   DEFAULTS[]   what each control reads with no config file: one pad source
 *                and, on port 1, one keyboard source
 *   a small JSON reader (no dependency is worth one file's worth of braces)
 *   resolve      binding strings -> Source records, once, at load
 *   sample       Source records -> an XBOX_GAMEPAD, every poll
 *
 * Sources are resolved to key codes and pad indices at load time, so a poll
 * does no string work. A poll reads each distinct key once (KeyCache) and
 * each pad once, because a title polls its pads several times a frame.
 *
 * Pads are read through recomp_pad.h: SDL3 by default, XInput on Windows
 * when the file's "pad_api" or RECOMP_PAD_API says so. The keyboard is
 * read with GetAsyncKeyState on Windows and SDL's keyboard state elsewhere.
 * The mouse is whatever the game window was told (recomp_mouse_*): its
 * buttons are sources like any other, and its motion is mouse look, added
 * to controller 1's right stick after the bindings have had their say.
 */
#include "input_bindings.h"
#include "touch_controls.h"
#include "recomp_pad.h"
#include "recomp_config.h"   /* recomp_config_user_dir */

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  define ctl_stricmp _stricmp
#else
#  include <strings.h>
#  include <sys/stat.h>
#  include <time.h>
#  include <SDL3/SDL.h>      /* the keyboard (sdl_key_down) */
#  define ctl_stricmp strcasecmp
#endif

#define MAX_SOURCES 4
#define PORTS XBOX_MAX_CONTROLLERS

/* XInput's own left-stick default. A stick is bound as two halves, so the
 * deadzone is applied per half rather than radially: a title that wants a
 * circular one applies its own on top, as it did on the console. */
#define DEADZONE_DEFAULT 7849

/* ---- the controls a title can read ------------------------------------- */

enum { K_DIGITAL, K_ANALOG, K_AXIS };

/* XINPUT_GAMEPAD_TRIGGER_THRESHOLD: the value XInput documents as the point
 * a trigger counts as pressed. */
#define TRIGGER_THRESHOLD 30
enum { AXIS_LX, AXIS_LY, AXIS_RX, AXIS_RY };

static const struct {
    const char *name;
    unsigned char kind;
    unsigned short arg;        /* digital: button bit; analog: index; axis: id */
    signed char sign;          /* axis only: which half of the axis */
} CONTROLS[] = {
    { "a",            K_ANALOG,  XBOX_BUTTON_A,            0 },
    { "b",            K_ANALOG,  XBOX_BUTTON_B,            0 },
    { "x",            K_ANALOG,  XBOX_BUTTON_X,            0 },
    { "y",            K_ANALOG,  XBOX_BUTTON_Y,            0 },
    { "black",        K_ANALOG,  XBOX_BUTTON_BLACK,        0 },
    { "white",        K_ANALOG,  XBOX_BUTTON_WHITE,        0 },
    { "start",        K_DIGITAL, XBOX_GAMEPAD_START,       0 },
    { "back",         K_DIGITAL, XBOX_GAMEPAD_BACK,        0 },
    { "ltrigger",     K_ANALOG,  XBOX_BUTTON_LTRIGGER,     0 },
    { "rtrigger",     K_ANALOG,  XBOX_BUTTON_RTRIGGER,     0 },
    { "dpad_up",      K_DIGITAL, XBOX_GAMEPAD_DPAD_UP,     0 },
    { "dpad_down",    K_DIGITAL, XBOX_GAMEPAD_DPAD_DOWN,   0 },
    { "dpad_left",    K_DIGITAL, XBOX_GAMEPAD_DPAD_LEFT,   0 },
    { "dpad_right",   K_DIGITAL, XBOX_GAMEPAD_DPAD_RIGHT,  0 },
    { "lstick_up",    K_AXIS,    AXIS_LY,                  1 },
    { "lstick_down",  K_AXIS,    AXIS_LY,                 -1 },
    { "lstick_left",  K_AXIS,    AXIS_LX,                 -1 },
    { "lstick_right", K_AXIS,    AXIS_LX,                  1 },
    { "lthumb",       K_DIGITAL, XBOX_GAMEPAD_LEFT_THUMB,  0 },
    { "rstick_up",    K_AXIS,    AXIS_RY,                  1 },
    { "rstick_down",  K_AXIS,    AXIS_RY,                 -1 },
    { "rstick_left",  K_AXIS,    AXIS_RX,                 -1 },
    { "rstick_right", K_AXIS,    AXIS_RX,                  1 },
    { "rthumb",       K_DIGITAL, XBOX_GAMEPAD_RIGHT_THUMB, 0 },
};
#define CONTROL_COUNT ((int)(sizeof CONTROLS / sizeof CONTROLS[0]))

/* The built-in mapping, and the one the UI offers as "reset to defaults".
 * The keyboard column is what this runtime has always used: arrows = D-pad,
 * Enter = START, Backspace = BACK, Z = A, X = B, A = X, S = Y, Q = White,
 * W = Black, E/R = triggers. It is applied to port 1 only. Sticks have no
 * keyboard default: every comfortable key is already a button here.
 *
 * tools/input_ui/test_runtime_vocabulary.py reads this table out of this file
 * and fails if the UI's defaults have drifted from it. */
static const struct { const char *control, *pad, *key; } DEFAULTS[] = {
    { "a",            "pad:a",          "key:Z"      },
    { "b",            "pad:b",          "key:X"      },
    { "x",            "pad:x",          "key:A"      },
    { "y",            "pad:y",          "key:S"      },
    { "black",        "pad:rshoulder",  "key:W"      },
    { "white",        "pad:lshoulder",  "key:Q"      },
    { "ltrigger",     "pad:lt",         "key:E"      },
    { "rtrigger",     "pad:rt",         "key:R"      },
    { "start",        "pad:start",      "key:RETURN" },
    { "back",         "pad:back",       "key:BACK"   },
    { "dpad_up",      "pad:dpad_up",    "key:UP"     },
    { "dpad_down",    "pad:dpad_down",  "key:DOWN"   },
    { "dpad_left",    "pad:dpad_left",  "key:LEFT"   },
    { "dpad_right",   "pad:dpad_right", "key:RIGHT"  },
    { "lstick_up",    "pad:ly+",        NULL         },
    { "lstick_down",  "pad:ly-",        NULL         },
    { "lstick_left",  "pad:lx-",        NULL         },
    { "lstick_right", "pad:lx+",        NULL         },
    { "lthumb",       "pad:lthumb",     NULL         },
    { "rstick_up",    "pad:ry+",        NULL         },
    { "rstick_down",  "pad:ry-",        NULL         },
    { "rstick_left",  "pad:rx-",        NULL         },
    { "rstick_right", "pad:rx+",        NULL         },
    { "rthumb",       "pad:rthumb",     NULL         },
};

/* ---- the sources a control can be bound to ----------------------------- */

enum { SRC_NONE, SRC_KEY, SRC_PAD_BUTTON, SRC_PAD_TRIGGER, SRC_PAD_AXIS, SRC_MOUSE };

/* Pad buttons, in the order PAD_BUTTONS names them. */
enum {
    PB_A, PB_B, PB_X, PB_Y, PB_LSHOULDER, PB_RSHOULDER, PB_START, PB_BACK,
    PB_LTHUMB, PB_RTHUMB, PB_DPAD_UP, PB_DPAD_DOWN, PB_DPAD_LEFT, PB_DPAD_RIGHT,
    PB_COUNT
};

static const char *const PAD_BUTTONS[PB_COUNT] = {
    "a", "b", "x", "y", "lshoulder", "rshoulder", "start", "back",
    "lthumb", "rthumb", "dpad_up", "dpad_down", "dpad_left", "dpad_right"
};

/* "mouse:" sources, in RECOMP_MOUSE_* order. x1 and x2 are the side buttons
 * (back and forward). */
static const char *const MOUSE_BUTTONS[RECOMP_MOUSE_BUTTONS] = {
    "left", "right", "middle", "x1", "x2", "wheel_up", "wheel_down"
};

typedef struct {
    unsigned char kind;
    short arg;              /* key: virtual-key code; pad: button/axis index;
                             * mouse: RECOMP_MOUSE_* */
    signed char sign;       /* axis only */
} Source;

typedef struct {
    unsigned char count;
    Source src[MAX_SOURCES];
} Binding;

enum { DEV_NONE, DEV_KEYBOARD, DEV_PAD };

typedef struct {
    int device;
    int pad;                /* recomp_pad slot when device == DEV_PAD */
    int deadzone;
    int has_key;            /* any key: or mouse: source, so the port works
                             * with no pad */
    Binding bind[CONTROL_COUNT];
    char label[40];
} Controller;

static Controller g_ctl[PORTS];
static char g_path[520];
static int g_have_path;
static int g_ready;

/* ---- names -> codes ---------------------------------------------------- */

/* Virtual-key names the config file may use. Single letters and digits are
 * their own code on Windows and are handled without a table entry; "key:#13"
 * passes a raw decimal code through for anything named nowhere. */
static const struct { const char *name; int vk; } KEYS[] = {
    { "UP", 0x26 }, { "DOWN", 0x28 }, { "LEFT", 0x25 }, { "RIGHT", 0x27 },
    { "RETURN", 0x0D }, { "ENTER", 0x0D }, { "BACK", 0x08 },
    { "BACKSPACE", 0x08 }, { "SPACE", 0x20 }, { "TAB", 0x09 },
    { "ESCAPE", 0x1B }, { "SHIFT", 0x10 }, { "LSHIFT", 0xA0 },
    { "RSHIFT", 0xA1 }, { "CTRL", 0x11 }, { "LCTRL", 0xA2 }, { "RCTRL", 0xA3 },
    { "ALT", 0x12 }, { "LALT", 0xA4 }, { "RALT", 0xA5 },
    { "CAPSLOCK", 0x14 }, { "INSERT", 0x2D }, { "DELETE", 0x2E },
    { "HOME", 0x24 }, { "END", 0x23 }, { "PAGEUP", 0x21 }, { "PAGEDOWN", 0x22 },
    { "F1", 0x70 }, { "F2", 0x71 }, { "F3", 0x72 }, { "F4", 0x73 },
    { "F5", 0x74 }, { "F6", 0x75 }, { "F7", 0x76 }, { "F8", 0x77 },
    { "F9", 0x78 }, { "F10", 0x79 }, { "F11", 0x7A }, { "F12", 0x7B },
    { "NUMPAD0", 0x60 }, { "NUMPAD1", 0x61 }, { "NUMPAD2", 0x62 },
    { "NUMPAD3", 0x63 }, { "NUMPAD4", 0x64 }, { "NUMPAD5", 0x65 },
    { "NUMPAD6", 0x66 }, { "NUMPAD7", 0x67 }, { "NUMPAD8", 0x68 },
    { "NUMPAD9", 0x69 }, { "MULTIPLY", 0x6A }, { "ADD", 0x6B },
    { "SUBTRACT", 0x6D }, { "DECIMAL", 0x6E }, { "DIVIDE", 0x6F },
    { "SEMICOLON", 0xBA }, { "EQUALS", 0xBB }, { "COMMA", 0xBC },
    { "MINUS", 0xBD }, { "PERIOD", 0xBE }, { "SLASH", 0xBF },
    { "GRAVE", 0xC0 }, { "LBRACKET", 0xDB }, { "BACKSLASH", 0xDC },
    { "RBRACKET", 0xDD }, { "QUOTE", 0xDE },
};

static int control_index(const char *name)
{
    int i;
    for (i = 0; i < CONTROL_COUNT; i++)
        if (strcmp(CONTROLS[i].name, name) == 0)
            return i;
    return -1;
}

static int key_code(const char *name)
{
    size_t i;

    if (name[0] == '#')
        return (int)strtol(name + 1, NULL, 10);
    if (name[1] == '\0') {
        char c = name[0];
        if (c >= 'a' && c <= 'z') c = (char)(c - 'a' + 'A');
        if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
            return (int)(unsigned char)c;
        return 0;
    }
    for (i = 0; i < sizeof KEYS / sizeof KEYS[0]; i++)
        if (strcmp(KEYS[i].name, name) == 0)
            return KEYS[i].vk;
    return 0;
}

/* "pad:lx-", "key:RETURN", "none" -> a Source. Returns 0 on a name this
 * build does not know, which is reported once rather than per control. */
static int parse_source(const char *text, Source *out)
{
    memset(out, 0, sizeof *out);
    if (!text || !*text || strcmp(text, "none") == 0)
        return 1;                                     /* deliberately unbound */
    if (strncmp(text, "key:", 4) == 0) {
        int vk = key_code(text + 4);
        if (!vk)
            return 0;
        out->kind = SRC_KEY;
        out->arg = (short)vk;
        return 1;
    }
    if (strncmp(text, "mouse:", 6) == 0) {
        int i;
        for (i = 0; i < RECOMP_MOUSE_BUTTONS; i++)
            if (strcmp(MOUSE_BUTTONS[i], text + 6) == 0) {
                out->kind = SRC_MOUSE;
                out->arg = (short)i;
                return 1;
            }
        return 0;
    }
    if (strncmp(text, "pad:", 4) == 0) {
        const char *name = text + 4;
        int i;

        if (strcmp(name, "lt") == 0 || strcmp(name, "rt") == 0) {
            out->kind = SRC_PAD_TRIGGER;
            out->arg = (short)(name[0] == 'r');
            return 1;
        }
        for (i = 0; i < PB_COUNT; i++)
            if (strcmp(PAD_BUTTONS[i], name) == 0) {
                out->kind = SRC_PAD_BUTTON;
                out->arg = (short)i;
                return 1;
            }
        /* half axes: lx+ ly- rx+ ry- */
        if (strlen(name) == 3 && (name[2] == '+' || name[2] == '-') &&
            (name[0] == 'l' || name[0] == 'r') &&
            (name[1] == 'x' || name[1] == 'y')) {
            out->kind = SRC_PAD_AXIS;
            out->arg = (short)((name[0] == 'r' ? 2 : 0) + (name[1] == 'y'));
            out->sign = (signed char)(name[2] == '+' ? 1 : -1);
            return 1;
        }
    }
    return 0;
}

static void bind_add(Binding *b, const char *text, int *bad)
{
    Source s;

    if (b->count >= MAX_SOURCES)
        return;
    if (!parse_source(text, &s)) {
        (*bad)++;
        return;
    }
    if (s.kind == SRC_NONE)
        return;
    b->src[b->count++] = s;
}

/* ---- defaults ---------------------------------------------------------- */

static void defaults_for(Controller *c, int port)
{
    int i, bad = 0;

    memset(c, 0, sizeof *c);
    c->device = DEV_PAD;
    c->pad = port;
    c->deadzone = DEADZONE_DEFAULT;
    for (i = 0; i < (int)(sizeof DEFAULTS / sizeof DEFAULTS[0]); i++) {
        int k = control_index(DEFAULTS[i].control);
        const char *pad = DEFAULTS[i].pad;
        if (k < 0)
            continue;
        /* A title can give the bumpers to the triggers: LB pulls the left
         * trigger and RB the right, as LT and RT still do, and Black and
         * White keep only their keys (recomp_title_bumpers_as_triggers). */
        if (recomp_title_bumpers_as_triggers()) {
            if (strcmp(DEFAULTS[i].control, "black") == 0 ||
                strcmp(DEFAULTS[i].control, "white") == 0)
                pad = NULL;
            else if (strcmp(DEFAULTS[i].control, "ltrigger") == 0)
                bind_add(&c->bind[k], "pad:lshoulder", &bad);
            else if (strcmp(DEFAULTS[i].control, "rtrigger") == 0)
                bind_add(&c->bind[k], "pad:rshoulder", &bad);
        }
        if (pad)
            bind_add(&c->bind[k], pad, &bad);
        if (port == 0 && DEFAULTS[i].key)
            bind_add(&c->bind[k], DEFAULTS[i].key, &bad);
    }
    c->has_key = (port == 0);
}

/* ---- a small JSON reader ----------------------------------------------- */

static const char *ws(const char *p)
{
    while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n')
        p++;
    return p;
}

/* p is at the opening quote. Copies at most n-1 characters; the escapes a
 * config file can contain are handled and \u is left as written. */
static const char *jstring(const char *p, char *out, size_t n)
{
    size_t i = 0;

    if (*p != '"')
        return NULL;
    p++;
    while (*p && *p != '"') {
        char c = *p++;
        if (c == '\\' && *p) {
            char e = *p++;
            switch (e) {
            case 'n': c = '\n'; break;
            case 't': c = '\t'; break;
            case 'r': c = '\r'; break;
            default:  c = e;    break;
            }
        }
        if (i + 1 < n)
            out[i++] = c;
    }
    if (*p != '"')
        return NULL;
    out[i] = '\0';
    return p + 1;
}

static const char *jskip(const char *p)
{
    p = ws(p);
    if (*p == '"') {
        char discard[8];
        const char *q = p;
        /* jstring with a tiny buffer still walks the whole string. */
        return jstring(q, discard, sizeof discard);
    }
    if (*p == '{' || *p == '[') {
        char open = *p, close = (char)(open == '{' ? '}' : ']');
        int depth = 0;
        while (*p) {
            if (*p == '"') {
                char discard[8];
                const char *q = jstring(p, discard, sizeof discard);
                if (!q)
                    return NULL;
                p = q;
                continue;
            }
            if (*p == open)
                depth++;
            else if (*p == close && --depth == 0)
                return p + 1;
            p++;
        }
        return NULL;
    }
    while (*p && *p != ',' && *p != '}' && *p != ']')
        p++;
    return p;
}

/* { "a": "pad:a", "b": ["pad:b", "key:X"] } */
static const char *parse_bindings(const char *p, Controller *c, int *bad)
{
    char key[48], value[64];

    p = ws(p);
    if (*p != '{')
        return NULL;
    p = ws(p + 1);
    if (*p == '}')
        return p + 1;
    for (;;) {
        int k;

        p = jstring(p, key, sizeof key);
        if (!p)
            return NULL;
        p = ws(p);
        if (*p != ':')
            return NULL;
        p = ws(p + 1);
        k = control_index(key);
        if (k >= 0)
            c->bind[k].count = 0;      /* a named control replaces its default */
        if (*p == '[') {
            p = ws(p + 1);
            while (*p && *p != ']') {
                p = jstring(p, value, sizeof value);
                if (!p)
                    return NULL;
                if (k >= 0)
                    bind_add(&c->bind[k], value, bad);
                p = ws(p);
                if (*p == ',')
                    p = ws(p + 1);
            }
            if (*p != ']')
                return NULL;
            p++;
        } else if (*p == '"') {
            p = jstring(p, value, sizeof value);
            if (!p)
                return NULL;
            if (k >= 0)
                bind_add(&c->bind[k], value, bad);
        } else {
            p = jskip(p);                        /* null, or something odd */
            if (!p)
                return NULL;
        }
        if (k < 0)
            (*bad)++;
        p = ws(p);
        if (*p == ',') {
            p = ws(p + 1);
            continue;
        }
        if (*p != '}')
            return NULL;
        return p + 1;
    }
}

static void set_device(Controller *c, const char *name)
{
    if (strcmp(name, "keyboard") == 0) {
        c->device = DEV_KEYBOARD;
        c->pad = -1;
    } else if (strcmp(name, "none") == 0 || !*name) {
        c->device = DEV_NONE;
        c->pad = -1;
    } else if (strncmp(name, "gamepad:", 8) == 0 || strncmp(name, "xinput:", 7) == 0) {
        /* "gamepad:N" is the N-th pad through whichever API reads pads;
         * "xinput:N" is the name files written before SDL3 used, and means
         * the same slot. */
        int n = (int)strtol(strchr(name, ':') + 1, NULL, 10);
        c->device = DEV_PAD;
        c->pad = (n >= 0 && n < PORTS) ? n : 0;
    }
}

/* One element of "controllers". Starts from the defaults for whichever port
 * it names, so a file that lists two bindings is a two-binding change. */
static const char *parse_controller(const char *p, int index, int *bad)
{
    Controller tmp;
    char key[48], value[64];
    int port = index, seen_port = 0, i;

    defaults_for(&tmp, index < PORTS ? index : 0);
    p = ws(p);
    if (*p != '{')
        return NULL;
    p = ws(p + 1);
    while (*p && *p != '}') {
        p = jstring(p, key, sizeof key);
        if (!p)
            return NULL;
        p = ws(p);
        if (*p != ':')
            return NULL;
        p = ws(p + 1);
        if (strcmp(key, "port") == 0) {
            port = (int)strtol(p, NULL, 10) - 1;       /* the file is 1-based */
            seen_port = 1;
            p = jskip(p);
        } else if (strcmp(key, "device") == 0) {
            p = jstring(p, value, sizeof value);
            if (!p)
                return NULL;
            set_device(&tmp, value);
        } else if (strcmp(key, "deadzone") == 0) {
            tmp.deadzone = (int)strtol(p, NULL, 10);
            p = jskip(p);
        } else if (strcmp(key, "bindings") == 0) {
            p = parse_bindings(p, &tmp, bad);
            if (!p)
                return NULL;
        } else {
            p = jskip(p);
            if (!p)
                return NULL;
        }
        p = ws(p);
        if (*p == ',')
            p = ws(p + 1);
    }
    if (*p != '}')
        return NULL;
    if (port < 0 || port >= PORTS)
        return p + 1;                             /* a port nothing can read */
    /* "port" may come after "bindings", so the defaults this started from
     * could be the wrong port's. Only the pad index differs, and only when
     * the file did not say. */
    if (seen_port && tmp.device == DEV_PAD && tmp.pad == index && index != port)
        tmp.pad = port;
    tmp.has_key = 0;
    for (i = 0; i < CONTROL_COUNT; i++) {
        int s;
        for (s = 0; s < tmp.bind[i].count; s++)
            if (tmp.bind[i].src[s].kind == SRC_KEY ||
                tmp.bind[i].src[s].kind == SRC_MOUSE)
                tmp.has_key = 1;
    }
    g_ctl[port] = tmp;
    return p + 1;
}

static int parse_config(const char *text)
{
    const char *p = ws(text);
    char key[48];
    int bad = 0, index = 0;

    if (*p != '{')
        return 0;
    p = ws(p + 1);
    while (*p && *p != '}') {
        p = jstring(p, key, sizeof key);
        if (!p)
            return 0;
        p = ws(p);
        if (*p != ':')
            return 0;
        p = ws(p + 1);
        if (strcmp(key, "pad_api") == 0 && *p == '"') {
            char api[16];
            p = jstring(p, api, sizeof api);
            if (!p)
                return 0;
            recomp_pad_set_api(strcmp(api, "xinput") == 0 ? RECOMP_PAD_API_XINPUT
                                                          : RECOMP_PAD_API_SDL);
        } else if (strcmp(key, "controllers") == 0 && *p == '[') {
            p = ws(p + 1);
            while (*p && *p != ']') {
                p = parse_controller(p, index++, &bad);
                if (!p)
                    return 0;
                p = ws(p);
                if (*p == ',')
                    p = ws(p + 1);
            }
            if (*p != ']')
                return 0;
            p++;
        } else {
            p = jskip(p);
            if (!p)
                return 0;
        }
        p = ws(p);
        if (*p == ',')
            p = ws(p + 1);
    }
    if (bad)
        fprintf(stderr, "[INPUT] %d binding(s) in the config file name a "
                        "control or a source this build does not know; "
                        "they are ignored\n", bad);
    return 1;
}

/* ---- where the config lives -------------------------------------------- */

static int readable(const char *path)
{
    FILE *f = fopen(path, "rb");
    if (!f)
        return 0;
    fclose(f);
    return 1;
}

/* RECOMP_INPUT_CONFIG, then the per-user file the UI writes, then one beside
 * the executable (the working directory a title's run.bat starts in), so a
 * title can ship a config of its own. */
static int find_config(char *out, size_t n)
{
    const char *env = getenv("RECOMP_INPUT_CONFIG");
    char dir[600];
#if defined(_WIN32)
    const char *tail = "\\input_bindings.json";
#else
    const char *tail = "/input_bindings.json";
#endif
    /* The per-user settings directory (recomp_config.h): %APPDATA%\xboxrecomp,
     * ~/Library/Application Support/xboxrecomp, ~/.config/xboxrecomp. */
    const char *home = recomp_config_user_dir(dir, sizeof dir) ? dir : NULL;

    if (env && *env) {
        snprintf(out, n, "%s", env);
        if (readable(out))
            return 1;
        fprintf(stderr, "[INPUT] RECOMP_INPUT_CONFIG=%s cannot be read; "
                        "using the built-in bindings\n", env);
        return 0;
    }
    if (home && *home) {
        snprintf(out, n, "%s%s", home, tail);
        if (readable(out))
            return 1;
    }
    snprintf(out, n, "input_bindings.json");
    return readable(out);
}

static char *read_file(const char *path)
{
    FILE *f = fopen(path, "rb");
    long size;
    char *buf;

    if (!f)
        return NULL;
    fseek(f, 0, SEEK_END);
    size = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (size < 0 || size > (1 << 20)) {
        fclose(f);
        return NULL;
    }
    buf = (char *)malloc((size_t)size + 1);
    if (buf) {
        size_t got = fread(buf, 1, (size_t)size, f);
        buf[got] = '\0';
    }
    fclose(f);
    return buf;
}

static void describe(Controller *c, char *out, size_t n)
{
    if (c->device == DEV_KEYBOARD)
        snprintf(out, n, "keyboard");
    else if (c->device == DEV_PAD && c->has_key)
        snprintf(out, n, "%s pad %d + keyboard", recomp_pad_api_name(), c->pad + 1);
    else if (c->device == DEV_PAD)
        snprintf(out, n, "%s pad %d", recomp_pad_api_name(), c->pad + 1);
    else
        snprintf(out, n, "nothing");
}

/* Mouse look's settings: the title's, not the bindings file's (recomp_config.h,
 * "mouse_look"), since a camera on the mouse suits one game and not the
 * next. Read once; two threads reading at once read the same values. */
static struct {
    int ready;
    int on;
    int sensitivity;        /* RECOMP_MOUSE_SENSITIVITY_MIN..MAX */
    int raw;                /* 1 = 4ms unsmoothed mouse look, 0 = 12ms 2-tap smooth */
} g_look;

static void look_settings(void)
{
    int v;

    if (g_look.ready)
        return;
    g_look.on = recomp_config_bool("RECOMP_MOUSE_LOOK", "mouse_look", 0);
    v = recomp_config_int("RECOMP_MOUSE_SENSITIVITY", "mouse_sensitivity",
                          RECOMP_MOUSE_SENSITIVITY_DEFAULT);
    g_look.sensitivity = v < RECOMP_MOUSE_SENSITIVITY_MIN ? RECOMP_MOUSE_SENSITIVITY_MIN
                       : v > RECOMP_MOUSE_SENSITIVITY_MAX ? RECOMP_MOUSE_SENSITIVITY_MAX : v;
    g_look.raw = recomp_config_bool("RECOMP_MOUSE_RAW", "mouse_raw", 1);
    g_look.ready = 1;
}

void recomp_bindings_init(void)
{
    char *text;
    int i;

    if (g_ready)
        return;
    g_ready = 1;
    for (i = 0; i < PORTS; i++)
        defaults_for(&g_ctl[i], i);
    if (find_config(g_path, sizeof g_path) && (text = read_file(g_path)) != NULL) {
        if (parse_config(text)) {
            g_have_path = 1;
        } else {
            fprintf(stderr, "[INPUT] %s is not a binding config this build "
                            "can read; using the built-in bindings\n", g_path);
            for (i = 0; i < PORTS; i++)
                defaults_for(&g_ctl[i], i);
        }
        free(text);
    }
    for (i = 0; i < PORTS; i++)
        describe(&g_ctl[i], g_ctl[i].label, sizeof g_ctl[i].label);
    if (recomp_title_bumpers_as_triggers())
        fprintf(stderr, "[INPUT] default pad bindings: LB and RB pull the triggers, as LT and RT do\n");
    fprintf(stderr, "[INPUT] bindings from %s\n",
            g_have_path ? g_path : "the built-in defaults (no config file)");
    for (i = 0; i < PORTS; i++)
        fprintf(stderr, "[INPUT]   controller %d: %s\n", i + 1, g_ctl[i].label);
    look_settings();
    if (g_look.on)
        fprintf(stderr, "[INPUT] mouse look: controller 1's right stick, sensitivity %d%s\n",
                g_look.sensitivity,
                g_ctl[0].device == DEV_NONE ? " -- but controller 1 reads nothing" : "");
    fflush(stderr);
}

const char *recomp_bindings_source_path(void)
{
    recomp_bindings_init();
    return g_have_path ? g_path : NULL;
}

const char *recomp_bindings_device_name(unsigned port)
{
    recomp_bindings_init();
    return port < PORTS ? g_ctl[port].label : "nothing";
}

/* ---- reading the host -------------------------------------------------- */

static unsigned long long now_ms(void)
{
#if defined(_WIN32)
    return GetTickCount64();
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000ull + (unsigned long long)ts.tv_nsec / 1000000ull;
#endif
}

static const unsigned short PAD_BITS[PB_COUNT] = {
    RECOMP_PAD_A, RECOMP_PAD_B, RECOMP_PAD_X, RECOMP_PAD_Y,
    RECOMP_PAD_LEFT_SHOULDER, RECOMP_PAD_RIGHT_SHOULDER,
    RECOMP_PAD_START, RECOMP_PAD_BACK,
    RECOMP_PAD_LEFT_THUMB, RECOMP_PAD_RIGHT_THUMB,
    RECOMP_PAD_DPAD_UP, RECOMP_PAD_DPAD_DOWN,
    RECOMP_PAD_DPAD_LEFT, RECOMP_PAD_DPAD_RIGHT
};

/* One answer per key per sample: 24 controls can name the same key twice and
 * GetAsyncKeyState is a call into the window manager.
 *
 * Per sample is not enough on its own. A title is free to read the pad far
 * more often than it draws, and each read was costing a window-manager
 * transition per distinct key: Tony Hawk's Pro Skater 2X polls about 372,000
 * times a second and spent 47% of its main thread inside
 * NtUserGetAsyncKeyState -- four times what it spent in its own lifted code.
 *
 * So the answers also persist between samples for a short while. A keyboard
 * cannot change faster than a person can move, the console's own pad read is
 * a USB transfer that returns state captured up to a frame earlier, and one
 * millisecond is below anything a player can perceive. It is deliberately
 * not tied to the frame: a title that polls without drawing still has to get
 * fresh input eventually, or a menu that spins waiting for a key would never
 * see one.
 */
#define KEY_CACHE_TTL_MS 1u

typedef struct { unsigned char state[256]; } KeyCache;

static unsigned char g_key_state[256];
static unsigned long long g_key_state_at;

#if !defined(_WIN32)
/* Off Windows the keyboard is SDL's: the state its events leave behind, kept
 * by the host shell's loop on the main thread (src/host). Keys reach it only
 * while the game's window has the focus -- unlike GetAsyncKeyState, which
 * reads the keyboard whatever is in front -- so a background run's window,
 * which never takes the focus, never hears a key. The config's names are
 * Windows virtual-key codes, so they are translated here. */
static SDL_Scancode vk_scancode(int vk, SDL_Scancode *second)
{
    static const struct { unsigned char vk; SDL_Scancode sc; } MAP[] = {
        { 0x26, SDL_SCANCODE_UP }, { 0x28, SDL_SCANCODE_DOWN },
        { 0x25, SDL_SCANCODE_LEFT }, { 0x27, SDL_SCANCODE_RIGHT },
        { 0x0D, SDL_SCANCODE_RETURN }, { 0x08, SDL_SCANCODE_BACKSPACE },
        { 0x20, SDL_SCANCODE_SPACE }, { 0x09, SDL_SCANCODE_TAB },
        { 0x1B, SDL_SCANCODE_ESCAPE }, { 0xA0, SDL_SCANCODE_LSHIFT },
        { 0xA1, SDL_SCANCODE_RSHIFT }, { 0xA2, SDL_SCANCODE_LCTRL },
        { 0xA3, SDL_SCANCODE_RCTRL }, { 0xA4, SDL_SCANCODE_LALT },
        { 0xA5, SDL_SCANCODE_RALT }, { 0x14, SDL_SCANCODE_CAPSLOCK },
        { 0x2D, SDL_SCANCODE_INSERT }, { 0x2E, SDL_SCANCODE_DELETE },
        { 0x24, SDL_SCANCODE_HOME }, { 0x23, SDL_SCANCODE_END },
        { 0x21, SDL_SCANCODE_PAGEUP }, { 0x22, SDL_SCANCODE_PAGEDOWN },
        { 0x60, SDL_SCANCODE_KP_0 }, { 0x61, SDL_SCANCODE_KP_1 },
        { 0x62, SDL_SCANCODE_KP_2 }, { 0x63, SDL_SCANCODE_KP_3 },
        { 0x64, SDL_SCANCODE_KP_4 }, { 0x65, SDL_SCANCODE_KP_5 },
        { 0x66, SDL_SCANCODE_KP_6 }, { 0x67, SDL_SCANCODE_KP_7 },
        { 0x68, SDL_SCANCODE_KP_8 }, { 0x69, SDL_SCANCODE_KP_9 },
        { 0x6A, SDL_SCANCODE_KP_MULTIPLY }, { 0x6B, SDL_SCANCODE_KP_PLUS },
        { 0x6D, SDL_SCANCODE_KP_MINUS }, { 0x6E, SDL_SCANCODE_KP_PERIOD },
        { 0x6F, SDL_SCANCODE_KP_DIVIDE }, { 0xBA, SDL_SCANCODE_SEMICOLON },
        { 0xBB, SDL_SCANCODE_EQUALS }, { 0xBC, SDL_SCANCODE_COMMA },
        { 0xBD, SDL_SCANCODE_MINUS }, { 0xBE, SDL_SCANCODE_PERIOD },
        { 0xBF, SDL_SCANCODE_SLASH }, { 0xC0, SDL_SCANCODE_GRAVE },
        { 0xDB, SDL_SCANCODE_LEFTBRACKET }, { 0xDC, SDL_SCANCODE_BACKSLASH },
        { 0xDD, SDL_SCANCODE_RIGHTBRACKET }, { 0xDE, SDL_SCANCODE_APOSTROPHE },
    };
    size_t i;

    *second = SDL_SCANCODE_UNKNOWN;
    if (vk >= 'A' && vk <= 'Z')
        return (SDL_Scancode)(SDL_SCANCODE_A + (vk - 'A'));
    if (vk >= '1' && vk <= '9')
        return (SDL_Scancode)(SDL_SCANCODE_1 + (vk - '1'));
    if (vk == '0')
        return SDL_SCANCODE_0;
    if (vk >= 0x70 && vk <= 0x7B)                       /* F1..F12 */
        return (SDL_Scancode)(SDL_SCANCODE_F1 + (vk - 0x70));
    /* Either side, as GetAsyncKeyState answers for the generic codes. */
    if (vk == 0x10) { *second = SDL_SCANCODE_RSHIFT; return SDL_SCANCODE_LSHIFT; }
    if (vk == 0x11) { *second = SDL_SCANCODE_RCTRL;  return SDL_SCANCODE_LCTRL; }
    if (vk == 0x12) { *second = SDL_SCANCODE_RALT;   return SDL_SCANCODE_LALT; }
    for (i = 0; i < sizeof MAP / sizeof MAP[0]; i++)
        if (MAP[i].vk == vk)
            return MAP[i].sc;
    return SDL_SCANCODE_UNKNOWN;
}

static int sdl_key_down(int vk)
{
    int count = 0;
    const bool *keys = SDL_GetKeyboardState(&count);
    SDL_Scancode second, first = vk_scancode(vk, &second);

    if (!keys)
        return 0;
    return (first != SDL_SCANCODE_UNKNOWN && (int)first < count && keys[first]) ||
           (second != SDL_SCANCODE_UNKNOWN && (int)second < count && keys[second]);
}
#endif

static int key_down(KeyCache *kc, int vk)
{
    (void)kc;
    if (vk <= 0 || vk > 255)
        return 0;
#if defined(_WIN32)
    if (!g_key_state[vk])
        g_key_state[vk] = (GetAsyncKeyState(vk) & 0x8000) ? 2 : 1;
    return g_key_state[vk] == 2;
#else
    return sdl_key_down(vk);
#endif
}

/* Start of a sample: drop answers older than the window above. */
static void key_cache_tick(void)
{
    unsigned long long now = now_ms();
    if (now - g_key_state_at >= KEY_CACHE_TTL_MS) {
        memset(g_key_state, 0, sizeof g_key_state);
        g_key_state_at = now;
    }
}

/* ---- the mouse --------------------------------------------------------- */

/* The window's thread writes these and guest threads read them. */
#if defined(_WIN32)
#  define MOUSE_ADD(p, v)  InterlockedExchangeAdd((volatile LONG *)(p), (LONG)(v))
#  define MOUSE_TAKE(p)    InterlockedExchange((volatile LONG *)(p), 0)
#  define MOUSE_OR(p, v)   InterlockedOr((volatile LONG *)(p), (LONG)(v))
#  define MOUSE_AND(p, v)  InterlockedAnd((volatile LONG *)(p), (LONG)(v))
#else
#  define MOUSE_ADD(p, v)  __atomic_fetch_add((p), (v), __ATOMIC_SEQ_CST)
#  define MOUSE_TAKE(p)    __atomic_exchange_n((p), 0, __ATOMIC_SEQ_CST)
#  define MOUSE_OR(p, v)   __atomic_fetch_or((p), (v), __ATOMIC_SEQ_CST)
#  define MOUSE_AND(p, v)  __atomic_fetch_and((p), (v), __ATOMIC_SEQ_CST)
#endif

/* Motion is kept in sixteenths of a count: SDL reports fractions. */
#define LOOK_FIXED 16

static volatile long g_mouse_dx, g_mouse_dy;   /* not yet read */
static volatile long g_mouse_held;             /* bit per RECOMP_MOUSE_* */
static volatile unsigned long long g_wheel_until[2]; /* wheel_up / wheel_down pulse */
static unsigned long long now_us(void);

int recomp_mouse_look(void)
{
    recomp_bindings_init();
    look_settings();
    return g_look.on && g_ctl[0].device != DEV_NONE;
}

void recomp_mouse_move(float dx, float dy)
{
    look_settings();
    if (!g_look.on)
        return;
    MOUSE_ADD(&g_mouse_dx, (long)(dx * LOOK_FIXED));
    MOUSE_ADD(&g_mouse_dy, (long)(dy * LOOK_FIXED));
}

void recomp_mouse_button(int button, int down)
{
    if (button < 0 || button >= RECOMP_MOUSE_BUTTONS)
        return;
    if (down)
        MOUSE_OR(&g_mouse_held, 1L << button);
    else
        MOUSE_AND(&g_mouse_held, ~(1L << button));
}

void recomp_mouse_wheel(float dy)
{
    unsigned long long until = now_us() + 40000ull;
    if (dy > 0.0f)
        g_wheel_until[0] = until;
    else if (dy < 0.0f)
        g_wheel_until[1] = until;
}

void recomp_mouse_release(void)
{
    MOUSE_AND(&g_mouse_held, 0);
    g_wheel_until[0] = 0;
    g_wheel_until[1] = 0;
    MOUSE_TAKE(&g_mouse_dx);
    MOUSE_TAKE(&g_mouse_dy);
}

static unsigned long long now_us(void)
{
#if defined(_WIN32)
    static LARGE_INTEGER freq;
    LARGE_INTEGER t;

    if (!freq.QuadPart)
        QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t);
    return (unsigned long long)(t.QuadPart / freq.QuadPart) * 1000000ull +
           (unsigned long long)(t.QuadPart % freq.QuadPart) * 1000000ull /
               (unsigned long long)freq.QuadPart;
#else
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (unsigned long long)ts.tv_sec * 1000000ull + (unsigned long long)ts.tv_nsec / 1000ull;
#endif
}

/* A stick says how fast to turn and a mouse says how far it moved, so the
 * stick is pushed in proportion to the mouse's speed: the counts that
 * arrived since the last look, over the time since. Worked out again at
 * most every LOOK_PERIOD_US, whatever the title's polling rate -- a title
 * that reads its pad a thousand times a frame would otherwise see a few
 * counts, or none, at each read -- and averaged with the period before,
 * because a 125 Hz mouse lands one report in some periods and two in the
 * next. Several guest threads may read the pad at once; the worst a race
 * here does is take one period's counts twice or not at all. */
#define LOOK_PERIOD_US 12000ull
/* Counts a second for a full push at sensitivity 1, so a full push at
 * sensitivity s is this over s (recomp_config.h has the default). */
#define LOOK_FULL_SCALE 100000.0f

static unsigned long long g_look_at;
static float g_look_speed[2];               /* the period before, counts a second */
static float g_look_out[2];                 /* -1..1, x right and y up */

/* Counts a second to -1..1, in proportion from the centre. There is no
 * dead zone of our own and no jump past the title's: a slow movement is a
 * small push, as a hand on a mouse expects. (A 5% starting push, settable,
 * was tried until Oct 2026 and made slow aiming feel wrong.) */
static float look_shape(float speed)
{
    float push = speed * (float)g_look.sensitivity / LOOK_FULL_SCALE;
    float mag = push < 0.0f ? -push : push;

    if (mag < 0.0005f)
        return 0.0f;
    if (mag > 1.0f)
        mag = 1.0f;
    return push < 0.0f ? -mag : mag;
}

static void look_axes(float out[2])
{
    unsigned long long now = now_us(), elapsed = now - g_look_at;
    unsigned long long period = g_look.raw ? 4000ull : LOOK_PERIOD_US;

    if (elapsed >= period) {
        float moved[2], speed;
        int i;

        /* The first look, or the first after the title stopped reading:
         * spread what came in over a quarter of a second rather than over
         * however long it was. */
        if (elapsed > 250000ull)
            elapsed = 250000ull;
        moved[0] = (float)MOUSE_TAKE(&g_mouse_dx) / LOOK_FIXED;
        moved[1] = -(float)MOUSE_TAKE(&g_mouse_dy) / LOOK_FIXED;     /* screen y grows down */
        for (i = 0; i < 2; i++) {
            speed = moved[i] * 1000000.0f / (float)elapsed;
            g_look_out[i] = look_shape(g_look.raw ? speed : (speed + g_look_speed[i]) * 0.5f);
            g_look_speed[i] = speed;
        }
        g_look_at = now;
    }
    out[0] = g_look_out[0];
    out[1] = g_look_out[1];
}

/* A stick axis plus mouse look, kept on the stick. */
static SHORT add_look(SHORT v, float look)
{
    long sum = (long)v + (long)(look * 32767.0f);

    if (sum > 32767)  sum = 32767;
    if (sum < -32767) sum = -32767;
    return (SHORT)sum;
}

static int axis_value(const RecompPadState *g, int axis)
{
    switch (axis) {
    case AXIS_LX: return g->lx;
    case AXIS_LY: return g->ly;
    case AXIS_RX: return g->rx;
    default:      return g->ry;
    }
}

static int radial_deadzone_enabled(void)
{
    static int on = -1;
    if (on < 0) {
        const char *v = getenv("RECOMP_RADIAL_DEADZONE");
        on = !(v && strcmp(v, "0") == 0);
    }
    return on;
}

/* ---- per-title, per-profile live control overrides --------------------- */

#define RP5_DEFAULT_DEADZONE 1600
#define RP5_DEFAULT_CURVE    1.05
#define GYRO_DEFAULT_SENS    100
#define GYRO_MIN_SENS        20
#define GYRO_MAX_SENS        300
#define GYRO_DEADZONE_RAD_S  0.03f
#define GYRO_FULL_RAD_S      1.50f

typedef struct {
    int    preset;              /* 0=classic, 1=duty_calls, 2=spartan, 3=tactical, 4=ps2_classic */
    int    invert_y;            /* 0=default, 1=force_invert, 2=force_normal */
    int    flip_bumpers;        /* 0=off, 1=swap LB<->LT and RB<->RT */
    int    bumpers_as_triggers; /* 0=off, 1=LB/RB also pull LT/RT */
    int    stick_layout;        /* 0=default, 1=southpaw, 2=legacy, 3=tsfp_radical */
    int    stick_response;      /* 0=default, 1=tight, 2=smooth, 3=custom */
    int    deadzone;            /* 500..5000 */
    double stick_curve;         /* 0.80..2.00 */
    int    gyro_mode;           /* 0=off, 1=ads, 2=always */
    int    gyro_sens;           /* 20..300 (percent, 100 = 1.0x) */
} RecompControlProfile;

static RecompControlProfile g_ctl_profiles[RECOMP_CONTROL_PROFILES];
static int                  g_ctl_active_port[PORTS]; /* profile slot [0..3] per player port [0..3] */
static int                  g_ctl_edit_port;          /* player port currently selected in GameMenu */
static int                  g_ctl_ready;
static uint32_t             g_ctl_loaded_tid;

static int clamp_port(int port)
{
    if (port < 0) return 0;
    if (port >= PORTS) return PORTS - 1;
    return port;
}

static int clamp_profile(int idx)
{
    if (idx < 0) return 0;
    if (idx >= RECOMP_CONTROL_PROFILES) return RECOMP_CONTROL_PROFILES - 1;
    return idx;
}

static RecompControlProfile *active_profile_for_port(unsigned port)
{
    int p = (port < PORTS) ? (int)port : 0;
    return &g_ctl_profiles[clamp_profile(g_ctl_active_port[p])];
}

static const char *const CTL_PRESET_NAMES[]   = { "classic", "duty_calls", "spartan", "tactical", "ps2_classic" };
static const char *const CTL_INVERT_NAMES[]   = { "default", "invert", "normal" };
static const char *const CTL_LAYOUT_NAMES[]   = { "default", "southpaw", "legacy", "tsfp_radical" };
static const char *const CTL_RESPONSE_NAMES[] = { "default", "tight", "smooth", "custom" };
static const char *const CTL_GYRO_NAMES[]     = { "off", "ads", "always" };

static int clamp_gyro_sens(int s)
{
    if (s < GYRO_MIN_SENS) return GYRO_MIN_SENS;
    if (s > GYRO_MAX_SENS) return GYRO_MAX_SENS;
    return s;
}

static int parse_gyro_mode(const char *v)
{
    if (!v || !*v) return 0;
    if (strcmp(v, "ads") == 0 || strcmp(v, "1") == 0) return 1;
    if (strcmp(v, "always") == 0 || strcmp(v, "on") == 0 || strcmp(v, "2") == 0) return 2;
    return 0;
}

static void profile_set_defaults(RecompControlProfile *p)
{
    p->preset              = 0;
    p->invert_y            = 0;
    p->flip_bumpers        = 0;
    p->bumpers_as_triggers = 0;
    p->stick_layout        = 0;
    p->stick_response      = 0;
    p->deadzone            = RP5_DEFAULT_DEADZONE;
    p->stick_curve         = RP5_DEFAULT_CURVE;
    p->gyro_mode           = 0;
    p->gyro_sens           = GYRO_DEFAULT_SENS;
}

static int parse_preset_name(const char *v)
{
    if (!v || !*v) return 0;
    if (strcmp(v, "duty_calls") == 0)  return 1;
    if (strcmp(v, "spartan") == 0)     return 2;
    if (strcmp(v, "tactical") == 0)    return 3;
    if (strcmp(v, "ps2_classic") == 0) return 4;
    return 0;
}

static int parse_invert_name(const char *v)
{
    if (!v || !*v) return 0;
    if (strcmp(v, "invert") == 0 || strcmp(v, "1") == 0) return 1;
    if (strcmp(v, "normal") == 0 || strcmp(v, "2") == 0) return 2;
    return 0;
}

static int parse_layout_name(const char *v)
{
    if (!v || !*v) return 0;
    if (strcmp(v, "southpaw") == 0)     return 1;
    if (strcmp(v, "legacy") == 0)       return 2;
    if (strcmp(v, "tsfp_radical") == 0) return 3;
    return 0;
}

static int parse_response_name(const char *v)
{
    if (!v || !*v) return 0;
    if (strcmp(v, "tight") == 0)  return 1;
    if (strcmp(v, "smooth") == 0) return 2;
    if (strcmp(v, "custom") == 0) return 3;
    return 0;
}

static void apply_response_preset_values(RecompControlProfile *p)
{
    if (p->stick_response == 1) {
        p->deadzone = 1000;
        p->stick_curve = 1.00;
    } else if (p->stick_response == 2) {
        p->deadzone = 2800;
        p->stick_curve = 1.50;
    } else if (p->stick_response == 0) {
        p->deadzone = RP5_DEFAULT_DEADZONE;
        p->stick_curve = RP5_DEFAULT_CURVE;
    }
}

static int clamp_deadzone(int dz)
{
    if (dz < 500)  return 500;
    if (dz > 5000) return 5000;
    return dz;
}

static double clamp_curve(double c)
{
    if (c < 0.80) return 0.80;
    if (c > 2.00) return 2.00;
    return c;
}

static int controls_conf_path(char *out, size_t n)
{
    char udir[512];
    uint32_t tid = recomp_config_title_id();

    if (!recomp_config_user_dir(udir, sizeof udir) || !udir[0])
        return 0;
    if (!tid)
        return 0;
#if defined(_WIN32)
    snprintf(out, n, "%s\\titles\\%08X_controls.conf", udir, tid);
#else
    snprintf(out, n, "%s/titles/%08X_controls.conf", udir, tid);
#endif
    return 1;
}

static void controls_ensure_dir(void)
{
    char udir[512], tdir[600];
    if (!recomp_config_user_dir(udir, sizeof udir) || !udir[0])
        return;
#if defined(_WIN32)
    CreateDirectoryA(udir, NULL);
    snprintf(tdir, sizeof tdir, "%s\\titles", udir);
    CreateDirectoryA(tdir, NULL);
#else
    mkdir(udir, 0770);
    snprintf(tdir, sizeof tdir, "%s/titles", udir);
    mkdir(tdir, 0770);
#endif
}

static void save_control_options(void)
{
    char path[768];
    FILE *f;
    int i;

    if (!controls_conf_path(path, sizeof path))
        return;
    controls_ensure_dir();
    f = fopen(path, "w");
    if (!f) {
        fprintf(stderr, "[INPUT] could not save %s\n", path);
        return;
    }
    fprintf(f, "# Per-title control profiles (4 slots, per-player port P1-P4)\n");
    for (i = 0; i < PORTS; i++)
        fprintf(f, "active_profile[%d]=%d\n", i, clamp_profile(g_ctl_active_port[i]));
    for (i = 0; i < RECOMP_CONTROL_PROFILES; i++) {
        const RecompControlProfile *p = &g_ctl_profiles[i];
        fprintf(f, "p%d.preset=%s\n", i, CTL_PRESET_NAMES[p->preset]);
        fprintf(f, "p%d.invert_y=%s\n", i, CTL_INVERT_NAMES[p->invert_y]);
        fprintf(f, "p%d.flip_bumpers=%d\n", i, p->flip_bumpers ? 1 : 0);
        fprintf(f, "p%d.bumpers_as_triggers=%d\n", i, p->bumpers_as_triggers ? 1 : 0);
        fprintf(f, "p%d.stick_layout=%s\n", i, CTL_LAYOUT_NAMES[p->stick_layout]);
        fprintf(f, "p%d.stick_response=%s\n", i, CTL_RESPONSE_NAMES[p->stick_response]);
        fprintf(f, "p%d.deadzone=%d\n", i, p->deadzone);
        fprintf(f, "p%d.stick_curve=%.2f\n", i, p->stick_curve);
        fprintf(f, "p%d.gyro_mode=%s\n", i, CTL_GYRO_NAMES[p->gyro_mode]);
        fprintf(f, "p%d.gyro_sens=%d\n", i, clamp_gyro_sens(p->gyro_sens));
    }
    fclose(f);
}

static int read_controls_conf(const char *path)
{
    FILE *f = fopen(path, "r");
    char line[256];

    if (!f)
        return 0;
    while (fgets(line, sizeof line, f)) {
        char *eq, *k = line, *v;
        size_t len;

        while (*k == ' ' || *k == '\t') k++;
        if (*k == '#' || *k == '\r' || *k == '\n' || !*k)
            continue;
        eq = strchr(k, '=');
        if (!eq)
            continue;
        *eq = '\0';
        v = eq + 1;
        len = strlen(v);
        while (len > 0 && (v[len - 1] == '\r' || v[len - 1] == '\n' || v[len - 1] == ' '))
            v[--len] = '\0';

        if (strcmp(k, "active_profile") == 0) {
            int idx = atoi(v);
            if (idx >= 0 && idx < RECOMP_CONTROL_PROFILES)
                g_ctl_active_port[0] = idx;
        } else if (strncmp(k, "active_profile[", 15) == 0 &&
                   k[15] >= '0' && k[15] < ('0' + PORTS) &&
                   k[16] == ']' && k[17] == '\0') {
            int p = k[15] - '0';
            int idx = atoi(v);
            if (idx >= 0 && idx < RECOMP_CONTROL_PROFILES)
                g_ctl_active_port[p] = idx;
        } else if (k[0] == 'p' && k[1] >= '0' && k[1] < ('0' + RECOMP_CONTROL_PROFILES) && k[2] == '.') {
            RecompControlProfile *p = &g_ctl_profiles[k[1] - '0'];
            const char *sub = k + 3;
            if (strcmp(sub, "preset") == 0)             p->preset = parse_preset_name(v);
            else if (strcmp(sub, "invert_y") == 0)      p->invert_y = parse_invert_name(v);
            else if (strcmp(sub, "flip_bumpers") == 0)  p->flip_bumpers = atoi(v) ? 1 : 0;
            else if (strcmp(sub, "bumpers_as_triggers") == 0) p->bumpers_as_triggers = atoi(v) ? 1 : 0;
            else if (strcmp(sub, "stick_layout") == 0)  p->stick_layout = parse_layout_name(v);
            else if (strcmp(sub, "stick_response") == 0)p->stick_response = parse_response_name(v);
            else if (strcmp(sub, "deadzone") == 0)      p->deadzone = clamp_deadzone(atoi(v));
            else if (strcmp(sub, "stick_curve") == 0)   p->stick_curve = clamp_curve(strtod(v, NULL));
            else if (strcmp(sub, "gyro_mode") == 0)     p->gyro_mode = parse_gyro_mode(v);
            else if (strcmp(sub, "gyro_sens") == 0)     p->gyro_sens = clamp_gyro_sens(atoi(v));
        }
    }
    fclose(f);
    return 1;
}

static void load_control_options(void)
{
    uint32_t tid = recomp_config_title_id();
    char path[768];
    int i, loaded = 0;

    if (g_ctl_ready && g_ctl_loaded_tid == tid)
        return;

    for (i = 0; i < RECOMP_CONTROL_PROFILES; i++)
        profile_set_defaults(&g_ctl_profiles[i]);
    for (i = 0; i < PORTS; i++)
        g_ctl_active_port[i] = i % RECOMP_CONTROL_PROFILES;
    g_ctl_edit_port = 0;

    if (tid && controls_conf_path(path, sizeof path))
        loaded = read_controls_conf(path);

    if (!loaded) {
        /* Fallback seed from env/config on first run without a per-title conf. */
        RecompControlProfile *p0 = &g_ctl_profiles[0];
        const char *v;
        v = recomp_config_lookup("RECOMP_CONTROL_PRESET", "control_preset");
        if (v && *v) p0->preset = parse_preset_name(v);
        v = recomp_config_lookup("RECOMP_INVERT_Y", "invert_y");
        if (v && *v) p0->invert_y = parse_invert_name(v);
        p0->flip_bumpers = recomp_config_bool("RECOMP_FLIP_BUMPERS", "flip_bumpers", 0);
        p0->bumpers_as_triggers = recomp_config_bool("RECOMP_BUMPERS_AS_TRIGGERS", "bumpers_as_triggers", 0);
        v = recomp_config_lookup("RECOMP_GYRO_MODE", "gyro_mode");
        if (v && *v) p0->gyro_mode = parse_gyro_mode(v);
        v = recomp_config_lookup("RECOMP_GYRO_SENS", "gyro_sens");
        if (v && *v) p0->gyro_sens = clamp_gyro_sens(atoi(v));
        v = recomp_config_lookup("RECOMP_STICK_LAYOUT", "stick_layout");
        if (v && *v) p0->stick_layout = parse_layout_name(v);
        v = recomp_config_lookup("RECOMP_STICK_RESPONSE", "stick_response");
        if (v && *v) {
            p0->stick_response = parse_response_name(v);
            apply_response_preset_values(p0);
        }
        v = recomp_config_lookup("RECOMP_STICK_CURVE", "stick_curve");
        if (v && *v) {
            double c = strtod(v, NULL);
            if (c >= 0.80 && c <= 2.00) {
                p0->stick_curve = c;
                p0->stick_response = 3;
            }
        }
    }

    g_ctl_loaded_tid = tid;
    g_ctl_ready = 1;
    {
        const RecompControlProfile *p = active_profile_for_port(0);
        fprintf(stderr,
                "[INPUT] controls (%08X, ports=[%d,%d,%d,%d]%s): p1.preset=%s invert_y=%s flip=%d layout=%s resp=%s dz=%d curve=%.2f\n",
                tid,
                g_ctl_active_port[0] + 1, g_ctl_active_port[1] + 1,
                g_ctl_active_port[2] + 1, g_ctl_active_port[3] + 1,
                loaded ? ", file" : ", defaults",
                CTL_PRESET_NAMES[p->preset], CTL_INVERT_NAMES[p->invert_y],
                p->flip_bumpers, CTL_LAYOUT_NAMES[p->stick_layout],
                CTL_RESPONSE_NAMES[p->stick_response], p->deadzone, p->stick_curve);
    }
}

void recomp_controls_format_settings(char *out, size_t n)
{
    int port, slot;
    const RecompControlProfile *p;

    load_control_options();
    port = clamp_port(g_ctl_edit_port);
    slot = clamp_profile(g_ctl_active_port[port]);
    p = &g_ctl_profiles[slot];
    snprintf(out, n,
             "ctl_port=%d;ctl_profile=%d;ctl_preset=%s;ctl_invert_y=%s;ctl_flip_bumpers=%d;"
             "ctl_bumpers_as_triggers=%d;ctl_stick_layout=%s;ctl_stick_response=%s;"
             "ctl_deadzone=%d;ctl_stick_curve=%.2f;ctl_gyro_mode=%s;ctl_gyro_sens=%d;"
             "ctl_p0=%d;ctl_p1=%d;ctl_p2=%d;ctl_p3=%d",
             port,
             slot,
             CTL_PRESET_NAMES[p->preset],
             CTL_INVERT_NAMES[p->invert_y],
             p->flip_bumpers ? 1 : 0,
             p->bumpers_as_triggers ? 1 : 0,
             CTL_LAYOUT_NAMES[p->stick_layout],
             CTL_RESPONSE_NAMES[p->stick_response],
             p->deadzone,
             p->stick_curve,
             CTL_GYRO_NAMES[p->gyro_mode],
             clamp_gyro_sens(p->gyro_sens),
             clamp_profile(g_ctl_active_port[0]),
             clamp_profile(g_ctl_active_port[1]),
             clamp_profile(g_ctl_active_port[2]),
             clamp_profile(g_ctl_active_port[3]));
}

int recomp_controls_set_option(const char *key, const char *value)
{
    RecompControlProfile *p;
    int port;

    if (!key || strncmp(key, "ctl_", 4) != 0)
        return 0;
    load_control_options();
    port = clamp_port(g_ctl_edit_port);

    if (strcmp(key, "ctl_port") == 0) {
        g_ctl_edit_port = clamp_port(value ? atoi(value) : 0);
        return 1;
    }
    if (strcmp(key, "ctl_profile") == 0) {
        g_ctl_active_port[port] = clamp_profile(value ? atoi(value) : 0);
        save_control_options();
        return 1;
    }

    p = active_profile_for_port((unsigned)port);
    if (strcmp(key, "ctl_preset") == 0) {
        p->preset = parse_preset_name(value);
    } else if (strcmp(key, "ctl_invert_y") == 0) {
        p->invert_y = parse_invert_name(value);
    } else if (strcmp(key, "ctl_flip_bumpers") == 0) {
        p->flip_bumpers = (value && atoi(value) != 0) ? 1 : 0;
    } else if (strcmp(key, "ctl_bumpers_as_triggers") == 0) {
        p->bumpers_as_triggers = (value && atoi(value) != 0) ? 1 : 0;
    } else if (strcmp(key, "ctl_gyro_mode") == 0) {
        p->gyro_mode = parse_gyro_mode(value);
        if (port == 0)
            recomp_pad_gyro_set_enabled(p->gyro_mode != 0);
    } else if (strcmp(key, "ctl_gyro_sens") == 0) {
        p->gyro_sens = clamp_gyro_sens(value ? atoi(value) : GYRO_DEFAULT_SENS);
    } else if (strcmp(key, "ctl_stick_layout") == 0) {
        p->stick_layout = parse_layout_name(value);
    } else if (strcmp(key, "ctl_stick_response") == 0) {
        p->stick_response = parse_response_name(value);
        apply_response_preset_values(p);
    } else if (strcmp(key, "ctl_deadzone") == 0) {
        p->deadzone = clamp_deadzone(value ? atoi(value) : RP5_DEFAULT_DEADZONE);
        p->stick_response = 3; /* custom */
    } else if (strcmp(key, "ctl_stick_curve") == 0) {
        p->stick_curve = clamp_curve(value ? strtod(value, NULL) : RP5_DEFAULT_CURVE);
        p->stick_response = 3; /* custom */
    } else if (strcmp(key, "ctl_reset") == 0) {
        profile_set_defaults(p);
    } else {
        return 0;
    }

    save_control_options();
    return 1;
}

static void swap_analog(BYTE *a, BYTE *b)
{
    BYTE t = *a;
    *a = *b;
    *b = t;
}

static void swap_analog_digital(BYTE *analog, WORD *buttons, WORD mask)
{
    BYTE was_analog = *analog;
    int was_digital = (*buttons & mask) != 0;
    *analog = was_digital ? 255 : 0;
    if (was_analog >= 64)
        *buttons |= mask;
    else
        *buttons &= (WORD)~mask;
}

static void swap_digital_pair(WORD *buttons, WORD a, WORD b)
{
    int ha = (*buttons & a) != 0;
    int hb = (*buttons & b) != 0;
    if (ha) *buttons |= b; else *buttons &= (WORD)~b;
    if (hb) *buttons |= a; else *buttons &= (WORD)~a;
}

static void apply_control_overrides(unsigned port, XBOX_GAMEPAD *out)
{
    const RecompControlProfile *p = active_profile_for_port(port);
    uint32_t tid = recomp_config_title_id();
    /* TS2 (0x4553000A) defaults to inverted pitch on a fresh Xbox profile;
     * TSFP (0x45410066) defaults to non-inverted (modern twin-stick). */
    int native_inverted = (tid == 0x4553000Au);
    SHORT t;

    /* 1. Gameplay button presets (menu A/B/Start/Back/D-Pad stay intact).
     *    TS2 Xbox default:  RT=Fire, LT=Aim, RB/Black=Alt Fire, LB/White=Unused,
     *                       B=Crouch, X=Unused, Y=Reload, L3=Crouch, R3=Aim Mode.
     *    TSFP Xbox default: RT=Fire, LT=Aim, RB/Black=Melee, LB/White=Grenade,
     *                       B=Crouch, X=Reload, Y=Unassigned, L3=Crouch, R3=Aim/Zoom. */
    switch (p->preset) {
    case 1: /* duty_calls: LT Aim, RT Fire, X Reload, B Crouch, RB/LB Melee & Grenade */
        if (tid == 0x4553000Au) {
            swap_analog(&out->bAnalogButtons[XBOX_BUTTON_X], &out->bAnalogButtons[XBOX_BUTTON_Y]);
        }
        break;
    case 2: /* spartan: Halo-style R3 Zoom (LT<->R3), RT Fire, X Reload, L3 Crouch */
        swap_analog_digital(&out->bAnalogButtons[XBOX_BUTTON_LTRIGGER], &out->wButtons, XBOX_GAMEPAD_RIGHT_THUMB);
        if (tid == 0x4553000Au) {
            swap_analog(&out->bAnalogButtons[XBOX_BUTTON_X], &out->bAnalogButtons[XBOX_BUTTON_Y]);
        }
        break;
    case 3: /* tactical: swap L3 <-> R3 (Crouch on R3, Aim/Zoom on L3) */
        swap_digital_pair(&out->wButtons, XBOX_GAMEPAD_LEFT_THUMB, XBOX_GAMEPAD_RIGHT_THUMB);
        break;
    case 4: /* ps2_classic: R1/L1 fire/aim, R2/L2 Black/White (RT<->RB, LT<->LB) */
        swap_analog(&out->bAnalogButtons[XBOX_BUTTON_RTRIGGER], &out->bAnalogButtons[XBOX_BUTTON_BLACK]);
        swap_analog(&out->bAnalogButtons[XBOX_BUTTON_LTRIGGER], &out->bAnalogButtons[XBOX_BUTTON_WHITE]);
        break;
    default: /* classic */
        break;
    }

    /* 2. Independent Flip Bumpers / Triggers toggle. */
    if (p->flip_bumpers) {
        swap_analog(&out->bAnalogButtons[XBOX_BUTTON_RTRIGGER], &out->bAnalogButtons[XBOX_BUTTON_BLACK]);
        swap_analog(&out->bAnalogButtons[XBOX_BUTTON_LTRIGGER], &out->bAnalogButtons[XBOX_BUTTON_WHITE]);
    }

    /* 2b. Bumpers as Triggers: LB/RB also pull LT/RT (Black/White cleared). */
    if (p->bumpers_as_triggers) {
        if (out->bAnalogButtons[XBOX_BUTTON_WHITE] > out->bAnalogButtons[XBOX_BUTTON_LTRIGGER])
            out->bAnalogButtons[XBOX_BUTTON_LTRIGGER] = out->bAnalogButtons[XBOX_BUTTON_WHITE];
        if (out->bAnalogButtons[XBOX_BUTTON_BLACK] > out->bAnalogButtons[XBOX_BUTTON_RTRIGGER])
            out->bAnalogButtons[XBOX_BUTTON_RTRIGGER] = out->bAnalogButtons[XBOX_BUTTON_BLACK];
        out->bAnalogButtons[XBOX_BUTTON_WHITE] = 0;
        out->bAnalogButtons[XBOX_BUTTON_BLACK] = 0;
    }

    /* 3. Independent Stick Layout toggle. */
    switch (p->stick_layout) {
    case 1: /* southpaw: swap entire sticks */
        t = out->sThumbLX; out->sThumbLX = out->sThumbRX; out->sThumbRX = t;
        t = out->sThumbLY; out->sThumbLY = out->sThumbRY; out->sThumbRY = t;
        break;
    case 2: /* legacy: swap horizontal axes (LX <-> RX) */
        t = out->sThumbLX; out->sThumbLX = out->sThumbRX; out->sThumbRX = t;
        break;
    case 3: /* tsfp_radical / Legacy Southpaw: swap vertical axes (LY <-> RY) */
        t = out->sThumbLY; out->sThumbLY = out->sThumbRY; out->sThumbRY = t;
        break;
    default:
        break;
    }

    /* 4. Independent Invert Y-Axis toggle (title-aware Force Invert / Force Normal). */
    if ((p->invert_y == 1 && !native_inverted) ||
        (p->invert_y == 2 && native_inverted)) {
        out->sThumbRY = (out->sThumbRY == -32768) ? 32767 : (SHORT)(-out->sThumbRY);
    }
}

static double stick_curve_exponent(unsigned port)
{
    const RecompControlProfile *p;

    load_control_options();
    p = active_profile_for_port(port);
    if (p->stick_response == 1) return 1.00;
    if (p->stick_response == 2) return 1.50;
    if (p->stick_response == 3) return clamp_curve(p->stick_curve);
    return RP5_DEFAULT_CURVE;
}

static int effective_deadzone(unsigned port, int base_dz)
{
    const RecompControlProfile *p;
    (void)base_dz;

    load_control_options();
    p = active_profile_for_port(port);
    if (p->stick_response == 1) return 1000;
    if (p->stick_response == 2) return 2800;
    if (p->stick_response == 3) return clamp_deadzone(p->deadzone);
    return RP5_DEFAULT_DEADZONE;
}

static int radial_axis_magnitude(unsigned port, const RecompPadState *pad, int axis, int sign, int deadzone)
{
    double ax, ay, comp, r, span, scaled, curve;
    int mag;

    if (axis == AXIS_LX || axis == AXIS_LY) {
        ax = (double)pad->lx;
        ay = (double)pad->ly;
        comp = (axis == AXIS_LX) ? ax : ay;
    } else {
        ax = (double)pad->rx;
        ay = (double)pad->ry;
        comp = (axis == AXIS_RX) ? ax : ay;
    }

    comp *= (double)sign;
    if (comp <= 0.0)
        return 0;

    r = sqrt(ax * ax + ay * ay);
    if (r <= (double)deadzone)
        return 0;

    span = 32767.0 - (double)deadzone;
    if (span <= 0.0)
        return 255;

    scaled = (r - (double)deadzone) / span;
    if (scaled > 1.0)
        scaled = 1.0;

    curve = stick_curve_exponent(port);
    if (curve != 1.0)
        scaled = pow(scaled, curve);

    mag = (int)((comp / r) * scaled * 255.0 + 0.5);
    if (mag < 0) return 0;
    if (mag > 255) return 255;
    return mag;
}

/* Every source reads as a 0..255 magnitude, whatever it is: that is what
 * makes a trigger bindable to a key and a button bindable to a stick. */
static int source_magnitude(unsigned port, const Source *s, KeyCache *kc,
                            const RecompPadState *pad, int have_pad, int deadzone)
{
    switch (s->kind) {
    case SRC_KEY:
        return key_down(kc, s->arg) ? 255 : 0;
    case SRC_MOUSE:
        if (s->arg == RECOMP_MOUSE_WHEEL_UP || s->arg == RECOMP_MOUSE_WHEEL_DOWN)
            return now_us() < g_wheel_until[s->arg - RECOMP_MOUSE_WHEEL_UP] ? 255 : 0;
        return (g_mouse_held & (1L << s->arg)) ? 255 : 0;
    case SRC_PAD_BUTTON:
        if (!have_pad)
            return 0;
        return (pad->buttons & PAD_BITS[s->arg]) ? 255 : 0;
    case SRC_PAD_TRIGGER: {
        /* A resting trigger can read a few units above zero, and a title
         * that treats any non-zero analog button as pressed would fire
         * forever. Below XInput's own recommended threshold is "not
         * pressed"; above it the value passes through untouched. */
        int t;
        if (!have_pad)
            return 0;
        t = s->arg ? pad->right_trigger : pad->left_trigger;
        return t < TRIGGER_THRESHOLD ? 0 : t;
    }
    case SRC_PAD_AXIS: {
        int v, span;
        if (!have_pad)
            return 0;
        if (radial_deadzone_enabled())
            return radial_axis_magnitude(port, pad, s->arg, s->sign, deadzone);
        v = axis_value(pad, s->arg) * s->sign;
        if (v <= deadzone)
            return 0;
        if (v > 32767)
            v = 32767;
        span = 32767 - deadzone;
        if (span <= 0)
            return 255;
        return (v - deadzone) * 255 / span;
    }
    default:
        return 0;
    }
}

/* The first thing pressed on a port, named once. A binding that is wrong is
 * otherwise invisible: the title just never responds, and there is no way to
 * tell a mis-bound key from a title that is not reading the pad at all. */
static void say_first_press(unsigned port, const char *control)
{
    static int said[PORTS];

    if (port < PORTS && !said[port]) {
        char name[64];
        said[port] = 1;
        name[0] = '\0';
        if (g_ctl[port].device == DEV_PAD)
            recomp_pad_name(g_ctl[port].pad, name, sizeof name);
        fprintf(stderr, "[INPUT] port %u first press: %s (%s%s%s)\n", port + 1,
                control, g_ctl[port].label, name[0] ? ": " : "", name);
        fflush(stderr);
    }
}

int recomp_bindings_sample(unsigned port, XBOX_GAMEPAD *out)
{
    Controller *c;
    KeyCache kc;
    RecompPadState pad;
    int have_pad = 0, i;
    int axis[4] = { 0, 0, 0, 0 };

    if (!out)
        return 0;
    recomp_bindings_init();
    memset(out, 0, sizeof *out);
    if (port >= PORTS)
        return 0;
    c = &g_ctl[port];
    if (c->device == DEV_NONE) {
        /* A phone with no pad: the touch controls are controller 1. */
        if (port == 0 && recomp_touch_enabled()) {
            recomp_touch_apply(out);
            return 1;
        }
        return 0;
    }
    memset(&kc, 0, sizeof kc);
    key_cache_tick();
    memset(&pad, 0, sizeof pad);
    if (c->device == DEV_PAD)
        have_pad = recomp_pad_read(c->pad, &pad);

    int dz;
    load_control_options();
    dz = effective_deadzone(port, c->deadzone);

    for (i = 0; i < CONTROL_COUNT; i++) {
        int mag = 0, s;

        for (s = 0; s < c->bind[i].count; s++) {
            int m = source_magnitude(port, &c->bind[i].src[s], &kc, &pad, have_pad,
                                     dz);
            if (m > mag)
                mag = m;
        }
        if (!mag)
            continue;
        say_first_press(port, CONTROLS[i].name);
        switch (CONTROLS[i].kind) {
        case K_DIGITAL:
            if (mag >= 64)
                out->wButtons |= CONTROLS[i].arg;
            break;
        case K_ANALOG:
            if (mag > out->bAnalogButtons[CONTROLS[i].arg])
                out->bAnalogButtons[CONTROLS[i].arg] = (BYTE)mag;
            break;
        default:
            axis[CONTROLS[i].arg] += CONTROLS[i].sign * mag;
            break;
        }
    }
    for (i = 0; i < 4; i++) {
        long v;
        if (axis[i] > 255)  axis[i] = 255;
        if (axis[i] < -255) axis[i] = -255;
        v = (long)axis[i] * 32767 / 255;
        switch (i) {
        case AXIS_LX: out->sThumbLX = (SHORT)v; break;
        case AXIS_LY: out->sThumbLY = (SHORT)v; break;
        case AXIS_RX: out->sThumbRX = (SHORT)v; break;
        default:      out->sThumbRY = (SHORT)v; break;
        }
    }
    /* Mouse look goes on top of the right stick's bindings rather than in
     * place of them: the pad's stick, or keys bound to it, still turn. */
    if (port == 0 && g_look.on) {
        float look[2];

        look_axes(look);
        if (look[0] != 0.0f || look[1] != 0.0f) {
            say_first_press(port, "mouse look");
            out->sThumbRX = add_look(out->sThumbRX, look[0]);
            out->sThumbRY = add_look(out->sThumbRY, look[1]);
        }
    }
    /* Apply per-port preset, bumper flip, stick layout & Y-axis inversion overrides. */
    apply_control_overrides(port, out);
    /* Opt-in SDL3 handheld/gamepad gyro aim (default OFF, zero overhead when off). */
    if (port == 0) {
        const RecompControlProfile *gp = active_profile_for_port(0);
        if (gp->gyro_mode != 0) {
            int ads_ok = (gp->gyro_mode == 2) ||
                         (out->bAnalogButtons[XBOX_BUTTON_LTRIGGER] >= TRIGGER_THRESHOLD) ||
                         (gp->preset == 2 && (out->wButtons & XBOX_GAMEPAD_RIGHT_THUMB));
            recomp_pad_gyro_set_enabled(1);
            if (ads_ok) {
                float g[2];
                if (recomp_pad_gyro_read(g)) {
                    float scale = ((float)clamp_gyro_sens(gp->gyro_sens) / 100.0f) / GYRO_FULL_RAD_S;
                    float gx = g[0], gy = g[1];
                    uint32_t tid = recomp_config_title_id();
                    int pitch_inverted = (gp->invert_y == 1) ? 1 : (gp->invert_y == 2) ? 0 : (tid == 0x4553000Au);
                    if (fabsf(gx) < GYRO_DEADZONE_RAD_S) gx = 0.0f;
                    if (fabsf(gy) < GYRO_DEADZONE_RAD_S) gy = 0.0f;
                    if (pitch_inverted) gy = -gy;
                    gx *= scale;
                    gy *= scale;
                    if (gx > 1.0f) gx = 1.0f; else if (gx < -1.0f) gx = -1.0f;
                    if (gy > 1.0f) gy = 1.0f; else if (gy < -1.0f) gy = -1.0f;
                    if (gx != 0.0f || gy != 0.0f) {
                        out->sThumbRX = add_look(out->sThumbRX, gx);
                        out->sThumbRY = add_look(out->sThumbRY, gy);
                    }
                }
            }
        } else {
            recomp_pad_gyro_set_enabled(0);
        }
    }
    /* The on-screen controls, on top of everything bound (touch_controls.h). */
    if (port == 0)
        recomp_touch_apply(out);
    return 1;
}

unsigned recomp_bindings_present_mask(void)
{
    static unsigned long long next;
    static unsigned mask;
    unsigned long long now;
    int i;

    recomp_bindings_init();
    now = now_ms();
    if (mask && now < next)
        return mask;
    next = now + 250;
    mask = 0;
    for (i = 0; i < PORTS; i++) {
        Controller *c = &g_ctl[i];
        if (c->device == DEV_KEYBOARD || (c->device == DEV_PAD && c->has_key) ||
            (i == 0 && c->device != DEV_NONE && g_look.on)) {
            mask |= 1u << i;
        } else if (c->device == DEV_PAD) {
            RecompPadState st;
            if (recomp_pad_read(c->pad, &st))
                mask |= 1u << i;
        }
    }
    return mask;
}

void recomp_bindings_rumble(unsigned port, unsigned short low, unsigned short high)
{
    recomp_bindings_init();
    if (port < PORTS && g_ctl[port].device == DEV_PAD)
        recomp_pad_rumble(g_ctl[port].pad, low, high);
}
