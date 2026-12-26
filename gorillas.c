/*
 * QBasic Gorillas - Native Linux (SDL2) & Windows XP/64 (pure Win32 GDI + waveOut)
 * Pixel-faithful recreation of Microsoft/IBM GORILLA.EXE (SCREEN 9, 640x350 EGA)
 *
 * Controls:
 *   Typing + Enter : Answer prompts / enter Angle and Velocity
 *   Backspace      : Delete character
 *   F2             : Toggle PC speaker sound on/off
 *   F10            : Toggle 4:3 CRT aspect ratio vs crisp 1:1 pixels
 *   F11            : Toggle fullscreen
 *   Esc            : Quit game
 */

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0501 /* Windows XP compatibility */
#endif
#include <windows.h>
#include <mmsystem.h>
#else
#include <SDL2/SDL.h>
#endif

#include <ctype.h>
#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "assets.h"

#define SCR_W 640
#define SCR_H 350
#define CELL_W 8
#define CELL_H 14
#define TEXT_COLS 80
#define TEXT_ROWS 25
#define BOTTOM_LINE 335
#define SUN_X 320
#define SUN_Y 25
#define GOR_W 28
#define GOR_H 29
#define PI 3.14159265358979323846

#define WINDOW_TITLE "QBasic Gorillas  [F2: Sound | F10: 4:3 CRT | F11: Fullscreen]"

/* Exact IBM EGA SCREEN 9 colors extracted from GORILLA.EXE screenshots (0xAARRGGBB) */
#define COL_BLACK   0xFF000000u
#define COL_SKY     0xFF0000A8u
#define COL_CYAN    0xFF00A8A8u
#define COL_RED     0xFFA80000u
#define COL_GRAY    0xFFA8A8A8u
#define COL_WIN_OFF 0xFF545454u
#define COL_WIN_ON  0xFFFCFC54u
#define COL_GORILLA 0xFFFCA854u
#define COL_EXPLODE 0xFFFC0054u
#define COL_WHITE   0xFFFCFCFCu
#define COL_YELLOW  0xFFFCFC54u

/* =========================================================================
 * Shared PC Speaker MML (QBasic PLAY) Audio Queue
 * ========================================================================= */
#define AUDIO_RATE 44100
#define MAX_NOTES 512

typedef struct {
    float freq;        /* 0 = rest */
    int total_samples; /* total note duration */
    int play_samples;  /* audible portion (staccato/legato) */
} Note;

static struct {
    bool enabled;
    bool ready;
    Note queue[MAX_NOTES];
    int head;
    int tail;
    int cur_pos;
    float phase;
#ifdef _WIN32
    CRITICAL_SECTION cs;
    HWAVEOUT hwo;
    HANDLE ev;
    HANDLE thread;
    volatile LONG stop_flag;
#else
    SDL_AudioDeviceID dev;
#endif
} g_audio;

static void render_audio_samples(int16_t *out, int samples) {
    for (int i = 0; i < samples; i++) {
        if (!g_audio.enabled || g_audio.head == g_audio.tail) {
            out[i] = 0;
            g_audio.cur_pos = 0;
            continue;
        }
        Note *n = &g_audio.queue[g_audio.head];
        if (g_audio.cur_pos < n->play_samples && n->freq > 0.0f) {
            float inc = n->freq / (float)AUDIO_RATE;
            g_audio.phase += inc;
            if (g_audio.phase >= 1.0f) g_audio.phase -= 1.0f;
            out[i] = (g_audio.phase < 0.5f) ? 4800 : -4800;
        } else {
            out[i] = 0;
        }
        g_audio.cur_pos++;
        if (g_audio.cur_pos >= n->total_samples) {
            g_audio.cur_pos = 0;
            g_audio.head = (g_audio.head + 1) % MAX_NOTES;
        }
    }
}

static void audio_lock(void) {
#ifdef _WIN32
    if (g_audio.ready) EnterCriticalSection(&g_audio.cs);
#else
    if (g_audio.dev) SDL_LockAudioDevice(g_audio.dev);
#endif
}

static void audio_unlock(void) {
#ifdef _WIN32
    if (g_audio.ready) LeaveCriticalSection(&g_audio.cs);
#else
    if (g_audio.dev) SDL_UnlockAudioDevice(g_audio.dev);
#endif
}

#ifdef _WIN32
#define WIN_AUDIO_BUFS 3
#define WIN_AUDIO_SAMPLES 1024

static DWORD WINAPI win_audio_thread(LPVOID param) {
    (void)param;
    WAVEHDR hdrs[WIN_AUDIO_BUFS];
    int16_t bufs[WIN_AUDIO_BUFS][WIN_AUDIO_SAMPLES];
    memset(hdrs, 0, sizeof(hdrs));

    for (int i = 0; i < WIN_AUDIO_BUFS; i++) {
        memset(bufs[i], 0, sizeof(bufs[i]));
        hdrs[i].lpData = (LPSTR)bufs[i];
        hdrs[i].dwBufferLength = sizeof(bufs[i]);
        waveOutPrepareHeader(g_audio.hwo, &hdrs[i], sizeof(WAVEHDR));
        waveOutWrite(g_audio.hwo, &hdrs[i], sizeof(WAVEHDR));
    }

    while (!InterlockedCompareExchange(&g_audio.stop_flag, 0, 0)) {
        WaitForSingleObject(g_audio.ev, 40);
        for (int i = 0; i < WIN_AUDIO_BUFS; i++) {
            if (hdrs[i].dwFlags & WHDR_DONE) {
                EnterCriticalSection(&g_audio.cs);
                render_audio_samples(bufs[i], WIN_AUDIO_SAMPLES);
                LeaveCriticalSection(&g_audio.cs);
                waveOutWrite(g_audio.hwo, &hdrs[i], sizeof(WAVEHDR));
            }
        }
    }

    waveOutReset(g_audio.hwo);
    for (int i = 0; i < WIN_AUDIO_BUFS; i++) {
        waveOutUnprepareHeader(g_audio.hwo, &hdrs[i], sizeof(WAVEHDR));
    }
    return 0;
}

static void audio_init(bool muted) {
    memset(&g_audio, 0, sizeof(g_audio));
    g_audio.enabled = !muted;
    InitializeCriticalSection(&g_audio.cs);
    g_audio.ev = CreateEventA(NULL, FALSE, FALSE, NULL);
    WAVEFORMATEX wfx;
    memset(&wfx, 0, sizeof(wfx));
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = 1;
    wfx.nSamplesPerSec = AUDIO_RATE;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = 2;
    wfx.nAvgBytesPerSec = AUDIO_RATE * 2;
    if (waveOutOpen(&g_audio.hwo, WAVE_MAPPER, &wfx, (DWORD_PTR)g_audio.ev, 0, CALLBACK_EVENT) == MMSYSERR_NOERROR) {
        g_audio.ready = true;
        g_audio.thread = CreateThread(NULL, 0, win_audio_thread, NULL, 0, NULL);
    } else {
        g_audio.enabled = false;
        if (g_audio.ev) { CloseHandle(g_audio.ev); g_audio.ev = NULL; }
        DeleteCriticalSection(&g_audio.cs);
    }
}

static void audio_shutdown(void) {
    if (g_audio.ready) {
        InterlockedExchange(&g_audio.stop_flag, 1);
        if (g_audio.ev) SetEvent(g_audio.ev);
        if (g_audio.thread) {
            WaitForSingleObject(g_audio.thread, 2000);
            CloseHandle(g_audio.thread);
            g_audio.thread = NULL;
        }
        waveOutClose(g_audio.hwo);
        g_audio.hwo = NULL;
        if (g_audio.ev) { CloseHandle(g_audio.ev); g_audio.ev = NULL; }
        DeleteCriticalSection(&g_audio.cs);
        g_audio.ready = false;
    }
}
#else
static void sdl_audio_callback(void *userdata, Uint8 *stream, int len) {
    (void)userdata;
    render_audio_samples((int16_t *)stream, len / (int)sizeof(int16_t));
}

static void audio_init(bool muted) {
    memset(&g_audio, 0, sizeof(g_audio));
    g_audio.enabled = !muted;
    SDL_AudioSpec want, have;
    SDL_zero(want);
    want.freq = AUDIO_RATE;
    want.format = AUDIO_S16SYS;
    want.channels = 1;
    want.samples = 1024;
    want.callback = sdl_audio_callback;
    g_audio.dev = SDL_OpenAudioDevice(NULL, 0, &want, &have, 0);
    if (g_audio.dev != 0) {
        g_audio.ready = true;
        SDL_PauseAudioDevice(g_audio.dev, 0);
    } else {
        g_audio.enabled = false;
    }
}

