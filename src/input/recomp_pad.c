/*
 * recomp_pad.c -- the host's game pads through SDL3, or XInput on Windows.
 * recomp_pad.h says what this is for; the notes here are about how.
 *
 * SDL3 is started with the gamepad subsystem only: no window, no event
 * loop. So nothing here waits for SDL events. The pad list is re-read every
 * SCAN_MS, pad state is refreshed with SDL_UpdateGamepads at most once a
 * millisecond however often a title polls, and the joystick and gamepad
 * event types are switched off so an event queue nobody drains cannot
 * grow. On Windows SDL's raw-input work runs on its own thread
 * (SDL_HINT_JOYSTICK_THREAD), because the threads that poll here are the
 * title's.
 */
#include "recomp_pad.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <SDL3/SDL.h>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  include <windows.h>
#  include <xinput.h>
#  include <mmsystem.h>
#endif

#define SCAN_MS       250u     /* pad scan cadence when no pad is seated */
#define SCAN_SEATED_MS 1000u   /* slower cadence once at least one pad is seated */
#define RUMBLE_MS   30000u     /* SDL rumble has a duration; XInput's does not */

static int g_api = -1;         /* resolved on first use */
static int g_api_asked = RECOMP_PAD_API_SDL;

static int env_api(void)
{
    const char *v = getenv("RECOMP_PAD_API");
    if (!v || !*v)
        return -1;
    if (SDL_strcasecmp(v, "xinput") == 0)
        return RECOMP_PAD_API_XINPUT;
    if (SDL_strcasecmp(v, "sdl") == 0 || SDL_strcasecmp(v, "sdl3") == 0)
        return RECOMP_PAD_API_SDL;
    fprintf(stderr, "[INPUT] RECOMP_PAD_API=%s is not sdl or xinput; ignored\n", v);
    return -1;
}

void recomp_pad_set_api(int api)
{
    g_api_asked = api == RECOMP_PAD_API_XINPUT ? RECOMP_PAD_API_XINPUT : RECOMP_PAD_API_SDL;
    g_api = -1;         /* resolved again on the next read: the launcher flips it live */
}

/* ---- SDL3 ------------------------------------------------------------- */

typedef struct {
    SDL_Gamepad   *pad;
    SDL_JoystickID id;
    uint16_t       rumble_low, rumble_high;
    uint64_t       rumble_at;
} SdlSlot;

static SdlSlot         g_sdl[RECOMP_PAD_SLOTS];
static SDL_SpinLock    g_lock;
static int             g_sdl_state;   /* 0 not tried, 1 running, -1 failed */
static uint64_t        g_scan_at, g_update_at;

static int sdl_start(void)
{
    Uint32 t;
    int v;

    if (g_sdl_state)
        return g_sdl_state > 0;
    SDL_SetHint(SDL_HINT_JOYSTICK_THREAD, "1");
    /* The window the player looks at may not be SDL's, so SDL cannot know
     * it has focus: read the pads regardless, as XInput always did. */
    SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1");
#ifndef _WIN32
    /* The gamepad subsystem brings up SDL's events, which would otherwise
     * turn SIGINT/SIGTERM into a quit event nobody reads: a timeout or
     * Ctrl-C must still end the process (src/host/host_sdl.c does the same).
     * Windows keeps its behaviour as it was. */
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
#endif
    if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
        fprintf(stderr, "[INPUT] SDL3 could not start its gamepad support (%s)\n",
                SDL_GetError());
        g_sdl_state = -1;
        return 0;
    }
    for (t = SDL_EVENT_JOYSTICK_AXIS_MOTION; t < SDL_EVENT_FINGER_DOWN; t++)
        SDL_SetEventEnabled(t, false);
    v = SDL_GetVersion();
    fprintf(stderr, "[INPUT] pads through SDL3 %d.%d.%d (RECOMP_PAD_API=xinput for XInput)\n",
            SDL_VERSIONNUM_MAJOR(v), SDL_VERSIONNUM_MINOR(v), SDL_VERSIONNUM_MICRO(v));
    fflush(stderr);
    g_sdl_state = 1;
    return 1;
}

/* Called with g_lock held. Drops pads that went away and seats new ones in
 * the first free slot. */
