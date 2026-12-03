/* sndPlaySound plays one sound at a time: every new effect cuts the one before. We play the game's WAV files
   with XAudio2 instead, one voice per effect, so they overlap. [Sound] Mix=0 in RATS.INI, or no XAudio2,
   gives the original behaviour. */
#include "common.h"
#include <mmsystem.h>
#include <xaudio2.h>
#include <stdlib.h>

#define MAX_VOICES 24       /* all effects at once */
#define MAX_SAME 4          /* copies of one effect at once: the oldest stops */

typedef struct {
    char name[MAX_PATH];
    WAVEFORMATEX fmt;       /* 16-bit PCM */
    BYTE *data;
    UINT32 size;
} Wave;

typedef struct {
    IXAudio2SourceVoice *voice;
    const Wave *wave;
    DWORD started;
} Playing;

static BOOL g_tried, g_ok;
static IXAudio2 *g_xa;
static IXAudio2MasteringVoice *g_master;
static Wave g_waves[32];
static int g_nwaves;
static Playing g_playing[MAX_VOICES];

static BOOL start(void)
{
    if (g_tried) return g_ok;
    g_tried = TRUE;
    if (!GetPrivateProfileIntA("Sound", "Mix", 1, g_ini)) {
        log_line("sound: mixing off, sndPlaySound as the original");
        return FALSE;
    }
    HMODULE m = LoadLibraryA("XAudio2_9.dll");
    HRESULT (WINAPI *create)(IXAudio2 **, UINT32, XAUDIO2_PROCESSOR) =
        m ? (void *)GetProcAddress(m, "XAudio2Create") : NULL;
    HRESULT hr = create ? create(&g_xa, 0, XAUDIO2_DEFAULT_PROCESSOR) : E_FAIL;
    if (SUCCEEDED(hr)) hr = IXAudio2_CreateMasteringVoice(g_xa, &g_master, 0, 0, 0, NULL, NULL, AudioCategory_GameEffects);
    if (FAILED(hr)) {
        log_line("sound: XAudio2 not available (0x%08lx), sndPlaySound as the original", hr);
        return FALSE;
    }
    log_line("sound: XAudio2 mixing");
    g_ok = TRUE;
    return TRUE;
}

/* RIFF WAVE, PCM 8 or 16 bit -> 16-bit PCM in memory */
static const Wave *load(const char *path)
{
    for (int i = 0; i < g_nwaves; i++)
        if (!lstrcmpiA(g_waves[i].name, path)) return &g_waves[i];
    if (g_nwaves == ARRAYSIZE(g_waves)) return NULL;
    HANDLE f = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
    if (f == INVALID_HANDLE_VALUE) return NULL;
    DWORD size = GetFileSize(f, NULL), got = 0;
    BYTE *file = malloc(size);
    if (file) ReadFile(f, file, size, &got, NULL);
    CloseHandle(f);
    if (!file || got != size || size < 12 || memcmp(file, "RIFF", 4) || memcmp(file + 8, "WAVE", 4)) {
        free(file);
        return NULL;
    }
    const PCMWAVEFORMAT *pcm = NULL;
    const BYTE *data = NULL;
    DWORD data_size = 0;
    for (DWORD p = 12; p + 8 <= size;) {
        DWORD n = *(const DWORD *)(file + p + 4);
        if (n > size - p - 8) n = size - p - 8;     /* some old files lie about the last chunk */
        if (!memcmp(file + p, "fmt ", 4) && n >= sizeof(PCMWAVEFORMAT)) pcm = (const PCMWAVEFORMAT *)(file + p + 8);
        if (!memcmp(file + p, "data", 4)) {
            data = file + p + 8;
            data_size = n;
        }
        p += 8 + n + (n & 1);
    }
    Wave *w = &g_waves[g_nwaves];
    if (!pcm || !data || pcm->wf.wFormatTag != WAVE_FORMAT_PCM || (pcm->wBitsPerSample != 8 && pcm->wBitsPerSample != 16)) {
        log_line("sound: %s is not 8 or 16-bit PCM", path);
        free(file);
        return NULL;
    }
    int ch = pcm->wf.nChannels;
    if (pcm->wBitsPerSample == 8) {
        w->size = data_size * 2;
        w->data = malloc(w->size);
        for (DWORD i = 0; w->data && i < data_size; i++) ((short *)w->data)[i] = (short)((data[i] - 128) << 8);
    } else {
        w->size = data_size & ~1u;
        w->data = malloc(w->size);
        if (w->data) memcpy(w->data, data, w->size);
    }
    free(file);
    if (!w->data) return NULL;
    w->fmt.wFormatTag = WAVE_FORMAT_PCM;
    w->fmt.nChannels = (WORD)ch;
    w->fmt.nSamplesPerSec = pcm->wf.nSamplesPerSec;
    w->fmt.wBitsPerSample = 16;
    w->fmt.nBlockAlign = (WORD)(2 * ch);
    w->fmt.nAvgBytesPerSec = w->fmt.nSamplesPerSec * w->fmt.nBlockAlign;
    lstrcpynA(w->name, path, MAX_PATH);
    g_nwaves++;
    log_debug("sound: loaded %s, %lu Hz, %d ch, %u bytes", path, w->fmt.nSamplesPerSec, ch, w->size);
    return w;
}