static void audio_shutdown(void) {
    if (g_audio.dev != 0) {
        SDL_CloseAudioDevice(g_audio.dev);
        g_audio.dev = 0;
        g_audio.ready = false;
    }
}
#endif

static void audio_clear(void) {
    if (!g_audio.ready) return;
    audio_lock();
    g_audio.head = g_audio.tail = g_audio.cur_pos = 0;
    audio_unlock();
}

static void queue_note(float freq, double seconds, double gate) {
    int total = (int)(seconds * AUDIO_RATE);
    if (total < 1) total = 1;
    int play = (int)(total * gate);
    int next = (g_audio.tail + 1) % MAX_NOTES;
    if (next == g_audio.head) return; /* full */
    g_audio.queue[g_audio.tail].freq = freq;
    g_audio.queue[g_audio.tail].total_samples = total;
    g_audio.queue[g_audio.tail].play_samples = play;
    g_audio.tail = next;
}

static int parse_int(const char **p, int def) {
    if (!isdigit((unsigned char)**p)) return def;
    int v = 0;
    while (isdigit((unsigned char)**p)) {
        v = v * 10 + (**p - '0');
        (*p)++;
    }
    return v;
}

/* Parse QBasic PLAY MML strings directly from GORILLA.EXE */
static void play_mml(const char *mml, bool append) {
    if (!g_audio.ready || !g_audio.enabled) return;

    int tempo = 120;
    int octave = 4;
    int length = 4;
    double gate = 7.0 / 8.0;

    static const int note_semi[7] = { 9, 11, 0, 2, 4, 5, 7 }; /* A..G */

    audio_lock();
    if (!append) {
        g_audio.head = g_audio.tail = g_audio.cur_pos = 0;
    }

    const char *p = mml;
    while (*p) {
        char c = (char)toupper((unsigned char)*p++);
        if (c == ' ' || c == '\t') continue;
        if (c == 'M') {
            char m = (char)toupper((unsigned char)*p);
            if (m == 'B' || m == 'F') p++;
            else if (m == 'N') { gate = 7.0 / 8.0; p++; }
            else if (m == 'L') { gate = 1.0; p++; }
            else if (m == 'S') { gate = 3.0 / 4.0; p++; }
            continue;
        }
        if (c == 'T') {
            tempo = parse_int(&p, 120);
            if (tempo < 32) tempo = 32;
            if (tempo > 255) tempo = 255;
            continue;
        }
        if (c == 'O') {
            octave = parse_int(&p, 4);
            if (octave < 0) octave = 0;
            if (octave > 6) octave = 6;
            continue;
        }
        if (c == '>') { if (octave < 6) octave++; continue; }
        if (c == '<') { if (octave > 0) octave--; continue; }
        if (c == 'L') {
            length = parse_int(&p, 4);
            if (length < 1) length = 1;
            if (length > 64) length = 64;
            continue;
        }
        if (c == 'P') {
            int l = parse_int(&p, length);
            if (l < 1) l = 1;
            double sec = (240.0 / (double)tempo) / (double)l;
            while (*p == '.') { sec *= 1.5; p++; }
            queue_note(0.0f, sec, 0.0);
            continue;
        }
        if (c == 'N') {
            int n = parse_int(&p, 0);
            double sec = (240.0 / (double)tempo) / (double)length;
            while (*p == '.') { sec *= 1.5; p++; }
            if (n == 0) {
                queue_note(0.0f, sec, 0.0);
            } else {
                float freq = (float)(440.0 * pow(2.0, (n - 46) / 12.0));
                queue_note(freq, sec, gate);
            }
            continue;
        }
        if (c >= 'A' && c <= 'G') {
            int semi = note_semi[c - 'A'];
            if (*p == '+' || *p == '#') { semi++; p++; }
            else if (*p == '-') { semi--; p++; }
            int l = parse_int(&p, length);
            if (l < 1) l = 1;
            double sec = (240.0 / (double)tempo) / (double)l;
            while (*p == '.') { sec *= 1.5; p++; }
            int midi = (octave + 1) * 12 + semi + 12;
            float freq = (float)(440.0 * pow(2.0, (midi - 69) / 12.0));
            queue_note(freq, sec, gate);
            continue;
        }
    }
    audio_unlock();
}

/* =========================================================================
 * Graphics / Framebuffer (640x350 EGA SCREEN 9) & Platform Abstraction
 * ========================================================================= */
static uint32_t g_fb[SCR_W * SCR_H];      /* Displayed framebuffer */
static uint32_t g_terrain[SCR_W * SCR_H]; /* Offscreen scene for banana restore */
static bool g_aspect_43 = false;
static bool g_fullscreen = false;
static bool g_headless = false;
static bool g_quit = false;

typedef enum {
    EV_NONE = 0,
    EV_QUIT,
    EV_KEY_ESC,
    EV_KEY_ENTER,
    EV_KEY_BACKSPACE,
    EV_KEY_OTHER,
    EV_CHAR
} PlatEventType;

typedef struct {
    PlatEventType type;
    char ch;
} PlatEvent;

#ifdef _WIN32
static HWND g_hwnd = NULL;
static BITMAPINFO g_bmi;
static RECT g_saved_rect;
static DWORD g_saved_style = 0;

#define EV_QUEUE_SZ 64
static PlatEvent g_ev_q[EV_QUEUE_SZ];
static int g_ev_head = 0, g_ev_tail = 0;

static void push_ev(PlatEventType type, char ch) {
    int next = (g_ev_tail + 1) % EV_QUEUE_SZ;
    if (next == g_ev_head) return;
    g_ev_q[g_ev_tail].type = type;
    g_ev_q[g_ev_tail].ch = ch;
    g_ev_tail = next;
}

static void win_present_dc(HDC hdc) {
    if (!g_hwnd) return;
    RECT rc;
    GetClientRect(g_hwnd, &rc);
    int ww = rc.right - rc.left;
    int wh = rc.bottom - rc.top;
    if (ww <= 0 || wh <= 0) return;

    double target_aspect = g_aspect_43 ? (4.0 / 3.0) : ((double)SCR_W / (double)SCR_H);
    double win_aspect = (double)ww / (double)wh;
    int dw, dh, dx, dy;
    if (win_aspect > target_aspect) {
        dh = wh;
        dw = (int)lround(wh * target_aspect);
        dx = (ww - dw) / 2;
        dy = 0;
    } else {
        dw = ww;
        dh = (int)lround(ww / target_aspect);
        dx = 0;
        dy = (wh - dh) / 2;
    }

    HBRUSH black = (HBRUSH)GetStockObject(BLACK_BRUSH);
    if (dx > 0) {
        RECT r1 = { 0, 0, dx, wh };
        RECT r2 = { dx + dw, 0, ww, wh };
        FillRect(hdc, &r1, black);
        FillRect(hdc, &r2, black);
    }
    if (dy > 0) {
        RECT r1 = { 0, 0, ww, dy };
        RECT r2 = { 0, dy + dh, ww, wh };
        FillRect(hdc, &r1, black);
        FillRect(hdc, &r2, black);
    }

    SetStretchBltMode(hdc, COLORONCOLOR);
    StretchDIBits(hdc, dx, dy, dw, dh, 0, 0, SCR_W, SCR_H,
                  g_fb, &g_bmi, DIB_RGB_COLORS, SRCCOPY);
}

static void toggle_aspect_43(void) {
    g_aspect_43 = !g_aspect_43;
    if (g_hwnd && !g_fullscreen) {
        RECT r = { 0, 0, g_aspect_43 ? 960 : 1280, g_aspect_43 ? 720 : 700 };
        DWORD style = (DWORD)GetWindowLongA(g_hwnd, GWL_STYLE);
        AdjustWindowRect(&r, style, FALSE);
        SetWindowPos(g_hwnd, NULL, 0, 0, r.right - r.left, r.bottom - r.top,
                     SWP_NOMOVE | SWP_NOZORDER);
    }
    InvalidateRect(g_hwnd, NULL, FALSE);
}