static void sdl_scan(uint64_t now)
{
    SDL_JoystickID *ids;
    int n = 0, i, s, seated_count = 0;

    for (s = 0; s < RECOMP_PAD_SLOTS; s++) {
        if (g_sdl[s].pad) {
            if (!SDL_GamepadConnected(g_sdl[s].pad)) {
                fprintf(stderr, "[INPUT] pad %d disconnected\n", s + 1);
                SDL_CloseGamepad(g_sdl[s].pad);
                memset(&g_sdl[s], 0, sizeof g_sdl[s]);
            } else {
                seated_count++;
            }
        }
    }
    /* Avoid taking SDL's joystick lock when all slots are full or no
     * gamepads are present at all. */
    if (seated_count >= RECOMP_PAD_SLOTS || (seated_count == 0 && !SDL_HasGamepad())) {
        g_scan_at = now + (seated_count ? SCAN_SEATED_MS : SCAN_MS);
        return;
    }
    ids = SDL_GetGamepads(&n);
    for (i = 0; ids && i < n; i++) {
        int seated = 0, free_slot = -1;
        for (s = 0; s < RECOMP_PAD_SLOTS; s++) {
            if (g_sdl[s].pad && g_sdl[s].id == ids[i])
                seated = 1;
            else if (!g_sdl[s].pad && free_slot < 0)
                free_slot = s;
        }
        if (seated || free_slot < 0)
            continue;
        g_sdl[free_slot].pad = SDL_OpenGamepad(ids[i]);
        if (g_sdl[free_slot].pad) {
            const char *name = SDL_GetGamepadName(g_sdl[free_slot].pad);
            g_sdl[free_slot].id = ids[i];
            seated_count++;
            fprintf(stderr, "[INPUT] pad %d: %s\n", free_slot + 1, name ? name : "(unnamed)");
        }
    }
    SDL_free(ids);
    fflush(stderr);
    g_scan_at = now + (seated_count ? SCAN_SEATED_MS : SCAN_MS);
}

static int16_t flip_y(Sint16 v)
{
    return v == -32768 ? (int16_t)32767 : (int16_t)-v;
}

static int sdl_read(int slot, RecompPadState *out)
{
    SDL_Gamepad *p;
    uint64_t now;
    uint16_t b = 0;

    SDL_LockSpinlock(&g_lock);          /* first use starts SDL, once */
    if (!sdl_start()) {
        SDL_UnlockSpinlock(&g_lock);
        return 0;
    }
    now = SDL_GetTicks();
    if (now != g_update_at) {
        SDL_UpdateGamepads();
        g_update_at = now;
    }
    if (now >= g_scan_at)
        sdl_scan(now);
    p = g_sdl[slot].pad;
    if (p && (g_sdl[slot].rumble_low || g_sdl[slot].rumble_high) &&
        now - g_sdl[slot].rumble_at > RUMBLE_MS / 2) {
        SDL_RumbleGamepad(p, g_sdl[slot].rumble_low, g_sdl[slot].rumble_high, RUMBLE_MS);
        g_sdl[slot].rumble_at = now;
    }
    SDL_UnlockSpinlock(&g_lock);
    if (!p)
        return 0;

    if (SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_DPAD_UP))        b |= RECOMP_PAD_DPAD_UP;
    if (SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_DPAD_DOWN))      b |= RECOMP_PAD_DPAD_DOWN;
    if (SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_DPAD_LEFT))      b |= RECOMP_PAD_DPAD_LEFT;
    if (SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_DPAD_RIGHT))     b |= RECOMP_PAD_DPAD_RIGHT;
    if (SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_START))          b |= RECOMP_PAD_START;
    if (SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_BACK))           b |= RECOMP_PAD_BACK;
    if (SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_LEFT_STICK))     b |= RECOMP_PAD_LEFT_THUMB;
    if (SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_RIGHT_STICK))    b |= RECOMP_PAD_RIGHT_THUMB;
    if (SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_LEFT_SHOULDER))  b |= RECOMP_PAD_LEFT_SHOULDER;
    if (SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER)) b |= RECOMP_PAD_RIGHT_SHOULDER;
    /* By position, as SDL3 names them: the bottom face button is A on an
     * Xbox pad, Cross on a PlayStation one and B on a Nintendo one, and it
     * is the button a title asking for A expects under the right thumb. */
    if (SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_SOUTH))          b |= RECOMP_PAD_A;
    if (SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_EAST))           b |= RECOMP_PAD_B;
    if (SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_WEST))           b |= RECOMP_PAD_X;
    if (SDL_GetGamepadButton(p, SDL_GAMEPAD_BUTTON_NORTH))          b |= RECOMP_PAD_Y;
    out->buttons = b;
    /* Triggers are 0..32767 in SDL, 0..255 in XInput. Clamp negative values
     * to 0 so resting noise never wraps to 255. */
    {
        Sint16 lt = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFT_TRIGGER);
        Sint16 rt = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHT_TRIGGER);
        out->left_trigger  = lt > 0 ? (uint8_t)(lt >> 7) : 0;
        out->right_trigger = rt > 0 ? (uint8_t)(rt >> 7) : 0;
    }
    /* SDL's Y axes point down and XInput's up. Negated, with -32768 (full
     * down in SDL) clamped to 32767 so it does not overflow, and 0 staying 0
     * at rest. */
    out->lx = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTX);
    out->ly = flip_y(SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_LEFTY));
    out->rx = SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHTX);
    out->ry = flip_y(SDL_GetGamepadAxis(p, SDL_GAMEPAD_AXIS_RIGHTY));
    return 1;
}