static void stop(Playing *p)
{
    IXAudio2SourceVoice_DestroyVoice(p->voice);
    p->voice = NULL;
}

static void reap(void)
{
    for (int i = 0; i < MAX_VOICES; i++) {
        if (!g_playing[i].voice) continue;
        XAUDIO2_VOICE_STATE st;
        IXAudio2SourceVoice_GetState(g_playing[i].voice, &st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
        if (!st.BuffersQueued) stop(&g_playing[i]);
    }
}

/* oldest voice among those playing w (or any, w NULL); free slot first */
static Playing *slot_for(const Wave *w)
{
    Playing *free_slot = NULL, *oldest = NULL;
    int same = 0;
    for (int i = 0; i < MAX_VOICES; i++) {
        Playing *p = &g_playing[i];
        if (!p->voice) {
            if (!free_slot) free_slot = p;
            continue;
        }
        if (p->wave == w) {
            same++;
            if (!oldest || p->started - oldest->started > 0x80000000u) oldest = p;
        }
    }
    if (same >= MAX_SAME && oldest) {
        stop(oldest);
        return oldest;
    }
    if (free_slot) return free_slot;
    oldest = &g_playing[0];
    for (int i = 1; i < MAX_VOICES; i++)
        if (g_playing[i].started - oldest->started > 0x80000000u) oldest = &g_playing[i];
    stop(oldest);
    return oldest;
}

/* TRUE when the sound was handled here; FALSE: let the system sndPlaySound do it */
BOOL sound_play(const char *path, UINT flags)
{
    if (!start()) return FALSE;
    if (!path) {                    /* stop everything */
        for (int i = 0; i < MAX_VOICES; i++) if (g_playing[i].voice) stop(&g_playing[i]);
        return TRUE;
    }
    if (flags & (SND_MEMORY | SND_LOOP | SND_ALIAS)) return FALSE;
    const Wave *w = load(path);
    if (!w) return FALSE;
    reap();
    Playing *p = slot_for(w);
    if (FAILED(IXAudio2_CreateSourceVoice(g_xa, &p->voice, &w->fmt, 0, XAUDIO2_DEFAULT_FREQ_RATIO, NULL, NULL, NULL))) {
        p->voice = NULL;
        return FALSE;
    }
    XAUDIO2_BUFFER buf = { XAUDIO2_END_OF_STREAM, w->size, w->data };
    IXAudio2SourceVoice_SubmitSourceBuffer(p->voice, &buf, NULL);
    IXAudio2SourceVoice_Start(p->voice, 0, XAUDIO2_COMMIT_NOW);
    p->wave = w;
    p->started = GetTickCount();
    if (!(flags & SND_ASYNC)) {     /* synchronous: wait for the end like sndPlaySound */
        XAUDIO2_VOICE_STATE st;
        do {
            Sleep(5);
            IXAudio2SourceVoice_GetState(p->voice, &st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
        } while (st.BuffersQueued);
    }
    return TRUE;
}