static void toggle_fullscreen(void) {
    if (!g_hwnd) return;
    if (!g_fullscreen) {
        g_saved_style = (DWORD)GetWindowLongA(g_hwnd, GWL_STYLE);
        GetWindowRect(g_hwnd, &g_saved_rect);
        MONITORINFO mi;
        mi.cbSize = sizeof(mi);
        HMONITOR mon = MonitorFromWindow(g_hwnd, MONITOR_DEFAULTTOPRIMARY);
        if (GetMonitorInfoA(mon, &mi)) {
            SetWindowLongA(g_hwnd, GWL_STYLE, (LONG)(g_saved_style & ~(WS_OVERLAPPEDWINDOW)));
            SetWindowPos(g_hwnd, HWND_TOP,
                         mi.rcMonitor.left, mi.rcMonitor.top,
                         mi.rcMonitor.right - mi.rcMonitor.left,
                         mi.rcMonitor.bottom - mi.rcMonitor.top,
                         SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
            g_fullscreen = true;
        }
    } else {
        SetWindowLongA(g_hwnd, GWL_STYLE, (LONG)g_saved_style);
        SetWindowPos(g_hwnd, NULL,
                     g_saved_rect.left, g_saved_rect.top,
                     g_saved_rect.right - g_saved_rect.left,
                     g_saved_rect.bottom - g_saved_rect.top,
                     SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
        g_fullscreen = false;
    }
}

static LRESULT CALLBACK win_wndproc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CLOSE:
        case WM_DESTROY:
            push_ev(EV_QUIT, 0);
            if (msg == WM_DESTROY) PostQuitMessage(0);
            return 0;
        case WM_ERASEBKGND:
            return 1;
        case WM_PAINT: {
            PAINTSTRUCT ps;
            HDC hdc = BeginPaint(hwnd, &ps);
            win_present_dc(hdc);
            EndPaint(hwnd, &ps);
            return 0;
        }
        case WM_SYSKEYDOWN:
            if (wp == VK_F10) { toggle_aspect_43(); return 0; }
            break;
        case WM_KEYDOWN:
            if (wp == VK_F2) {
                g_audio.enabled = !g_audio.enabled;
                if (!g_audio.enabled) audio_clear();
                return 0;
            }
            if (wp == VK_F10) { toggle_aspect_43(); return 0; }
            if (wp == VK_F11) { toggle_fullscreen(); return 0; }
            if (wp == VK_ESCAPE) { push_ev(EV_KEY_ESC, 0); return 0; }
            if (wp == VK_RETURN) { push_ev(EV_KEY_ENTER, 0); return 0; }
            if (wp == VK_BACK) { push_ev(EV_KEY_BACKSPACE, 0); return 0; }
            if (wp == VK_SHIFT || wp == VK_CONTROL || wp == VK_MENU) return 0;
            push_ev(EV_KEY_OTHER, 0);
            return 0;
        case WM_CHAR:
            if (wp >= 32 && wp <= 126) {
                push_ev(EV_CHAR, (char)wp);
            }
            return 0;
    }
    return DefWindowProcA(hwnd, msg, wp, lp);
}

static uint32_t plat_ticks(void) { return (uint32_t)GetTickCount(); }
static void plat_delay(int ms) { Sleep((DWORD)ms); }

static void present(void) {
    if (g_headless || !g_hwnd) return;
    HDC hdc = GetDC(g_hwnd);
    if (hdc) {
        win_present_dc(hdc);
        ReleaseDC(g_hwnd, hdc);
    }
}

static PlatEvent plat_poll_event(void) {
    MSG msg;
    while (PeekMessageA(&msg, NULL, 0, 0, PM_REMOVE)) {
        if (msg.message == WM_QUIT) {
            push_ev(EV_QUIT, 0);
            break;
        }
        TranslateMessage(&msg);
        DispatchMessageA(&msg);
    }
    if (g_ev_head == g_ev_tail) {
        PlatEvent e = { EV_NONE, 0 };
        return e;
    }
    PlatEvent e = g_ev_q[g_ev_head];
    g_ev_head = (g_ev_head + 1) % EV_QUEUE_SZ;
    return e;
}

static bool plat_init(bool muted) {
    if (g_headless) return true;
    memset(&g_bmi, 0, sizeof(g_bmi));
    g_bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    g_bmi.bmiHeader.biWidth = SCR_W;
    g_bmi.bmiHeader.biHeight = -SCR_H; /* top-down DIB */
    g_bmi.bmiHeader.biPlanes = 1;
    g_bmi.bmiHeader.biBitCount = 32;
    g_bmi.bmiHeader.biCompression = BI_RGB;

    HINSTANCE hinst = GetModuleHandleA(NULL);
    WNDCLASSA wc;
    memset(&wc, 0, sizeof(wc));
    wc.lpfnWndProc = win_wndproc;
    wc.hInstance = hinst;
    wc.hCursor = LoadCursorA(NULL, IDC_ARROW);
    wc.lpszClassName = "QBasicGorillasWnd";
    wc.style = CS_HREDRAW | CS_VREDRAW;
    RegisterClassA(&wc);

    RECT r = { 0, 0, g_aspect_43 ? 960 : 1280, g_aspect_43 ? 720 : 700 };
    DWORD style = WS_OVERLAPPEDWINDOW;
    AdjustWindowRect(&r, style, FALSE);
    g_hwnd = CreateWindowExA(
        0, "QBasicGorillasWnd", WINDOW_TITLE, style,
        CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top,
        NULL, NULL, hinst, NULL);
    if (!g_hwnd) return false;
    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);
    audio_init(muted);
    return true;
}

static void plat_shutdown(void) {
    audio_shutdown();
    if (g_hwnd) {
        DestroyWindow(g_hwnd);
        g_hwnd = NULL;
    }
}

#else /* Linux SDL2 backend */

static SDL_Window *g_win = NULL;
static SDL_Renderer *g_ren = NULL;
static SDL_Texture *g_tex = NULL;

static uint32_t plat_ticks(void) { return SDL_GetTicks(); }
static void plat_delay(int ms) { SDL_Delay((Uint32)ms); }

static void present(void) {
    if (g_headless || !g_ren || !g_tex) return;
    SDL_UpdateTexture(g_tex, NULL, g_fb, SCR_W * (int)sizeof(uint32_t));
    SDL_SetRenderDrawColor(g_ren, 0, 0, 0, 255);
    SDL_RenderClear(g_ren);

    int ww, wh;
    SDL_GetRendererOutputSize(g_ren, &ww, &wh);
    double target_aspect = g_aspect_43 ? (4.0 / 3.0) : ((double)SCR_W / (double)SCR_H);
    double win_aspect = (double)ww / (double)wh;
    SDL_Rect dst;
    if (win_aspect > target_aspect) {
        dst.h = wh;
        dst.w = (int)lround(wh * target_aspect);
        dst.x = (ww - dst.w) / 2;
        dst.y = 0;
    } else {
        dst.w = ww;
        dst.h = (int)lround(ww / target_aspect);
        dst.x = 0;
        dst.y = (wh - dst.h) / 2;
    }
    SDL_RenderCopy(g_ren, g_tex, NULL, &dst);
    SDL_RenderPresent(g_ren);
}

static void handle_global_key(SDL_Keycode key) {
    if (key == SDLK_F2) {
        g_audio.enabled = !g_audio.enabled;
        if (!g_audio.enabled) audio_clear();
    } else if (key == SDLK_F10) {
        g_aspect_43 = !g_aspect_43;
        if (g_win && !g_fullscreen) {
            SDL_SetWindowSize(g_win, g_aspect_43 ? 960 : 1280, g_aspect_43 ? 720 : 700);
        }
        present();
    } else if (key == SDLK_F11) {
        g_fullscreen = !g_fullscreen;
        if (g_win) {
            SDL_SetWindowFullscreen(g_win, g_fullscreen ? SDL_WINDOW_FULLSCREEN_DESKTOP : 0);
        }
    }
}

/* Pending text chars from a single SDL_TEXTINPUT event */
static char g_sdl_text[32];
static int g_sdl_text_pos = 0;
static int g_sdl_text_len = 0;

static PlatEvent plat_poll_event(void) {
    if (g_sdl_text_pos < g_sdl_text_len) {
        PlatEvent e = { EV_CHAR, g_sdl_text[g_sdl_text_pos++] };
        return e;
    }
    SDL_Event ev;
    while (SDL_PollEvent(&ev)) {
        if (ev.type == SDL_QUIT) {
            PlatEvent e = { EV_QUIT, 0 };
            return e;
        }
        if (ev.type == SDL_KEYDOWN) {
            SDL_Keycode k = ev.key.keysym.sym;
            if (k == SDLK_F2 || k == SDLK_F10 || k == SDLK_F11) {
                handle_global_key(k);
                continue;
            }
            if (k == SDLK_LSHIFT || k == SDLK_RSHIFT ||
                k == SDLK_LCTRL || k == SDLK_RCTRL ||
                k == SDLK_LALT || k == SDLK_RALT) continue;
            if (k == SDLK_ESCAPE) { PlatEvent e = { EV_KEY_ESC, 0 }; return e; }
            if (k == SDLK_RETURN || k == SDLK_KP_ENTER) { PlatEvent e = { EV_KEY_ENTER, 0 }; return e; }
            if (k == SDLK_BACKSPACE) { PlatEvent e = { EV_KEY_BACKSPACE, 0 }; return e; }
            PlatEvent e = { EV_KEY_OTHER, 0 };
            return e;
        }
        if (ev.type == SDL_TEXTINPUT) {
            int n = 0;
            for (const char *s = ev.text.text; *s && n < (int)sizeof(g_sdl_text); s++) {
                unsigned char ch = (unsigned char)*s;
                if (ch >= 32 && ch <= 126) g_sdl_text[n++] = (char)ch;
            }
            if (n > 0) {
                g_sdl_text_len = n;
                g_sdl_text_pos = 1;
                PlatEvent e = { EV_CHAR, g_sdl_text[0] };
                return e;
            }
        }
    }
    PlatEvent none = { EV_NONE, 0 };
    return none;
}

