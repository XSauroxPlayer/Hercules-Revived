/* CD audio without the CD: the game's MCI "cdaudio" device is answered here and plays music\trackNN.ogg
   (the disc's audio tracks, made by tools/build.py) through waveOut.

   Hercules sends command strings: "open cdaudio shareable wait", "status cdaudio media present" / "ready",
   "status cdaudio number of tracks wait", "status cdaudio type track N wait", "status cdaudio length track N wait"
   (its CD check: 2 tracks, track 2 audio and 34 minutes long), "set cdaudio time format tmsf", then
   "play cdaudio from <a> to <b>" with packed TMSF numbers within track 2 (one long track holds all the music),
   "stop cdaudio wait", "close cdaudio wait". It times each piece itself (timeGetTime) and plays it again.

   The emulation follows a real CD drive: positions in TMSF, MSF or milliseconds, track 1 is the data track,
   a play interrupted by another command sends MCI_NOTIFY_SUPERSEDED / ABORTED instead of SUCCESSFUL. */
#include <windows.h>
#include <mmsystem.h>
#include <stdlib.h>
#include <string.h>
#include "log.h"
#include "cdaudio.h"
void hook_iat(HMODULE mod, const char *dll, const char *fn, void *repl, void **orig);

#define STB_VORBIS_NO_PUSHDATA_API
#define STB_VORBIS_NO_INTEGER_CONVERSION_FAST
#pragma warning(push, 0)
#include "third_party/stb_vorbis.c"
#pragma warning(pop)

#define DEVICE_ID 0x4243                /* our device id; real ones are small numbers */
#define RATE 44100
#define FPS 75                          /* CD frames (sectors) per second */
#define SPF (RATE / FPS)                /* samples per frame: 588 */
#define MAX_TRACKS 99
#define NBUF 8
#define BUF_SAMPLES 4096                /* per buffer, stereo frames: 93 ms */

static char g_music_dir[MAX_PATH];
static int g_ntracks;                   /* highest track number */
static DWORD g_start[MAX_TRACKS + 2];   /* first CD frame of each track; g_start[g_ntracks + 1] = end of the disc */
static BOOL g_audio[MAX_TRACKS + 1];    /* the track has a music file */
static int g_volume = 100;              /* [audio] music_volume, percent */
static int g_volume_game = 100;         /* the game's music volume (auxSetVolume), percent */

static CRITICAL_SECTION g_lock;
static HANDLE g_thread, g_wake;
static BOOL g_open;
static DWORD g_time_format = MCI_FORMAT_MSF;

/* the player, under g_lock */
enum { STOPPED, PLAYING, PAUSED };
static int g_state = STOPPED;
static DWORD g_from, g_to;              /* CD frames of the current play */
static DWORD g_pos;                     /* CD frame where the play is (for STATUS); updated from the wave position */
static HWND g_notify;                   /* window waiting for MM_MCINOTIFY of the current play, or NULL */
static int g_generation;                /* bumped by every play / stop: tells the thread to start over */

/* the decoder, owned by the thread */
static HWAVEOUT g_wave;
static WAVEHDR g_hdr[NBUF];
static short g_pcm[NBUF][BUF_SAMPLES * 2];
static stb_vorbis *g_ogg;
static int g_ogg_track;
static DWORD g_decode_frame_sample;     /* next sample to decode, counted from the start of the disc */
static DWORD g_base_sample;             /* disc sample at which the wave position was 0 */

static void track_path(int t, char *out) { wsprintfA(out, "%s\\track%02d.ogg", g_music_dir, t); }

/* ---- positions ---- */

static DWORD frames_to_ms(DWORD f) { return (DWORD)((ULONGLONG)f * 1000 / FPS); }

static int track_of(DWORD frame)
{
    for (int t = g_ntracks; t >= 1; t--)
        if (frame >= g_start[t]) return t;
    return 1;
}