/* ---- XInput (Windows) ----------------------------------------------------- */

#if defined(_WIN32)

/* XInputGetState on an empty slot costs about a millisecond, and a title
 * polls its pads several times a frame: an unplugged port would cost more
 * than the game. An empty slot is re-checked once a second, a full one
 * every poll. */
static int xinput_read(int slot, RecompPadState *out)
{
    static int connected[RECOMP_PAD_SLOTS];
    static ULONGLONG retry_at[RECOMP_PAD_SLOTS];
    ULONGLONG now = GetTickCount64();
    XINPUT_STATE st;

    if (!connected[slot] && now < retry_at[slot])
        return 0;
    memset(&st, 0, sizeof st);
    if (XInputGetState((DWORD)slot, &st) != ERROR_SUCCESS) {
        connected[slot] = 0;
        retry_at[slot] = now + 1000;
        return 0;
    }
    connected[slot] = 1;
    out->buttons = st.Gamepad.wButtons;
    out->left_trigger = st.Gamepad.bLeftTrigger;
    out->right_trigger = st.Gamepad.bRightTrigger;
    out->lx = st.Gamepad.sThumbLX;
    out->ly = st.Gamepad.sThumbLY;
    out->rx = st.Gamepad.sThumbRX;
    out->ry = st.Gamepad.sThumbRY;
    return 1;
}

#endif

/* ---- the interface ---------------------------------------------------------- */

int recomp_pad_api(void)
{
    if (g_api < 0) {
        int e = env_api();
        g_api = e >= 0 ? e : g_api_asked;
#if !defined(_WIN32)
        g_api = RECOMP_PAD_API_SDL;
#endif
        if (g_api == RECOMP_PAD_API_XINPUT) {
            fprintf(stderr, "[INPUT] pads through XInput (Xbox controllers only)\n");
            fflush(stderr);
        }
    }
    return g_api;
}

const char *recomp_pad_api_name(void)
{
    return recomp_pad_api() == RECOMP_PAD_API_XINPUT ? "XInput" : "SDL3";
}

#if defined(_WIN32)
static int16_t winmm_axis_x(DWORD v)
{
    int32_t d = (int32_t)v - 32768;
    if (d < -32768) d = -32768;
    if (d > 32767) d = 32767;
    return (int16_t)d;
}

static int16_t winmm_axis_y(DWORD v)
{
    int32_t d = 32767 - (int32_t)v;
    if (d < -32768) d = -32768;
    if (d > 32767) d = 32767;
    return (int16_t)d;
}