static bool plat_init(bool muted) {
    Uint32 init_flags = g_headless ? SDL_INIT_EVENTS : (SDL_INIT_VIDEO | SDL_INIT_AUDIO);
    if (SDL_Init(init_flags) != 0) {
        fprintf(stderr, "SDL_Init failed: %s\n", SDL_GetError());
        return false;
    }
    if (g_headless) return true;

    SDL_SetHint(SDL_HINT_RENDER_SCALE_QUALITY, "nearest");
    int win_w = g_aspect_43 ? 960 : 1280;
    int win_h = g_aspect_43 ? 720 : 700;
    g_win = SDL_CreateWindow(WINDOW_TITLE,
                             SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                             win_w, win_h, SDL_WINDOW_RESIZABLE);
    if (!g_win) {
        fprintf(stderr, "SDL_CreateWindow failed: %s\n", SDL_GetError());
        SDL_Quit();
        return false;
    }
    g_ren = SDL_CreateRenderer(g_win, -1, SDL_RENDERER_ACCELERATED | SDL_RENDERER_PRESENTVSYNC);
    if (!g_ren) g_ren = SDL_CreateRenderer(g_win, -1, SDL_RENDERER_SOFTWARE);
    g_tex = SDL_CreateTexture(g_ren, SDL_PIXELFORMAT_ARGB8888, SDL_TEXTUREACCESS_STREAMING, SCR_W, SCR_H);
    SDL_StartTextInput();
    audio_init(muted);
    return true;
}

static void plat_shutdown(void) {
    audio_shutdown();
    if (g_tex) SDL_DestroyTexture(g_tex);
    if (g_ren) SDL_DestroyRenderer(g_ren);
    if (g_win) SDL_DestroyWindow(g_win);
    SDL_Quit();
}
#endif

/* Portable 24-bit BMP writer (works identically on Linux, Win32, Win64) */
static void save_bmp(const char *path) {
    FILE *f = fopen(path, "wb");
    if (!f) return;
    int row_stride = SCR_W * 3;
    int pad = (4 - (row_stride % 4)) % 4;
    uint32_t img_sz = (uint32_t)((row_stride + pad) * SCR_H);
    uint32_t file_sz = 54u + img_sz;

    uint8_t hdr[54];
    memset(hdr, 0, sizeof(hdr));
    hdr[0] = 'B'; hdr[1] = 'M';
    hdr[2] = (uint8_t)(file_sz);
    hdr[3] = (uint8_t)(file_sz >> 8);
    hdr[4] = (uint8_t)(file_sz >> 16);
    hdr[5] = (uint8_t)(file_sz >> 24);
    hdr[10] = 54;
    hdr[14] = 40;
    hdr[18] = (uint8_t)(SCR_W);
    hdr[19] = (uint8_t)(SCR_W >> 8);
    hdr[22] = (uint8_t)(SCR_H);
    hdr[23] = (uint8_t)(SCR_H >> 8);
    hdr[26] = 1;
    hdr[28] = 24;
    hdr[34] = (uint8_t)(img_sz);
    hdr[35] = (uint8_t)(img_sz >> 8);
    hdr[36] = (uint8_t)(img_sz >> 16);
    hdr[37] = (uint8_t)(img_sz >> 24);
    fwrite(hdr, 1, 54, f);

    uint8_t padb[3] = { 0, 0, 0 };
    for (int y = SCR_H - 1; y >= 0; y--) {
        for (int x = 0; x < SCR_W; x++) {
            uint32_t c = g_fb[y * SCR_W + x];
            uint8_t bgr[3] = { (uint8_t)(c & 0xFF), (uint8_t)((c >> 8) & 0xFF), (uint8_t)((c >> 16) & 0xFF) };
            fwrite(bgr, 1, 3, f);
        }
        if (pad) fwrite(padb, 1, (size_t)pad, f);
    }
    fclose(f);
}

/* =========================================================================
 * Low-level 640x350 EGA Drawing Primitives
 * ========================================================================= */
static inline void put_px(uint32_t *buf, int x, int y, uint32_t col) {
    if ((unsigned)x < SCR_W && (unsigned)y < SCR_H) {
        buf[y * SCR_W + x] = col;
    }
}

static inline uint32_t get_px(const uint32_t *buf, int x, int y) {
    if ((unsigned)x < SCR_W && (unsigned)y < SCR_H) {
        return buf[y * SCR_W + x];
    }
    return COL_SKY;
}

static void fb_clear(uint32_t col) {
    for (int i = 0; i < SCR_W * SCR_H; i++) g_fb[i] = col;
}

static void fb_fill_rect(uint32_t *buf, int x0, int y0, int x1, int y1, uint32_t col) {
    if (x0 > x1) { int t = x0; x0 = x1; x1 = t; }
    if (y0 > y1) { int t = y0; y0 = y1; y1 = t; }
    if (x0 < 0) x0 = 0;
    if (y0 < 0) y0 = 0;
    if (x1 >= SCR_W) x1 = SCR_W - 1;
    if (y1 >= SCR_H) y1 = SCR_H - 1;
    for (int y = y0; y <= y1; y++) {
        uint32_t *row = &buf[y * SCR_W];
        for (int x = x0; x <= x1; x++) row[x] = col;
    }
}

static void fb_line(uint32_t *buf, int x0, int y0, int x1, int y1, uint32_t col) {
    int dx = abs(x1 - x0), sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0), sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        put_px(buf, x0, y0, col);
        if (x0 == x1 && y0 == y1) break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

/* Midpoint ellipse outline matching QBasic's classic moire CIRCLE rings */
static void fb_ellipse(uint32_t *buf, int cx, int cy, int rx, int ry, uint32_t col) {
    if (rx <= 0 && ry <= 0) { put_px(buf, cx, cy, col); return; }
    if (ry <= 0) { fb_line(buf, cx - rx, cy, cx + rx, cy, col); return; }
    if (rx <= 0) { fb_line(buf, cx, cy - ry, cx, cy + ry, col); return; }

    int x = 0, y = ry;
    long long rx2 = (long long)rx * rx;
    long long ry2 = (long long)ry * ry;
    long long two_rx2 = 2 * rx2;
    long long two_ry2 = 2 * ry2;
    long long px = 0;
    long long py = two_rx2 * y;

    long long p = llround((double)ry2 - (double)rx2 * y + 0.25 * (double)rx2);
    while (px < py) {
        put_px(buf, cx + x, cy + y, col);
        put_px(buf, cx - x, cy + y, col);
        put_px(buf, cx + x, cy - y, col);
        put_px(buf, cx - x, cy - y, col);
        x++;
        px += two_ry2;
        if (p < 0) {
            p += ry2 + px;
        } else {
            y--;
            py -= two_rx2;
            p += ry2 + px - py;
        }
    }

    p = llround((double)ry2 * (x + 0.5) * (x + 0.5) + (double)rx2 * (y - 1) * (y - 1) - (double)rx2 * (double)ry2);
    while (y >= 0) {
        put_px(buf, cx + x, cy + y, col);
        put_px(buf, cx - x, cy + y, col);
        put_px(buf, cx + x, cy - y, col);
        put_px(buf, cx - x, cy - y, col);
        y--;
        py -= two_rx2;
        if (p > 0) {
            p += rx2 - py;
        } else {
            x++;
            px += two_ry2;
            p += rx2 - py + px;
        }
    }
}

static void fb_fill_ellipse(uint32_t *buf, int cx, int cy, int rx, int ry, uint32_t col) {
    for (int y = -ry; y <= ry; y++) {
        double ny = (ry > 0) ? ((double)y / (double)ry) : 0.0;
        double s = 1.0 - ny * ny;
        if (s < 0.0) continue;
        int hw = (int)lround(rx * sqrt(s));
        for (int x = -hw; x <= hw; x++) {
            put_px(buf, cx + x, cy + y, col);
        }
    }
}