/* CD frame of a position given in the current time format */
static DWORD parse_pos(DWORD v)
{
    switch (g_time_format) {
    case MCI_FORMAT_TMSF: {
        int t = max(1, min(g_ntracks, (int)MCI_TMSF_TRACK(v)));
        return g_start[t] + (MCI_TMSF_MINUTE(v) * 60 + MCI_TMSF_SECOND(v)) * FPS + MCI_TMSF_FRAME(v);
    }
    case MCI_FORMAT_MSF:
        return (MCI_MSF_MINUTE(v) * 60 + MCI_MSF_SECOND(v)) * FPS + MCI_MSF_FRAME(v);
    default:                            /* milliseconds */
        return (DWORD)((ULONGLONG)v * FPS / 1000);
    }
}

static DWORD msf(DWORD f) { return MCI_MAKE_MSF(f / FPS / 60, f / FPS % 60, f % FPS); }

/* a position in the current time format */
static DWORD format_pos(DWORD frame)
{
    if (g_time_format == MCI_FORMAT_TMSF) {
        int t = track_of(frame);
        DWORD r = frame - g_start[t];
        return MCI_MAKE_TMSF(t, r / FPS / 60, r / FPS % 60, r % FPS);
    }
    return g_time_format == MCI_FORMAT_MSF ? msf(frame) : frames_to_ms(frame);
}

/* a length in the current time format (TMSF lengths are MSF) */
static DWORD format_len(DWORD frames) { return g_time_format == MCI_FORMAT_MILLISECONDS ? frames_to_ms(frames) : msf(frames); }

/* ---- the disc ---- */

static void scan_disc(void)
{
    /* track 1 is the data track; its length does not matter, a real disc has it at the start */
    DWORD frame = 0;
    g_ntracks = 1;
    g_start[1] = 0;
    frame = 2 * FPS;
    for (int t = 2; t <= MAX_TRACKS; t++) {
        char path[MAX_PATH];
        track_path(t, path);
        int err;
        stb_vorbis *v = stb_vorbis_open_filename(path, &err, NULL);
        if (!v) break;
        unsigned samples = stb_vorbis_stream_length_in_samples(v);
        stb_vorbis_info info = stb_vorbis_get_info(v);
        stb_vorbis_close(v);
        if (info.sample_rate != RATE || info.channels != 2)
            log_line("cdaudio: %s is %u Hz, %d channels: expected 44100 Hz stereo", path, info.sample_rate, info.channels);
        g_start[t] = frame;
        g_audio[t] = TRUE;
        frame += (samples + SPF - 1) / SPF;
        g_ntracks = t;
    }
    g_start[g_ntracks + 1] = frame;
    log_line("cdaudio: %d tracks, %lu:%02lu of music in %s", g_ntracks, frame / FPS / 60, frame / FPS % 60, g_music_dir);
}

/* ---- the player thread ---- */

static void close_ogg(void)
{
    if (g_ogg) stb_vorbis_close(g_ogg);
    g_ogg = NULL;
    g_ogg_track = 0;
}

static void notify(HWND hwnd, WPARAM how)
{
    if (hwnd) PostMessageA(hwnd, MM_MCINOTIFY, how, DEVICE_ID);
}