static int winmm_read(int slot, RecompPadState *out)
{
    static int logged[RECOMP_PAD_SLOTS];
    JOYINFOEX ji;
    JOYCAPSA caps;
    uint16_t b = 0;

    memset(&ji, 0, sizeof ji);
    ji.dwSize = sizeof ji;
    ji.dwFlags = JOY_RETURNALL;
    if (joyGetPosEx((UINT)slot, &ji) != JOYERR_NOERROR)
        return 0;

    if (!logged[slot]) {
        logged[slot] = 1;
        if (joyGetDevCapsA((UINT)slot, &caps, sizeof caps) == JOYERR_NOERROR) {
            fprintf(stderr, "[INPUT] pad %d (winmm fallback): VID %04X PID %04X (%u axes, %u buttons)\n",
                    slot + 1, caps.wMid, caps.wPid, caps.wNumAxes, caps.wNumButtons);
        } else {
            fprintf(stderr, "[INPUT] pad %d (winmm fallback) connected\n", slot + 1);
        }
        fflush(stderr);
    }

    if (ji.dwButtons & (1u << 0)) b |= RECOMP_PAD_A;
    if (ji.dwButtons & (1u << 1)) b |= RECOMP_PAD_B;
    if (ji.dwButtons & (1u << 2)) b |= RECOMP_PAD_X;
    if (ji.dwButtons & (1u << 3)) b |= RECOMP_PAD_Y;
    if (ji.dwButtons & (1u << 4)) b |= RECOMP_PAD_LEFT_SHOULDER;
    if (ji.dwButtons & (1u << 5)) b |= RECOMP_PAD_RIGHT_SHOULDER;
    if (ji.dwButtons & ((1u << 6) | (1u << 10))) b |= RECOMP_PAD_BACK;
    if (ji.dwButtons & ((1u << 7) | (1u << 11))) b |= RECOMP_PAD_START;
    if (ji.dwButtons & (1u << 8)) b |= RECOMP_PAD_LEFT_THUMB;
    if (ji.dwButtons & (1u << 9)) b |= RECOMP_PAD_RIGHT_THUMB;

    if (ji.dwPOV != 0xFFFFu && ji.dwPOV < 36000u) {
        DWORD p = ji.dwPOV;
        if (p >= 31500u || p <= 4500u)  b |= RECOMP_PAD_DPAD_UP;
        if (p >= 4500u  && p <= 13500u) b |= RECOMP_PAD_DPAD_RIGHT;
        if (p >= 13500u && p <= 22500u) b |= RECOMP_PAD_DPAD_DOWN;
        if (p >= 22500u && p <= 31500u) b |= RECOMP_PAD_DPAD_LEFT;
    }

    out->buttons = b;
    out->lx = winmm_axis_x(ji.dwXpos);
    out->ly = winmm_axis_y(ji.dwYpos);
    out->rx = winmm_axis_x(ji.dwZpos);
    out->ry = winmm_axis_y(ji.dwRpos);
    if (joyGetDevCapsA((UINT)slot, &caps, sizeof caps) == JOYERR_NOERROR) {
        if (caps.wNumAxes >= 6) {
            out->left_trigger  = (uint8_t)(ji.dwUpos >> 8);
            out->right_trigger = (uint8_t)(ji.dwVpos >> 8);
        } else if (caps.wNumAxes == 5) {
            /* Legacy XInput HID winmm mapping packs LT/RT into dwZpos (LT > 32768, RT < 32768). */
            if (ji.dwZpos > 32768u)
                out->left_trigger = (uint8_t)(((ji.dwZpos - 32768u) * 255u) / 32767u);
            else if (ji.dwZpos < 32768u)
                out->right_trigger = (uint8_t)(((32768u - ji.dwZpos) * 255u) / 32768u);
        }
    }
    return 1;
}
#endif

int recomp_pad_read(int slot, RecompPadState *out)
{
    if (!out)
        return 0;
    memset(out, 0, sizeof *out);
    if (slot < 0 || slot >= RECOMP_PAD_SLOTS)
        return 0;
#if defined(_WIN32)
    if (recomp_pad_api() == RECOMP_PAD_API_XINPUT)
        return xinput_read(slot, out) || winmm_read(slot, out);
    return sdl_read(slot, out) || winmm_read(slot, out);
#else
    (void)recomp_pad_api();
    return sdl_read(slot, out);
#endif
}