static void draw_char(uint32_t *buf, int col, int row, char ch, uint32_t fg, uint32_t bg, bool draw_bg) {
    unsigned char uc = (unsigned char)ch;
    if (uc >= 128) uc = '?';
    int px = col * CELL_W;
    int py = row * CELL_H;
    for (int y = 0; y < CELL_H; y++) {
        uint8_t bits = EGA_FONT_8X14[uc][y];
        for (int x = 0; x < CELL_W; x++) {
            if ((bits >> (7 - x)) & 1) {
                put_px(buf, px + x, py + y, fg);
            } else if (draw_bg) {
                put_px(buf, px + x, py + y, bg);
            }
        }
    }
}

static void draw_text(int col, int row, const char *s, uint32_t fg, uint32_t bg, bool draw_bg) {
    int c = col;
    while (*s && c < TEXT_COLS) {
        draw_char(g_fb, c, row, *s, fg, bg, draw_bg);
        s++;
        c++;
    }
}

static void draw_text_center(int row, const char *s, uint32_t fg, uint32_t bg, bool draw_bg) {
    int len = (int)strlen(s);
    int col = (TEXT_COLS - len) / 2;
    if (col < 0) col = 0;
    draw_text(col, row, s, fg, bg, draw_bg);
}

/* =========================================================================
 * Input Helpers
 * ========================================================================= */
static bool pump_events_delay(int ms) {
    if (g_headless) return !g_quit;
    uint32_t end = plat_ticks() + (uint32_t)ms;
    for (;;) {
        PlatEvent e;
        while ((e = plat_poll_event()).type != EV_NONE) {
            if (e.type == EV_QUIT || e.type == EV_KEY_ESC) {
                g_quit = true;
                return false;
            }
        }
        if ((int)(end - plat_ticks()) <= 0) break;
        plat_delay(4);
    }
    return !g_quit;
}

static bool wait_any_key(void (*tick)(int frame)) {
    if (g_headless) return true;
    int frame = 0;
    uint32_t last = plat_ticks();
    for (;;) {
        PlatEvent e;
        while ((e = plat_poll_event()).type != EV_NONE) {
            if (e.type == EV_QUIT || e.type == EV_KEY_ESC) {
                g_quit = true;
                return false;
            }
            if (e.type == EV_KEY_ENTER || e.type == EV_KEY_BACKSPACE ||
                e.type == EV_KEY_OTHER || e.type == EV_CHAR) {
                return true;
            }
        }
        uint32_t now = plat_ticks();
        if (now - last >= 150) {
            last = now;
            if (tick) tick(frame++);
            present();
        }
        plat_delay(10);
    }
}

static bool read_line_dos(int col, int row, int max_len, uint32_t fg, uint32_t bg,
                          bool numeric_only, bool allow_dot, char *out, int out_sz) {
    char buf[64];
    int len = 0;
    buf[0] = '\0';
    uint32_t blink_start = plat_ticks();

    for (;;) {
        bool cursor_on = (((plat_ticks() - blink_start) / 260) % 2) == 0;
        for (int i = 0; i <= max_len; i++) {
            char ch = (i < len) ? buf[i] : ' ';
            if (i == len && cursor_on) ch = '_';
            draw_char(g_fb, col + i, row, ch, fg, bg, true);
        }
        present();

        PlatEvent e;
        while ((e = plat_poll_event()).type != EV_NONE) {
            if (e.type == EV_QUIT || e.type == EV_KEY_ESC) {
                g_quit = true;
                return false;
            }
            if (e.type == EV_KEY_ENTER) {
                draw_char(g_fb, col + len, row, ' ', fg, bg, true);
                present();
                size_t ncopy = (size_t)len;
                if (ncopy >= (size_t)out_sz) ncopy = (size_t)out_sz - 1;
                memcpy(out, buf, ncopy);
                out[ncopy] = '\0';
                return true;
            }
            if (e.type == EV_KEY_BACKSPACE && len > 0) {
                len--;
                buf[len] = '\0';
            }
            if (e.type == EV_CHAR && len < max_len) {
                unsigned char ch = (unsigned char)e.ch;
                if (ch < 32 || ch > 126) continue;
                if (numeric_only) {
                    if (!(isdigit(ch) || (allow_dot && ch == '.' && !strchr(buf, '.')))) continue;
                }
                buf[len++] = (char)ch;
                buf[len] = '\0';
            }
        }
        plat_delay(12);
    }
}

/* =========================================================================
 * Authentic Game Sprites & Drawing
 * ========================================================================= */
typedef enum {
    ARMS_DOWN = 0,
    ARMS_LEFT_UP = 1,
    ARMS_RIGHT_UP = 2,
    ARMS_BOTH_UP = 3
} GorillaPose;

static void draw_gorilla_buf(uint32_t *buf, int cx, int feet_y, GorillaPose pose) {
    const uint32_t *spr = GORILLA_ARMS_DOWN;
    if (pose == ARMS_LEFT_UP) spr = GORILLA_LEFT_UP;
    else if (pose == ARMS_RIGHT_UP) spr = GORILLA_RIGHT_UP;
    else if (pose == ARMS_BOTH_UP) spr = GORILLA_BOTH_UP;

    int ox = cx - GOR_W / 2;
    int oy = feet_y - GOR_H;
    for (int y = 0; y < GOR_H; y++) {
        uint32_t row = spr[y];
        for (int x = 0; x < GOR_W; x++) {
            if ((row >> (GOR_W - 1 - x)) & 1u) {
                put_px(buf, ox + x, oy + y, COL_GORILLA);
            }
        }
    }
}

static void erase_gorilla_box(uint32_t *buf, int cx, int feet_y) {
    fb_fill_rect(buf, cx - GOR_W / 2, feet_y - GOR_H, cx + GOR_W / 2, feet_y - 1, COL_SKY);
}

static void draw_sun(uint32_t *buf, bool shocked) {
    fb_fill_rect(buf, SUN_X - 21, SUN_Y - 16, SUN_X + 21, SUN_Y + 16, COL_SKY);
    int ox = SUN_X - 20;
    int oy = SUN_Y - 15;
    for (int y = 0; y < 31; y++) {
        uint64_t row = SUN_HAPPY_41X31[y];
        for (int x = 0; x < 41; x++) {
            if ((row >> (40 - x)) & 1ULL) {
                put_px(buf, ox + x, oy + y, COL_YELLOW);
            }
        }
    }
    if (shocked) {
        fb_fill_ellipse(buf, SUN_X, SUN_Y + 4, 9, 5, COL_YELLOW);
        fb_fill_ellipse(buf, SUN_X, SUN_Y + 5, 3, 2, COL_SKY);
    }
}

static void draw_banana(uint32_t *buf, int x, int y, int dir) {
    int w, h;
    const uint16_t *rows;
    switch (dir & 3) {
        case 0: w = BANANA_LEFT_W;  h = BANANA_LEFT_H;  rows = BANANA_LEFT;  break;
        case 1: w = BANANA_UP_W;    h = BANANA_UP_H;    rows = BANANA_UP;    break;
        case 2: w = BANANA_DOWN_W;  h = BANANA_DOWN_H;  rows = BANANA_DOWN;  break;
        default: w = BANANA_RIGHT_W; h = BANANA_RIGHT_H; rows = BANANA_RIGHT; break;
    }
    int ox = x - w / 2;
    int oy = y - h / 2;
    for (int r = 0; r < h; r++) {
        for (int c = 0; c < w; c++) {
            if ((rows[r] >> (w - 1 - c)) & 1) {
                put_px(buf, ox + c, oy + r, COL_YELLOW);
            }
        }
    }
}

/* =========================================================================
 * Sparkle Pause Border (Intro & Game Over screens)
 * ========================================================================= */
static void draw_sparkle_frame(int phase) {
    char star_row[TEXT_COLS + 1];
    memset(star_row, ' ', TEXT_COLS);
    star_row[TEXT_COLS] = '\0';
    for (int c = phase % 5; c < TEXT_COLS; c += 5) {
        star_row[c] = '*';
    }
    draw_text(0, 0, star_row, COL_RED, COL_BLACK, true);
    draw_text(0, TEXT_ROWS - 1, star_row, COL_RED, COL_BLACK, true);

    for (int r = 1; r < TEXT_ROWS - 1; r++) {
        char ch = ((r + phase) % 5 == 0) ? '*' : ' ';
        draw_char(g_fb, 0, r, ch, COL_RED, COL_BLACK, true);
        draw_char(g_fb, TEXT_COLS - 1, r, ch, COL_RED, COL_BLACK, true);
    }
}

static void sparkle_tick(int frame) {
    draw_sparkle_frame(frame);
}

/* =========================================================================
 * Game State & Logic
 * ========================================================================= */