/* fills one buffer with the samples at the decode position; returns the samples written (0: play finished) */
static int decode(short *out, DWORD to_sample)
{
    int done = 0;
    while (done < BUF_SAMPLES && g_decode_frame_sample < to_sample) {
        DWORD pos = g_decode_frame_sample;
        int t = track_of(pos / SPF);
        DWORD track_end = g_start[t + 1] * SPF;
        int want = (int)min((DWORD)(BUF_SAMPLES - done), min(to_sample, track_end) - pos);
        if (!g_audio[t]) {                  /* the data track plays as silence */
            ZeroMemory(out + done * 2, want * 4);
            done += want;
            g_decode_frame_sample += want;
            continue;
        }
        DWORD in_track = pos - g_start[t] * SPF;
        if (g_ogg_track != t) {
            close_ogg();
            char path[MAX_PATH];
            track_path(t, path);
            int err;
            g_ogg = stb_vorbis_open_filename(path, &err, NULL);
            if (!g_ogg) {
                log_line("cdaudio: cannot open %s (error %d)", path, err);
                ZeroMemory(out + done * 2, want * 4);
                done += want;
                g_decode_frame_sample += want;
                continue;
            }
            g_ogg_track = t;
            if (in_track) stb_vorbis_seek(g_ogg, in_track);
        }
        int got = stb_vorbis_get_samples_short_interleaved(g_ogg, 2, out + done * 2, want * 2);
        if (got <= 0) {                     /* the file is shorter than its frames: pad to the track end */
            got = want;
            ZeroMemory(out + done * 2, got * 4);
        }
        done += got;
        g_decode_frame_sample += got;
        if (g_decode_frame_sample >= track_end) close_ogg();
    }
    int vol = g_volume * g_volume_game;     /* out of 10000 */
    if (vol != 10000)
        for (int i = 0; i < done * 2; i++) out[i] = (short)(out[i] * vol / 10000);
    return done;
}

static DWORD wave_samples(void)
{
    MMTIME t = { TIME_SAMPLES };
    return g_wave && waveOutGetPosition(g_wave, &t, sizeof t) == MMSYSERR_NOERROR && t.wType == TIME_SAMPLES ? t.u.sample : 0;
}