void recomp_pad_name(int slot, char *out, size_t n)
{
    if (!out || !n)
        return;
    out[0] = '\0';
    if (slot < 0 || slot >= RECOMP_PAD_SLOTS)
        return;
#if defined(_WIN32)
    if (recomp_pad_api() == RECOMP_PAD_API_XINPUT) {
        RecompPadState st;
        if (xinput_read(slot, &st)) {
            snprintf(out, n, "Xbox controller");
            return;
        }
    }
#endif
    {
        RecompPadState st;
        const char *name = NULL;
        if (sdl_read(slot, &st)) {
            SDL_LockSpinlock(&g_lock);
            if (g_sdl[slot].pad)
                name = SDL_GetGamepadName(g_sdl[slot].pad);
            snprintf(out, n, "%s", name ? name : "Gamepad");
            SDL_UnlockSpinlock(&g_lock);
            return;
        }
    }
#if defined(_WIN32)
    {
        RecompPadState st;
        if (winmm_read(slot, &st)) {
            JOYCAPSA caps;
            if (joyGetDevCapsA((UINT)slot, &caps, sizeof caps) == JOYERR_NOERROR)
                snprintf(out, n, "%s (winmm %04X:%04X)", caps.szPname, caps.wMid, caps.wPid);
            else
                snprintf(out, n, "Gamepad (winmm)");
        }
    }
#endif
}

void recomp_pad_rumble(int slot, uint16_t low, uint16_t high)
{
    if (slot < 0 || slot >= RECOMP_PAD_SLOTS)
        return;
#if defined(_WIN32)
    if (recomp_pad_api() == RECOMP_PAD_API_XINPUT) {
        XINPUT_VIBRATION v;
        v.wLeftMotorSpeed = low;
        v.wRightMotorSpeed = high;
        XInputSetState((DWORD)slot, &v);
        return;
    }
#endif
    SDL_LockSpinlock(&g_lock);
    if (!sdl_start()) {
        SDL_UnlockSpinlock(&g_lock);
        return;
    }
    g_sdl[slot].rumble_low = low;
    g_sdl[slot].rumble_high = high;
    if (g_sdl[slot].pad) {
        SDL_RumbleGamepad(g_sdl[slot].pad, low, high, (low || high) ? RUMBLE_MS : 0);
        g_sdl[slot].rumble_at = SDL_GetTicks();
    }
    SDL_UnlockSpinlock(&g_lock);
}

/* ---- SDL3 Gyroscope (opt-in handheld IMU / gyro gamepad) -------------- */

static int         g_gyro_wanted;
static int         g_gyro_sensor_init;  /* 0 not tried, 1 ok, -1 failed */
static SDL_Sensor *g_gyro_sensor;
static int         g_gyro_pad_active;
static SDL_Gamepad *g_gyro_pad_ptr;
static int         g_gyro_logged;

static void gyro_close_locked(void)
{
    if (g_gyro_sensor) {
        SDL_CloseSensor(g_gyro_sensor);
        g_gyro_sensor = NULL;
    }
    if (g_gyro_pad_ptr) {
        if (SDL_GamepadConnected(g_gyro_pad_ptr))
            SDL_SetGamepadSensorEnabled(g_gyro_pad_ptr, SDL_SENSOR_GYRO, false);
        g_gyro_pad_ptr = NULL;
    }
    g_gyro_pad_active = 0;
    g_gyro_logged = 0;
}

static void gyro_open_locked(void)
{
    /* Prefer player 1's gamepad gyro (DualSense / Switch Pro / etc.) if it has one. */
    if (g_sdl[0].pad && SDL_GamepadHasSensor(g_sdl[0].pad, SDL_SENSOR_GYRO)) {
        if (g_gyro_pad_ptr == g_sdl[0].pad && g_gyro_pad_active)
            return;
        gyro_close_locked();
        if (SDL_SetGamepadSensorEnabled(g_sdl[0].pad, SDL_SENSOR_GYRO, true)) {
            g_gyro_pad_ptr = g_sdl[0].pad;
            g_gyro_pad_active = 1;
            if (!g_gyro_logged) {
                fprintf(stderr, "[INPUT] gyro aim: using gamepad SDL_SENSOR_GYRO\n");
                g_gyro_logged = 1;
            }
            return;
        }
    }
    /* Otherwise open the handheld's built-in IMU via SDL_INIT_SENSOR. */
    if (g_gyro_sensor)
        return;
    if (g_gyro_sensor_init == 0) {
#ifndef _WIN32
        SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
#endif
        if (SDL_InitSubSystem(SDL_INIT_SENSOR)) {
            g_gyro_sensor_init = 1;
        } else {
            fprintf(stderr, "[INPUT] SDL3 sensor init failed: %s\n", SDL_GetError());
            g_gyro_sensor_init = -1;
            return;
        }
    }
    if (g_gyro_sensor_init < 0)
        return;
    {
        int n = 0, i;
        SDL_SensorID *ids = SDL_GetSensors(&n);
        SDL_SensorID pick = 0;
        for (i = 0; ids && i < n; i++) {
            if (SDL_GetSensorTypeForID(ids[i]) == SDL_SENSOR_GYRO) {
                const char *sname = SDL_GetSensorNameForID(ids[i]);
                if (!pick)
                    pick = ids[i];
                if (sname && SDL_strcasestr(sname, "non-wakeup")) {
                    pick = ids[i];
                    break;
                }
            }
        }
        SDL_free(ids);
        if (pick) {
            g_gyro_sensor = SDL_OpenSensor(pick);
            if (g_gyro_sensor && !g_gyro_logged) {
                const char *sname = SDL_GetSensorName(g_gyro_sensor);
                fprintf(stderr, "[INPUT] gyro aim: using IMU sensor '%s'\n",
                        sname ? sname : "(gyro)");
                g_gyro_logged = 1;
            }
        } else if (!g_gyro_logged) {
            fprintf(stderr, "[INPUT] gyro aim: no SDL_SENSOR_GYRO found on this device\n");
            g_gyro_logged = 1;
        }
    }
}