typedef struct {
    char p1_name[12];
    char p2_name[12];
    int total_points;
    double gravity;
    int score[2];
    int wind;
    int gor_x[2];
    int gor_y[2];
    int num_buildings;
    int b_x[32];
    int b_top[32];
    int b_w[32];
    bool sun_hit;
} GameState;

static void show_intro(void) {
    fb_clear(COL_BLACK);
    draw_sparkle_frame(0);
    draw_text_center(3,  "Q B a s i c    G O R I L L A S", COL_WHITE, COL_BLACK, true);
    draw_text_center(5,  "Copyright (C) IBM Corporation 1991", COL_GRAY, COL_BLACK, true);
    draw_text_center(7,  "Your mission is to hit your opponent with the exploding", COL_GRAY, COL_BLACK, true);
    draw_text_center(8,  "banana by varying the angle and power of your throw, taking", COL_GRAY, COL_BLACK, true);
    draw_text_center(9,  "into account wind speed, gravity, and the city skyline.", COL_GRAY, COL_BLACK, true);
    draw_text_center(10, "The wind speed is shown by a directional arrow at the bottom", COL_GRAY, COL_BLACK, true);
    draw_text_center(11, "of the playing field, its length relative to its strength.", COL_GRAY, COL_BLACK, true);
    draw_text_center(22, "Press any key to continue", COL_WHITE, COL_BLACK, true);
    present();

    play_mml("MBT160O1L8CDEDCDL4ECC", false);
    wait_any_key(sparkle_tick);
}

static bool get_inputs(GameState *gs) {
    char buf[64];
    strcpy(gs->p1_name, "Player 1");
    strcpy(gs->p2_name, "Player 2");
    gs->total_points = 3;
    gs->gravity = 9.8;

    for (;;) {
        fb_clear(COL_BLACK);
        draw_text(8, 7, "Name of Player 1 (Default = 'Player 1'): ", COL_GRAY, COL_BLACK, true);
        if (!read_line_dos(49, 7, 10, COL_WHITE, COL_BLACK, false, false, buf, sizeof(buf))) return false;
        if (buf[0] != '\0') {
            strncpy(gs->p1_name, buf, 10);
            gs->p1_name[10] = '\0';
        } else {
            strcpy(gs->p1_name, "Player 1");
        }

        draw_text(8, 9, "Name of Player 2 (Default = 'Player 2'): ", COL_GRAY, COL_BLACK, true);
        if (!read_line_dos(49, 9, 10, COL_WHITE, COL_BLACK, false, false, buf, sizeof(buf))) return false;
        if (buf[0] != '\0') {
            strncpy(gs->p2_name, buf, 10);
            gs->p2_name[10] = '\0';
        } else {
            strcpy(gs->p2_name, "Player 2");
        }

        draw_text(8, 11, "Play to how many total points (Default = 3)? ", COL_GRAY, COL_BLACK, true);
        if (!read_line_dos(53, 11, 3, COL_WHITE, COL_BLACK, true, false, buf, sizeof(buf))) return false;
        if (buf[0] != '\0') {
            int pts = atoi(buf);
            gs->total_points = (pts >= 1) ? pts : 3;
        } else {
            gs->total_points = 3;
        }

        draw_text(8, 13, "Gravity in Meters/Sec (Earth = 9.8)? ", COL_GRAY, COL_BLACK, true);
        if (!read_line_dos(45, 13, 6, COL_WHITE, COL_BLACK, true, true, buf, sizeof(buf))) return false;
        if (buf[0] != '\0') {
            double g = atof(buf);
            gs->gravity = (g > 0.1) ? g : 9.8;
        } else {
            gs->gravity = 9.8;
        }

        draw_text_center(15, "--------------", COL_GRAY, COL_BLACK, true);
        draw_text_center(16, "V = View Intro", COL_GRAY, COL_BLACK, true);
        draw_text_center(17, "P = Play Game", COL_GRAY, COL_BLACK, true);
        draw_text(33, 19, "Your Choice? ", COL_GRAY, COL_BLACK, true);
        if (!read_line_dos(46, 19, 1, COL_WHITE, COL_BLACK, false, false, buf, sizeof(buf))) return false;

        char ch = (char)toupper((unsigned char)buf[0]);
        if (ch == 'V') {
            show_intro();
            continue;
        }
        if (ch == 'P' || ch == '\0') {
            return true;
        }
    }
}

static void show_starring(const GameState *gs) {
    fb_clear(COL_BLACK);
    draw_text_center(4, "Q B A S I C   G O R I L L A S", COL_WHITE, COL_BLACK, true);
    draw_text_center(7, "STARRING:", COL_GRAY, COL_BLACK, true);
    char pair[40];
    snprintf(pair, sizeof(pair), "%s AND %s", gs->p1_name, gs->p2_name);
    draw_text_center(9, pair, COL_WHITE, COL_BLACK, true);

    play_mml("t120o1l16b9n0baan0bn0bn0baaan0b9n0baan0b", false);
    play_mml("o2l16e-9n0e-d-d-n0e-n0e-n0e-d-d-d-n0e-9n0e-d-d-n0e-", true);
    play_mml("o2l16g-9n0g-een0g-n0g-n0g-eeen0g-9n0g-een0g-", true);
    play_mml("o2l16b9n0baan0g-n0g-n0g-eeen0o1b9n0baan0b", true);

    for (int i = 0; i < 10 && !g_quit; i++) {
        fb_fill_rect(g_fb, 200, 170, 440, 260, COL_BLACK);
        draw_gorilla_buf(g_fb, 250, 225, (i % 2 == 0) ? ARMS_LEFT_UP : ARMS_RIGHT_UP);
        draw_gorilla_buf(g_fb, 390, 225, (i % 2 == 0) ? ARMS_RIGHT_UP : ARMS_LEFT_UP);
        present();
        uint32_t end = plat_ticks() + 260;
        while ((int)(end - plat_ticks()) > 0 && !g_quit) {
            PlatEvent e;
            while ((e = plat_poll_event()).type != EV_NONE) {
                if (e.type == EV_QUIT || e.type == EV_KEY_ESC) { g_quit = true; return; }
                audio_clear();
                return;
            }
            plat_delay(5);
        }
    }
    audio_clear();
}

static int rand_range(int lo, int hi) {
    if (hi <= lo) return lo;
    return lo + (rand() % (hi - lo + 1));
}