static DWORD WINAPI player(void *arg)
{
    WAVEFORMATEX wf = { WAVE_FORMAT_PCM, 2, RATE, RATE * 4, 4, 16, 0 };
    MMRESULT r = waveOutOpen(&g_wave, WAVE_MAPPER, &wf, (DWORD_PTR)g_wake, 0, CALLBACK_EVENT);
    if (r != MMSYSERR_NOERROR) {
        log_line("cdaudio: waveOutOpen failed (%u): no music", r);
        g_wave = NULL;
    }
    for (int i = 0; i < NBUF; i++) {
        g_hdr[i].lpData = (char *)g_pcm[i];
        g_hdr[i].dwFlags = WHDR_DONE;
    }
    int generation = -1, state = STOPPED;
    BOOL draining = FALSE;
    DWORD to_sample = 0;
    for (;;) {
        WaitForSingleObject(g_wake, 50);
        EnterCriticalSection(&g_lock);
        if (generation != g_generation) {   /* a new play, or a stop */
            generation = g_generation;
            if (g_wave) waveOutReset(g_wave);
            for (int i = 0; i < NBUF; i++)
                if (g_hdr[i].dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(g_wave, &g_hdr[i], sizeof g_hdr[i]);
            close_ogg();
            g_decode_frame_sample = g_base_sample = g_from * SPF;
            to_sample = g_to * SPF;
            draining = FALSE;
            state = STOPPED;
        }
        if (g_state != state) {
            if (g_wave && state == PLAYING && g_state == PAUSED) waveOutPause(g_wave);
            if (g_wave && state == PAUSED && g_state == PLAYING) waveOutRestart(g_wave);
            state = g_state;
        }
        if (state == PLAYING || state == PAUSED) {
            DWORD played = g_base_sample + wave_samples();
            g_pos = min(played, to_sample) / SPF;
        }
        if (state == PLAYING && g_wave) {
            BOOL busy = FALSE;
            for (int i = 0; i < NBUF; i++) {
                WAVEHDR *h = &g_hdr[i];
                if (!(h->dwFlags & WHDR_DONE)) { busy = TRUE; continue; }
                if (h->dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(g_wave, h, sizeof *h);
                if (draining) continue;
                int n = decode(g_pcm[i], to_sample);
                if (n == 0) { draining = TRUE; continue; }
                h->dwBufferLength = n * 4;
                h->dwFlags = 0;
                waveOutPrepareHeader(g_wave, h, sizeof *h);
                waveOutWrite(g_wave, h, sizeof *h);
                busy = TRUE;
            }
            if (draining && !busy) {        /* every sample up to "to" was heard */
                g_state = state = STOPPED;
                g_pos = g_to;
                HWND h = g_notify;
                g_notify = NULL;
                log_debug("cdaudio: play finished at frame %lu", g_to);
                notify(h, MCI_NOTIFY_SUCCESSFUL);
            }
        } else if (state == PLAYING) {      /* no wave device: the play ends at once */
            g_state = STOPPED;
            g_pos = g_to;
            HWND h = g_notify;
            g_notify = NULL;
            notify(h, MCI_NOTIFY_SUCCESSFUL);
        }
        LeaveCriticalSection(&g_lock);
    }
}

/* ---- MCI commands ---- */

static void start_play(DWORD from, DWORD to, HWND hwnd)
{
    if (g_notify) notify(g_notify, MCI_NOTIFY_SUPERSEDED);
    g_from = min(from, g_start[g_ntracks + 1]);
    g_to = max(g_from, min(to, g_start[g_ntracks + 1]));
    g_pos = g_from;
    g_notify = hwnd;
    g_state = PLAYING;
    g_generation++;
    SetEvent(g_wake);
    log_debug("cdaudio: play frames %lu-%lu (track %d to %d)%s", g_from, g_to, track_of(g_from), track_of(g_to),
              hwnd ? ", notify" : "");
}

static void stop_play(WPARAM why)
{
    if (g_notify) notify(g_notify, why);
    g_notify = NULL;
    if (g_state != STOPPED) {
        g_state = STOPPED;
        g_generation++;
        SetEvent(g_wake);
    }
}

static DWORD status(DWORD flags, MCI_STATUS_PARMS *p)
{
    if (!(flags & MCI_STATUS_ITEM)) return MCIERR_MISSING_PARAMETER;
    int t = (int)p->dwTrack;
    BOOL track = (flags & MCI_TRACK) != 0;
    if (track && (t < 1 || t > g_ntracks)) return MCIERR_OUTOFRANGE;
    switch (p->dwItem) {
    case MCI_STATUS_LENGTH:
        p->dwReturn = format_len(track ? g_start[t + 1] - g_start[t] : g_start[g_ntracks + 1]);
        return 0;
    case MCI_STATUS_POSITION:
        p->dwReturn = track ? format_pos(g_start[t]) : (flags & MCI_STATUS_START) ? format_pos(0) : format_pos(g_pos);
        return 0;
    case MCI_STATUS_NUMBER_OF_TRACKS: p->dwReturn = g_ntracks; return 0;
    case MCI_STATUS_MODE:
        p->dwReturn = g_state == PLAYING ? MCI_MODE_PLAY : g_state == PAUSED ? MCI_MODE_PAUSE : MCI_MODE_STOP;
        return 0;
    case MCI_STATUS_MEDIA_PRESENT:
    case MCI_STATUS_READY: p->dwReturn = TRUE; return 0;
    case MCI_STATUS_TIME_FORMAT: p->dwReturn = g_time_format; return 0;
    case MCI_STATUS_CURRENT_TRACK: p->dwReturn = track_of(g_pos); return 0;
    case MCI_CDA_STATUS_TYPE_TRACK:
        if (!track) return MCIERR_MISSING_PARAMETER;
        p->dwReturn = g_audio[t] ? MCI_CDA_TRACK_AUDIO : MCI_CDA_TRACK_OTHER;
        return 0;
    }
    return MCIERR_UNSUPPORTED_FUNCTION;
}

static MCIERROR command(UINT msg, DWORD_PTR flags, DWORD_PTR param)
{
    MCI_GENERIC_PARMS *gp = (MCI_GENERIC_PARMS *)param;
    HWND cb = (flags & MCI_NOTIFY) && gp ? (HWND)gp->dwCallback : NULL;
    MCIERROR r = 0;
    BOOL notify_now = cb != NULL;      /* commands other than PLAY notify when done, that is now */
    switch (msg) {
    case MCI_CLOSE:
        stop_play(MCI_NOTIFY_ABORTED);
        g_open = FALSE;
        break;
    case MCI_SET: {
        MCI_SET_PARMS *p = (MCI_SET_PARMS *)param;
        if (flags & MCI_SET_TIME_FORMAT) {
            if (p->dwTimeFormat != MCI_FORMAT_TMSF && p->dwTimeFormat != MCI_FORMAT_MSF &&
                p->dwTimeFormat != MCI_FORMAT_MILLISECONDS) r = MCIERR_BAD_TIME_FORMAT;
            else g_time_format = p->dwTimeFormat;
        }
        break;                          /* door open / close, audio channels: accepted, nothing to do */
    }
    case MCI_STATUS:
        r = status((DWORD)flags, (MCI_STATUS_PARMS *)param);
        break;
    case MCI_PLAY: {
        MCI_PLAY_PARMS *p = (MCI_PLAY_PARMS *)param;
        DWORD from = (flags & MCI_FROM) ? parse_pos(p->dwFrom) : g_pos;
        DWORD to = (flags & MCI_TO) ? parse_pos(p->dwTo) : g_start[g_ntracks + 1];
        if (from > g_start[g_ntracks + 1] || to < from) { r = MCIERR_OUTOFRANGE; break; }
        start_play(from, to, cb);
        notify_now = FALSE;
        break;
    }
    case MCI_SEEK: {
        MCI_SEEK_PARMS *p = (MCI_SEEK_PARMS *)param;
        stop_play(MCI_NOTIFY_ABORTED);
        g_pos = (flags & MCI_SEEK_TO_START) ? 0 : (flags & MCI_SEEK_TO_END) ? g_start[g_ntracks + 1]
              : (flags & MCI_TO) ? parse_pos(p->dwTo) : g_pos;
        break;
    }
    case MCI_STOP:
        stop_play(MCI_NOTIFY_ABORTED);
        break;
    case MCI_PAUSE:
        if (g_state == PLAYING) g_state = PAUSED;
        SetEvent(g_wake);
        break;
    case MCI_RESUME:
        if (g_state == PAUSED) g_state = PLAYING;
        SetEvent(g_wake);
        break;
    case MCI_GETDEVCAPS: {
        MCI_GETDEVCAPS_PARMS *p = (MCI_GETDEVCAPS_PARMS *)param;
        switch (p->dwItem) {
        case MCI_GETDEVCAPS_CAN_PLAY: case MCI_GETDEVCAPS_HAS_AUDIO: case MCI_GETDEVCAPS_CAN_EJECT:
            p->dwReturn = TRUE; break;
        case MCI_GETDEVCAPS_DEVICE_TYPE: p->dwReturn = MCI_DEVTYPE_CD_AUDIO; break;
        default: p->dwReturn = FALSE; break;
        }
        break;
    }
    case MCI_INFO: {
        MCI_INFO_PARMSA *p = (MCI_INFO_PARMSA *)param;
        if (p->lpstrReturn && p->dwRetSize) lstrcpynA(p->lpstrReturn, "Hercules (music files)", p->dwRetSize);
        break;
    }
    default:
        log_once("cdaudio: MCI command 0x%x (flags 0x%lx) not emulated", msg, (DWORD)flags);
        r = MCIERR_UNSUPPORTED_FUNCTION;
        break;
    }
    if (r == 0 && notify_now) notify(cb, MCI_NOTIFY_SUCCESSFUL);
    return r;
}

/* ---- the command strings ---- */

static const char *skip_ws(const char *s) { while (*s == ' ' || *s == '\t') s++; return s; }

/* the next word of s into w (lower case); returns what follows it */
static const char *word(const char *s, char *w, int size)
{
    s = skip_ws(s);
    int n = 0;
    while (*s && *s != ' ' && *s != '\t') {
        if (n < size - 1) w[n++] = (char)CharLowerA((LPSTR)(DWORD_PTR)(BYTE)*s);
        s++;
    }
    w[n] = 0;
    return s;
}

/* a position as MCI strings write it: "a:b:c:d" with the first field in the low byte (TMSF track, MSF minute),
   or a number of milliseconds */
static DWORD parse_value(const char *w)
{
    if (!strchr(w, ':')) return (DWORD)strtoul(w, NULL, 10);
    DWORD v = 0;
    int shift = 0;
    for (const char *p = w; *p && shift < 32; shift += 8) {
        v |= (strtoul(p, (char **)&p, 10) & 0xff) << shift;
        if (*p == ':') p++;
    }
    return v;
}

static void format_value(DWORD v, BOOL is_pos, char *out, UINT size)
{
    char b[32];
    if (g_time_format == MCI_FORMAT_MILLISECONDS) wsprintfA(b, "%lu", v);
    else if (g_time_format == MCI_FORMAT_TMSF && is_pos)
        wsprintfA(b, "%02u:%02u:%02u:%02u", MCI_TMSF_TRACK(v), MCI_TMSF_MINUTE(v), MCI_TMSF_SECOND(v), MCI_TMSF_FRAME(v));
    else wsprintfA(b, "%02u:%02u:%02u", MCI_MSF_MINUTE(v), MCI_MSF_SECOND(v), MCI_MSF_FRAME(v));
    if (out && size) lstrcpynA(out, b, size);
}

static void reply(char *out, UINT size, const char *text)
{
    if (out && size) lstrcpynA(out, text, size);
}

/* one command for our device: the words after "<verb> cdaudio" */
static MCIERROR string_command(const char *verb, const char *rest, char *ret, UINT size, HWND cb)
{
    char w[64];
    DWORD flags = cb ? MCI_NOTIFY : 0;
    MCI_GENERIC_PARMS gp = { (DWORD_PTR)cb };
    if (ret && size) ret[0] = 0;
    if (!lstrcmpA(verb, "close")) return command(MCI_CLOSE, flags, (DWORD_PTR)&gp);
    if (!lstrcmpA(verb, "stop")) return command(MCI_STOP, flags, (DWORD_PTR)&gp);
    if (!lstrcmpA(verb, "pause")) return command(MCI_PAUSE, flags, (DWORD_PTR)&gp);
    if (!lstrcmpA(verb, "resume")) return command(MCI_RESUME, flags, (DWORD_PTR)&gp);
    if (!lstrcmpA(verb, "set")) {
        MCI_SET_PARMS p = { (DWORD_PTR)cb };
        for (const char *s = word(rest, w, sizeof w); w[0]; s = word(s, w, sizeof w)) {
            if (!lstrcmpA(w, "milliseconds") || !lstrcmpA(w, "ms")) { p.dwTimeFormat = MCI_FORMAT_MILLISECONDS; flags |= MCI_SET_TIME_FORMAT; }
            else if (!lstrcmpA(w, "tmsf")) { p.dwTimeFormat = MCI_FORMAT_TMSF; flags |= MCI_SET_TIME_FORMAT; }
            else if (!lstrcmpA(w, "msf")) { p.dwTimeFormat = MCI_FORMAT_MSF; flags |= MCI_SET_TIME_FORMAT; }
        }
        return command(MCI_SET, flags, (DWORD_PTR)&p);
    }
    if (!lstrcmpA(verb, "play") || !lstrcmpA(verb, "seek")) {
        BOOL play = verb[0] == 'p';
        MCI_PLAY_PARMS p = { (DWORD_PTR)cb };
        MCI_SEEK_PARMS sp = { (DWORD_PTR)cb };
        for (const char *s = word(rest, w, sizeof w); w[0]; s = word(s, w, sizeof w)) {
            if (!lstrcmpA(w, "from")) { s = word(s, w, sizeof w); p.dwFrom = parse_value(w); flags |= MCI_FROM; }
            else if (!lstrcmpA(w, "to")) {
                s = word(s, w, sizeof w);
                if (!lstrcmpA(w, "start")) flags |= MCI_SEEK_TO_START;
                else if (!lstrcmpA(w, "end")) flags |= MCI_SEEK_TO_END;
                else { p.dwTo = sp.dwTo = parse_value(w); flags |= MCI_TO; }
            }
        }
        return play ? command(MCI_PLAY, flags, (DWORD_PTR)&p) : command(MCI_SEEK, flags, (DWORD_PTR)&sp);
    }
    if (!lstrcmpA(verb, "status")) {
        MCI_STATUS_PARMS p = { (DWORD_PTR)cb };
        BOOL is_pos = FALSE, boolean = FALSE, mode = FALSE, number = FALSE, type = FALSE;
        flags |= MCI_STATUS_ITEM;
        const char *s = word(rest, w, sizeof w);
        if (!lstrcmpA(w, "length")) p.dwItem = MCI_STATUS_LENGTH;
        else if (!lstrcmpA(w, "position")) { p.dwItem = MCI_STATUS_POSITION; is_pos = TRUE; }
        else if (!lstrcmpA(w, "number")) { p.dwItem = MCI_STATUS_NUMBER_OF_TRACKS; number = TRUE; s = word(word(s, w, sizeof w), w, sizeof w); }
        else if (!lstrcmpA(w, "media")) { p.dwItem = MCI_STATUS_MEDIA_PRESENT; boolean = TRUE; s = word(s, w, sizeof w); }
        else if (!lstrcmpA(w, "ready")) { p.dwItem = MCI_STATUS_READY; boolean = TRUE; }
        else if (!lstrcmpA(w, "mode")) { p.dwItem = MCI_STATUS_MODE; mode = TRUE; }
        else if (!lstrcmpA(w, "current")) { p.dwItem = MCI_STATUS_CURRENT_TRACK; number = TRUE; s = word(s, w, sizeof w); }
        else if (!lstrcmpA(w, "type")) { p.dwItem = MCI_CDA_STATUS_TYPE_TRACK; type = TRUE; }
        else {
            log_once("cdaudio: \"status cdaudio %s\" not emulated", rest);
            return MCIERR_UNRECOGNIZED_KEYWORD;
        }
        for (s = word(s, w, sizeof w); w[0]; s = word(s, w, sizeof w))
            if (!lstrcmpA(w, "track")) { s = word(s, w, sizeof w); p.dwTrack = strtoul(w, NULL, 10); flags |= MCI_TRACK; }
        MCIERROR r = command(MCI_STATUS, flags, (DWORD_PTR)&p);
        if (r) return r;
        char b[32];
        if (boolean) reply(ret, size, p.dwReturn ? "true" : "false");
        else if (mode) reply(ret, size, p.dwReturn == MCI_MODE_PLAY ? "playing" : p.dwReturn == MCI_MODE_PAUSE ? "paused" : "stopped");
        else if (type) reply(ret, size, p.dwReturn == MCI_CDA_TRACK_AUDIO ? "audio" : "other");
        else if (number) { wsprintfA(b, "%lu", (DWORD)p.dwReturn); reply(ret, size, b); }
        else format_value((DWORD)p.dwReturn, is_pos, ret, size);
        return 0;
    }
    log_once("cdaudio: \"%s cdaudio %s\" not emulated", verb, rest);
    return MCIERR_UNRECOGNIZED_COMMAND;
}

static MCIERROR (WINAPI *real_mciSendStringA)(LPCSTR, LPSTR, UINT, HWND);

static MCIERROR WINAPI my_mciSendStringA(LPCSTR cmd, LPSTR ret, UINT size, HWND cb)
{
    char verb[16], dev[32];
    const char *rest = word(word(cmd, verb, sizeof verb), dev, sizeof dev);
    if (lstrcmpA(dev, "cdaudio")) return real_mciSendStringA(cmd, ret, size, cb);
    BOOL notify_flag = strstr(rest, "notify") != NULL;
    EnterCriticalSection(&g_lock);
    MCIERROR r;
    if (!lstrcmpA(verb, "open")) { g_open = TRUE; r = 0; if (ret && size) lstrcpynA(ret, "1", size); }
    else if (!g_open) r = MCIERR_INVALID_DEVICE_NAME;
    else r = string_command(verb, rest, ret, size, notify_flag ? cb : NULL);
    LeaveCriticalSection(&g_lock);
    log_trace("cdaudio: \"%s\" = %lu \"%s\"", cmd, r, ret && size && !r ? ret : "");
    return r;
}

/* the CD's auxiliary device, for the music volume */
#define AUX_ID 0
static DWORD g_aux_volume = 0xffffffff;

static UINT WINAPI my_auxGetNumDevs(void) { return 1; }

static MMRESULT WINAPI my_auxGetDevCapsA(UINT_PTR id, LPAUXCAPSA caps, UINT size)
{
    if (id != AUX_ID || !caps || size < sizeof *caps) return MMSYSERR_BADDEVICEID;
    ZeroMemory(caps, size);
    caps->wMid = 1;                     /* MM_MICROSOFT */
    lstrcpynA(caps->szPname, "CD Audio (music files)", sizeof caps->szPname);
    caps->wTechnology = AUXCAPS_CDAUDIO;
    caps->dwSupport = AUXCAPS_VOLUME | AUXCAPS_LRVOLUME;
    return MMSYSERR_NOERROR;
}

static MMRESULT WINAPI my_auxGetVolume(UINT id, LPDWORD v)
{
    if (id != AUX_ID) return MMSYSERR_BADDEVICEID;
    if (v) *v = g_aux_volume;
    return MMSYSERR_NOERROR;
}

static MMRESULT WINAPI my_auxSetVolume(UINT id, DWORD v)
{
    if (id != AUX_ID) return MMSYSERR_BADDEVICEID;
    g_aux_volume = v;
    /* the game's loudest step is 60000 */
    g_volume_game = (int)min(100, (DWORD)max(LOWORD(v), HIWORD(v)) * 100 / 60000);
    log_debug("cdaudio: volume %lu%%", (DWORD)g_volume_game);
    return MMSYSERR_NOERROR;
}

void cdaudio_set_volume(int percent)
{
    g_volume = max(0, min(100, percent));
}

void cdaudio_install(HMODULE game, const char *game_dir, int volume)
{
    wsprintfA(g_music_dir, "%s\\music", game_dir);
    g_volume = max(0, min(100, volume));
    InitializeCriticalSection(&g_lock);
    scan_disc();
    g_wake = CreateEventA(NULL, FALSE, FALSE, NULL);
    g_thread = CreateThread(NULL, 0, player, NULL, 0, NULL);
    SetThreadPriority(g_thread, THREAD_PRIORITY_ABOVE_NORMAL);
    hook_iat(game, "WINMM.dll", "mciSendStringA", my_mciSendStringA, (void **)&real_mciSendStringA);
    hook_iat(game, "WINMM.dll", "auxGetNumDevs", my_auxGetNumDevs, NULL);
    hook_iat(game, "WINMM.dll", "auxGetDevCapsA", my_auxGetDevCapsA, NULL);
    hook_iat(game, "WINMM.dll", "auxGetVolume", my_auxGetVolume, NULL);
    hook_iat(game, "WINMM.dll", "auxSetVolume", my_auxSetVolume, NULL);
}