void recomp_pad_gyro_set_enabled(int on)
{
    int want = on ? 1 : 0;
    SDL_LockSpinlock(&g_lock);
    if (g_gyro_wanted == want) {
        if (want && !g_gyro_sensor && !g_gyro_pad_active)
            gyro_open_locked();
        SDL_UnlockSpinlock(&g_lock);
        return;
    }
    g_gyro_wanted = want;
    if (!want) {
        gyro_close_locked();
        fprintf(stderr, "[INPUT] gyro aim: disabled\n");
    } else {
        gyro_open_locked();
    }
    SDL_UnlockSpinlock(&g_lock);
}

int recomp_pad_gyro_read(float out_yaw_pitch[2])
{
    float raw[3] = { 0.0f, 0.0f, 0.0f };
    int ok = 0, from_pad = 0;

    if (!out_yaw_pitch)
        return 0;
    out_yaw_pitch[0] = 0.0f;
    out_yaw_pitch[1] = 0.0f;
    if (!g_gyro_wanted)
        return 0;

    SDL_LockSpinlock(&g_lock);
    if (g_gyro_pad_active && g_gyro_pad_ptr) {
        if (!SDL_GamepadConnected(g_gyro_pad_ptr)) {
            g_gyro_pad_ptr = NULL;
            g_gyro_pad_active = 0;
        } else if (SDL_GetGamepadSensorData(g_gyro_pad_ptr, SDL_SENSOR_GYRO, raw, 3)) {
            ok = 1;
            from_pad = 1;
        }
    }
    if (!ok && g_gyro_sensor) {
        SDL_UpdateSensors();
        if (SDL_GetSensorData(g_gyro_sensor, raw, 3))
            ok = 1;
    }
    SDL_UnlockSpinlock(&g_lock);

    if (!ok)
        return 0;

    if (from_pad) {
        /* SDL gamepad gyro standard: X=pitch up(+), Y=yaw left(+), Z=roll. */
        out_yaw_pitch[0] = -raw[1];
        out_yaw_pitch[1] =  raw[0];
    } else {
#if defined(__ANDROID__)
        /* Natural sensor frame on Android handhelds (RP5: ROTATION_90 landscape):
         * In ROTATION_90, turning right = -omega_x, pitching up = -omega_y.
         * Flip both in ROTATION_270 (seascape). */
        SDL_DisplayOrientation ori = SDL_GetCurrentDisplayOrientation(SDL_GetPrimaryDisplay());
        if (ori == SDL_ORIENTATION_LANDSCAPE_FLIPPED) {
            out_yaw_pitch[0] =  raw[0];
            out_yaw_pitch[1] =  raw[1];
        } else if (ori == SDL_ORIENTATION_PORTRAIT) {
            out_yaw_pitch[0] = -raw[1];
            out_yaw_pitch[1] =  raw[0];
        } else {
            out_yaw_pitch[0] = -raw[0];
            out_yaw_pitch[1] = -raw[1];
        }
#else
        out_yaw_pitch[0] = -raw[1];
        out_yaw_pitch[1] =  raw[0];
#endif
    }
    return 1;
}