static void make_cityscape(GameState *gs) {
    fb_clear(COL_SKY);

    int x = 2;
    int slope = rand_range(1, 6);
    int new_ht;
    switch (slope) {
        case 1: new_ht = 15; break;
        case 2: new_ht = 130; break;
        case 3:
        case 4:
        case 5: new_ht = 15; break;
        default: new_ht = 130; break;
    }

    int cur_b = 0;
    const int def_b_width = 37;
    const int rand_height = 120;
    const int max_height = 200;
    const int w_width = 10;
    const int w_height = 15;

    while (x <= SCR_W - 2 && cur_b < 32) {
        switch (slope) {
            case 1: new_ht += 10; break;
            case 2: new_ht -= 10; break;
            case 3:
                if (x > SCR_W / 2) new_ht -= 20;
                else new_ht += 20;
                break;
            case 4:
                if (x > SCR_W / 2) new_ht += 20;
                else new_ht -= 20;
                break;
            default:
                new_ht = rand_range(15, 130);
                break;
        }

        int b_width = rand_range(0, def_b_width - 1) + def_b_width;
        if (x + b_width > SCR_W) b_width = SCR_W - x;

        int b_height = rand_range(0, rand_height - 1) + new_ht;
        if (b_height < 10) b_height = 10;
        if (b_height > max_height) b_height = max_height;
        if (BOTTOM_LINE - b_height <= 25) b_height = BOTTOM_LINE - 100;

        int top_y = BOTTOM_LINE - b_height;
        gs->b_x[cur_b] = x;
        gs->b_w[cur_b] = b_width;
        gs->b_top[cur_b] = top_y;
        cur_b++;

        int bc = rand_range(1, 3);
        uint32_t b_col = (bc == 1) ? COL_CYAN : (bc == 2 ? COL_RED : COL_GRAY);
        fb_fill_rect(g_fb, x, top_y, x + b_width - 2, BOTTOM_LINE, b_col);

        int wx = x + 3;
        while (wx <= x + b_width - 7) {
            int wy = top_y + 3;
            while (wy <= BOTTOM_LINE - 10) {
                uint32_t wc = (rand_range(1, 4) == 1) ? COL_WIN_OFF : COL_WIN_ON;
                fb_fill_rect(g_fb, wx, wy, wx + 3, wy + 6, wc);
                wy += w_height;
            }
            wx += w_width;
        }
        x += b_width;
    }
    gs->num_buildings = cur_b;

    gs->wind = rand_range(-10, 10);
    if (rand_range(1, 3) == 1) {
        gs->wind += (gs->wind > 0) ? rand_range(0, 10) : -rand_range(0, 10);
    }

    if (gs->wind != 0) {
        int wind_line = gs->wind * 3;
        int wy = SCR_H - 5;
        int x1 = SCR_W / 2;
        int x2 = x1 + wind_line;
        fb_line(g_fb, x1, wy, x2, wy, COL_EXPLODE);
        int arrow = (gs->wind > 0) ? -2 : 2;
        fb_line(g_fb, x2, wy, x2 + arrow, wy - 2, COL_EXPLODE);
        fb_line(g_fb, x2, wy, x2 + arrow, wy + 2, COL_EXPLODE);
    }

    int b1 = (gs->num_buildings >= 4) ? rand_range(1, 2) : 0;
    int b2 = (gs->num_buildings >= 4) ? (gs->num_buildings - 1 - rand_range(1, 2)) : gs->num_buildings - 1;
    gs->gor_x[0] = gs->b_x[b1] + gs->b_w[b1] / 2;
    gs->gor_y[0] = gs->b_top[b1];
    gs->gor_x[1] = gs->b_x[b2] + gs->b_w[b2] / 2;
    gs->gor_y[1] = gs->b_top[b2];

    gs->sun_hit = false;
    draw_sun(g_fb, false);

    draw_text(0, 0, gs->p1_name, COL_WHITE, COL_SKY, false);
    draw_text(TEXT_COLS - (int)strlen(gs->p2_name), 0, gs->p2_name, COL_WHITE, COL_SKY, false);

    char score_str[32];
    snprintf(score_str, sizeof(score_str), "%d>Score<%d", gs->score[0], gs->score[1]);
    int sc_col = (TEXT_COLS - (int)strlen(score_str)) / 2;
    fb_fill_rect(g_fb, sc_col * CELL_W - 2, 22 * CELL_H,
                 (sc_col + (int)strlen(score_str)) * CELL_W + 1, 23 * CELL_H - 1, COL_SKY);
    draw_text(sc_col, 22, score_str, COL_WHITE, COL_SKY, true);

    draw_gorilla_buf(g_fb, gs->gor_x[0], gs->gor_y[0], ARMS_DOWN);
    draw_gorilla_buf(g_fb, gs->gor_x[1], gs->gor_y[1], ARMS_DOWN);

    memcpy(g_terrain, g_fb, sizeof(g_fb));
}

static void draw_score_box(const GameState *gs) {
    char score_str[32];
    snprintf(score_str, sizeof(score_str), "%d>Score<%d", gs->score[0], gs->score[1]);
    int sc_col = (TEXT_COLS - (int)strlen(score_str)) / 2;
    fb_fill_rect(g_fb, sc_col * CELL_W - 2, 22 * CELL_H,
                 (sc_col + (int)strlen(score_str)) * CELL_W + 1, 23 * CELL_H - 1, COL_SKY);
    draw_text(sc_col, 22, score_str, COL_WHITE, COL_SKY, true);
    memcpy(g_terrain, g_fb, sizeof(g_fb));
}

static void clear_input_area(int player) {
    int col = (player == 0) ? 0 : 62;
    int w = 18 * CELL_W;
    fb_fill_rect(g_fb, col * CELL_W, 1 * CELL_H, col * CELL_W + w - 1, 3 * CELL_H - 1, COL_SKY);
}

static void do_explosion(int x, int y) {
    play_mml("MBO0L32EFGEFDC", false);
    const double aspect = 0.729;
    for (int r = 1; r <= 12; r++) {
        fb_ellipse(g_fb, x, y, r, (int)lround(r * aspect), COL_EXPLODE);
        present();
        if (!pump_events_delay(12)) return;
    }
    for (int r = 12; r >= 1; r--) {
        fb_fill_ellipse(g_fb, x, y, r, (int)lround(r * aspect), COL_SKY);
        present();
        if (!pump_events_delay(6)) return;
    }
    fb_fill_ellipse(g_terrain, x, y, 12, (int)lround(12 * aspect), COL_SKY);
    memcpy(g_fb, g_terrain, sizeof(g_fb));
    present();
}

static void explode_gorilla_visual(int x, int y, bool animate) {
    const double aspect = 0.43;
    if (!animate) {
        fb_ellipse(g_fb, x, y, 33, 15, COL_SKY);
        for (int r = 1; r <= 31; r++) {
            int ry = (int)lround(r * aspect);
            if ((r % 2) == 1) fb_ellipse(g_fb, x, y, r, ry, COL_EXPLODE);
        }
        return;
    }
    play_mml("MFO0L32EFGEFDC", false);
    for (int r = 1; r <= 31; r++) {
        int ry = (int)lround(r * aspect);
        if ((r % 2) == 1) fb_ellipse(g_fb, x, y, r, ry, COL_EXPLODE);
        present();
        if (!pump_events_delay(14)) return;
    }
    for (int r = 31; r >= 1; r--) {
        int ry = (int)lround(r * aspect);
        fb_fill_ellipse(g_fb, x, y, r, ry, COL_SKY);
        present();
        if (!pump_events_delay(10)) return;
    }
    fb_fill_ellipse(g_terrain, x, y, 31, (int)lround(31 * aspect) + 1, COL_SKY);
    memcpy(g_fb, g_terrain, sizeof(g_fb));
    present();
}

static void victory_dance(GameState *gs, int winner) {
    int wx = gs->gor_x[winner];
    int wy = gs->gor_y[winner];
    for (int i = 0; i < 4 && !g_quit; i++) {
        play_mml("MBO0L16EFGEFDC", false);
        erase_gorilla_box(g_fb, wx, wy);
        draw_gorilla_buf(g_fb, wx, wy, ARMS_LEFT_UP);
        present();
        if (!pump_events_delay(200)) return;

        erase_gorilla_box(g_fb, wx, wy);
        draw_gorilla_buf(g_fb, wx, wy, ARMS_RIGHT_UP);
        present();
        if (!pump_events_delay(200)) return;
    }
    erase_gorilla_box(g_fb, wx, wy);
    draw_gorilla_buf(g_fb, wx, wy, ARMS_DOWN);
    present();
}

static bool point_hits_gorilla(const GameState *gs, int idx, int px, int py) {
    int ox = gs->gor_x[idx] - GOR_W / 2;
    int oy = gs->gor_y[idx] - GOR_H;
    int lx = px - ox;
    int ly = py - oy;
    if (lx < 0 || lx >= GOR_W || ly < 0 || ly >= GOR_H) return false;
    return ((GORILLA_ARMS_DOWN[ly] >> (GOR_W - 1 - lx)) & 1u) != 0;
}

static bool in_sun_box(int x, int y) {
    return (x >= SUN_X - 21 && x <= SUN_X + 21 && y >= SUN_Y - 16 && y <= SUN_Y + 16);
}

static bool is_solid_building(uint32_t c) {
    return (c == COL_CYAN || c == COL_RED || c == COL_GRAY ||
            c == COL_WIN_ON || c == COL_WIN_OFF);
}

static int plot_shot(GameState *gs, int player, double angle_deg, double velocity) {
    double rad = (player == 0 ? angle_deg : (180.0 - angle_deg)) * PI / 180.0;
    double vx = cos(rad) * velocity;
    double vy = sin(rad) * velocity;

    int start_x = gs->gor_x[player] + (player == 0 ? -12 : 12);
    int start_y = gs->gor_y[player] - GOR_H - 6;

    memcpy(g_fb, g_terrain, sizeof(g_fb));
    erase_gorilla_box(g_fb, gs->gor_x[player], gs->gor_y[player]);
    draw_gorilla_buf(g_fb, gs->gor_x[player], gs->gor_y[player],
                     player == 0 ? ARMS_LEFT_UP : ARMS_RIGHT_UP);
    present();
    play_mml("MBo0L32A-L64CL16BL64A+", false);
    if (!pump_events_delay(120)) return -1;

    memcpy(g_fb, g_terrain, sizeof(g_fb));
    present();

    int prev_x = -1, prev_y = -1;
    int hit_player = -1;
    bool hit_building = false;
    double t = 0.0;
    double dt = 0.035;

    gs->sun_hit = false;

    while (!g_quit) {
        double fx = start_x + vx * t + 0.5 * ((double)gs->wind / 5.0) * t * t;
        double fy = start_y + (-vy * t + 0.5 * gs->gravity * t * t);
        int x = (int)lround(fx);
        int y = (int)lround(fy);

        if (x < 3 || x > SCR_W - 4 || y > BOTTOM_LINE + 10) break;

        if (prev_x >= 0) {
            for (int dy = -6; dy <= 6; dy++) {
                for (int dx = -6; dx <= 6; dx++) {
                    int rx = prev_x + dx;
                    int ry = prev_y + dy;
                    if ((unsigned)rx < SCR_W && (unsigned)ry < SCR_H) {
                        g_fb[ry * SCR_W + rx] = g_terrain[ry * SCR_W + rx];
                    }
                }
            }
        }

        if (y >= 0 && y <= SUN_Y + 18 && abs(x - SUN_X) <= 24 && !gs->sun_hit) {
            gs->sun_hit = true;
            draw_sun(g_terrain, true);
            draw_sun(g_fb, true);
        }

        if (t > 0.12 && y >= 0) {
            for (int dy = -3; dy <= 3 && hit_player < 0 && !hit_building; dy++) {
                for (int dx = -3; dx <= 3; dx++) {
                    int cx = x + dx;
                    int cy = y + dy;
                    if ((unsigned)cx >= SCR_W || (unsigned)cy >= SCR_H) continue;
                    if (point_hits_gorilla(gs, 0, cx, cy)) { hit_player = 0; break; }
                    if (point_hits_gorilla(gs, 1, cx, cy)) { hit_player = 1; break; }
                    /* Original GORILLA.EXE behavior: banana passes through the sun without exploding! */
                    if (!in_sun_box(cx, cy) && is_solid_building(get_px(g_terrain, cx, cy))) {
                        hit_building = true;
                        break;
                    }
                }
            }
        }

        if (hit_player >= 0) {
            int hx = gs->gor_x[hit_player];
            int hy = gs->gor_y[hit_player] - GOR_H / 2;
            explode_gorilla_visual(hx, hy, true);
            return hit_player;
        }
        if (hit_building) {
            do_explosion(x, y);
            return -1;
        }

        if (y >= 0) {
            draw_banana(g_fb, x, y, ((int)(t * 18.0)) % 4);
            prev_x = x;
            prev_y = y;
        } else {
            prev_x = -1;
        }

        present();
        if (!pump_events_delay(12)) return -1;
        t += dt;
    }

    if (prev_x >= 0) {
        memcpy(g_fb, g_terrain, sizeof(g_fb));
        present();
    }
    return -1;
}

static bool get_shot_input(int player, double *out_angle, double *out_vel) {
    char buf[32];
    int col = (player == 0) ? 0 : 62;

    clear_input_area(player);
    draw_text(col, 1, "Angle: ", COL_WHITE, COL_SKY, false);
    if (!read_line_dos(col + 7, 1, 4, COL_WHITE, COL_SKY, true, true, buf, sizeof(buf))) return false;
    *out_angle = atof(buf);
    if (*out_angle < 0.0) *out_angle = 0.0;
    if (*out_angle > 360.0) *out_angle = 360.0;

    draw_text(col, 2, "Velocity: ", COL_WHITE, COL_SKY, false);
    if (!read_line_dos(col + 10, 2, 4, COL_WHITE, COL_SKY, true, true, buf, sizeof(buf))) return false;
    *out_vel = atof(buf);
    if (*out_vel < 0.0) *out_vel = 0.0;
    if (*out_vel > 200.0) *out_vel = 200.0;

    clear_input_area(player);
    memcpy(g_terrain, g_fb, sizeof(g_fb));
    present();
    return true;
}

static bool show_game_over(const GameState *gs) {
    fb_clear(COL_BLACK);
    draw_sparkle_frame(0);
    draw_text_center(8, "GAME OVER!", COL_WHITE, COL_BLACK, true);
    draw_text_center(10, "Score:", COL_GRAY, COL_BLACK, true);

    char line1[40], line2[40];
    snprintf(line1, sizeof(line1), "%-12s %d", gs->p1_name, gs->score[0]);
    snprintf(line2, sizeof(line2), "%-12s %d", gs->p2_name, gs->score[1]);
    draw_text_center(12, line1, COL_WHITE, COL_BLACK, true);
    draw_text_center(13, line2, COL_WHITE, COL_BLACK, true);

    draw_text_center(17, "Would you like to play again? (Y/N)", COL_GRAY, COL_BLACK, true);
    present();

    int frame = 0;
    uint32_t last = plat_ticks();
    for (;;) {
        PlatEvent e;
        while ((e = plat_poll_event()).type != EV_NONE) {
            if (e.type == EV_QUIT || e.type == EV_KEY_ESC) { g_quit = true; return false; }
            if (e.type == EV_KEY_ENTER) return true;
            if (e.type == EV_CHAR) {
                char c = (char)toupper((unsigned char)e.ch);
                if (c == 'N') return false;
                if (c == 'Y') return true;
            }
        }
        uint32_t now = plat_ticks();
        if (now - last >= 150) {
            last = now;
            sparkle_tick(frame++);
            present();
        }
        plat_delay(10);
    }
}

static void dump_verification_screenshots(const char *outdir) {
    GameState gs;
    memset(&gs, 0, sizeof(gs));
    strcpy(gs.p1_name, "Moby Gamer");
    strcpy(gs.p2_name, "Player 2");
    gs.score[0] = 0;
    gs.score[1] = 0;
    gs.total_points = 3;
    gs.gravity = 9.8;

    char path[512];
    show_intro();
    snprintf(path, sizeof(path), "%s/verify_intro.bmp", outdir);
    save_bmp(path);

    srand(42);
    make_cityscape(&gs);
    draw_text(0, 1, "Angle: 45", COL_WHITE, COL_SKY, false);
    draw_text(0, 2, "Velocity: 80_", COL_WHITE, COL_SKY, false);
    snprintf(path, sizeof(path), "%s/verify_game.bmp", outdir);
    save_bmp(path);

    gs.score[0] = 1;
    draw_score_box(&gs);
    explode_gorilla_visual(gs.gor_x[0], gs.gor_y[0] - GOR_H / 2, false);
    draw_banana(g_fb, gs.gor_x[0] + 60, gs.gor_y[0] - 50, 0);
    snprintf(path, sizeof(path), "%s/verify_explosion.bmp", outdir);
    save_bmp(path);

    memcpy(g_fb, g_terrain, sizeof(g_fb));
    erase_gorilla_box(g_fb, gs.gor_x[0], gs.gor_y[0]);
    draw_gorilla_buf(g_fb, gs.gor_x[0], gs.gor_y[0], ARMS_LEFT_UP);
    erase_gorilla_box(g_fb, gs.gor_x[1], gs.gor_y[1]);
    draw_gorilla_buf(g_fb, gs.gor_x[1], gs.gor_y[1], ARMS_BOTH_UP);
    draw_sun(g_fb, true);
    snprintf(path, sizeof(path), "%s/verify_poses.bmp", outdir);
    save_bmp(path);
}

int main(int argc, char **argv) {
    const char *dump_dir = NULL;
    bool start_muted = false;
    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "--dump-screenshots") == 0 && i + 1 < argc) {
            dump_dir = argv[++i];
            g_headless = true;
        } else if (strcmp(argv[i], "--43") == 0) {
            g_aspect_43 = true;
        } else if (strcmp(argv[i], "--mute") == 0) {
            start_muted = true;
        }
    }

    srand((unsigned int)time(NULL));

    if (!plat_init(start_muted)) return 1;

    if (g_headless && dump_dir) {
        dump_verification_screenshots(dump_dir);
        plat_shutdown();
        return 0;
    }

    GameState gs;
    memset(&gs, 0, sizeof(gs));

    show_intro();
    if (!g_quit && get_inputs(&gs)) {
        do {
            gs.score[0] = 0;
            gs.score[1] = 0;
            show_starring(&gs);
            if (g_quit) break;

            int starter = 0;
            while (!g_quit && gs.score[0] < gs.total_points && gs.score[1] < gs.total_points) {
                make_cityscape(&gs);
                present();

                int turn = starter;
                bool round_over = false;
                while (!g_quit && !round_over) {
                    if (gs.sun_hit) {
                        gs.sun_hit = false;
                        draw_sun(g_terrain, false);
                        draw_sun(g_fb, false);
                        present();
                    }

                    double angle = 0.0, vel = 0.0;
                    if (!get_shot_input(turn, &angle, &vel)) break;

                    int hit = plot_shot(&gs, turn, angle, vel);
                    if (hit >= 0) {
                        int winner = (hit == 0) ? 1 : 0;
                        gs.score[winner]++;
                        draw_score_box(&gs);
                        victory_dance(&gs, winner);
                        round_over = true;
                        starter = (starter == 0) ? 1 : 0;
                    } else {
                        turn = (turn == 0) ? 1 : 0;
                    }
                }
            }
        } while (!g_quit && show_game_over(&gs));
    }

    plat_shutdown();
    return 0;
}
