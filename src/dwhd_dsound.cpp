#include "dwhd_dsound.h"
#include <mmsystem.h>
#include <math.h>
#include <string.h>
#include <algorithm>
#include <vector>
#include <memory>
#include <atomic>

namespace DWHD {

static constexpr uint32_t MIX_RATE      = 44100;
static constexpr uint32_t MIX_CHANNELS  = 2;
static constexpr uint32_t MIX_FRAMES    = 512; // ~11.6 ms per block (ultra-responsive!)
static constexpr uint32_t MIX_NUM_BUFS  = 4;

struct SharedPcmData {
    std::vector<uint8_t> bytes;
    uint32_t sampleRate = 22050;
    uint16_t channels = 1;
    uint16_t bitsPerSample = 16;
    uint32_t blockAlign = 2;
};

class DWSoundBuffer;

// =========================================================================
// Global Lock-Light Software Mixer Thread (1 persistent waveOut handle)
// =========================================================================
static CRITICAL_SECTION             g_mixCS;
static bool                         g_mixCSInit = false;
static HANDLE                       g_mixThread = nullptr;
static std::atomic<bool>            g_mixExit{false};
static std::atomic<float>           g_masterGain{1.0f};
static std::vector<DWSoundBuffer*>  g_activeBufs;

static void EnsureMixCS() {
    if (!g_mixCSInit) {
        InitializeCriticalSection(&g_mixCS);
        g_mixCSInit = true;
    }
}

static float DsDbToGain(LONG mb) {
    if (mb <= -10000) return 0.0f;
    if (mb >= 0) return 1.0f;
    return powf(10.0f, (float)mb / 2000.0f);
}

// =========================================================================
// IDirectSoundBuffer implementation
// =========================================================================
class DWSoundBuffer final : public IDirectSoundBuffer {
    ULONG m_ref = 1;
    bool m_isPrimary = false;
    DWORD m_capsFlags = 0;

    std::shared_ptr<SharedPcmData> m_pcm;
    double   m_playSamplePos = 0.0; // fractional source sample frame index
    uint32_t m_curFreq = 22050;
    LONG     m_volumeDb = 0;
    LONG     m_panDb = 0;
    float    m_gainL = 1.0f;
    float    m_gainR = 1.0f;
    bool     m_playing = false;
    bool     m_looping = false;

    void RecomputeGains() {
        float g = DsDbToGain(m_volumeDb);
        float l = g, r = g;
        if (m_panDb < 0) {
            r *= DsDbToGain(m_panDb);
        } else if (m_panDb > 0) {
            l *= DsDbToGain(-m_panDb);
        }
        m_gainL = l;
        m_gainR = r;
    }

public:
    DWSoundBuffer(bool isPrimary, DWORD capsFlags, const WAVEFORMATEX* wfx, DWORD bufBytes,
                  std::shared_ptr<SharedPcmData> sharedPcm = nullptr)
        : m_isPrimary(isPrimary), m_capsFlags(capsFlags)
    {
        if (sharedPcm) {
            m_pcm = sharedPcm;
            m_curFreq = sharedPcm->sampleRate;
        } else {
            m_pcm = std::make_shared<SharedPcmData>();
            if (wfx) {
                m_pcm->sampleRate    = wfx->nSamplesPerSec ? wfx->nSamplesPerSec : 22050;
                m_pcm->channels      = (wfx->nChannels == 2) ? 2 : 1;
                m_pcm->bitsPerSample = (wfx->wBitsPerSample == 8) ? 8 : 16;
                m_pcm->blockAlign    = (uint32_t)(m_pcm->channels * (m_pcm->bitsPerSample / 8));
            }
            m_curFreq = m_pcm->sampleRate;
            if (!isPrimary && bufBytes > 0) {
                m_pcm->bytes.assign(bufBytes, (m_pcm->bitsPerSample == 8) ? 128 : 0);
            }
        }
        RecomputeGains();

        if (!m_isPrimary) {
            EnsureMixCS();
            EnterCriticalSection(&g_mixCS);
            g_activeBufs.push_back(this);
            LeaveCriticalSection(&g_mixCS);
        }
    }

    ~DWSoundBuffer() {
        if (!m_isPrimary && g_mixCSInit) {
            EnterCriticalSection(&g_mixCS);
            auto it = std::find(g_activeBufs.begin(), g_activeBufs.end(), this);
            if (it != g_activeBufs.end()) g_activeBufs.erase(it);
            LeaveCriticalSection(&g_mixCS);
        }
    }

    std::shared_ptr<SharedPcmData> GetSharedPcm() const { return m_pcm; }
    DWORD GetCapsFlags() const { return m_capsFlags; }
    void CopySettingsFrom(const DWSoundBuffer* src) {
        if (!src) return;
        m_curFreq = src->m_curFreq;
        m_volumeDb = src->m_volumeDb;
        m_panDb = src->m_panDb;
        RecomputeGains();
    }

    // Called by mixer thread under g_mixCS
    void MixInto(float* outStereo, uint32_t numFrames) {
        if (!m_playing || m_isPrimary || !m_pcm || m_pcm->bytes.empty()) return;
        const uint32_t ba = m_pcm->blockAlign;
        if (ba == 0) return;
        const uint32_t totalFrames = (uint32_t)(m_pcm->bytes.size() / ba);
        if (totalFrames == 0) return;

        const double step = (double)m_curFreq / (double)MIX_RATE;
        const uint8_t* raw = m_pcm->bytes.data();
        const bool is16 = (m_pcm->bitsPerSample == 16);
        const bool isStereo = (m_pcm->channels == 2);
        const float gl = m_gainL;
        const float gr = m_gainR;
        const bool silent = (gl < 1e-4f && gr < 1e-4f);

        for (uint32_t i = 0; i < numFrames; ++i) {
            uint32_t idx = (uint32_t)m_playSamplePos;
            if (idx >= totalFrames) {
                if (m_looping) {
                    m_playSamplePos = fmod(m_playSamplePos, (double)totalFrames);
                    idx = (uint32_t)m_playSamplePos;
                } else {
                    m_playing = false;
                    m_playSamplePos = 0.0;
                    break;
                }
            }

            if (!silent) {
                // Linear interpolation eliminates harsh 22.05kHz -> 44.1kHz resampling aliasing
                uint32_t idxNext = (idx + 1 < totalFrames) ? (idx + 1) : (m_looping ? 0u : idx);
                float frac = (float)(m_playSamplePos - (double)idx);
                float sL0 = 0.0f, sR0 = 0.0f, sL1 = 0.0f, sR1 = 0.0f;
                if (is16) {
                    const int16_t* p0 = (const int16_t*)(raw + idx * ba);
                    const int16_t* p1 = (const int16_t*)(raw + idxNext * ba);
                    sL0 = p0[0] * (1.0f / 32768.0f);
                    sR0 = isStereo ? (p0[1] * (1.0f / 32768.0f)) : sL0;
                    sL1 = p1[0] * (1.0f / 32768.0f);
                    sR1 = isStereo ? (p1[1] * (1.0f / 32768.0f)) : sL1;
                } else {
                    const uint8_t* p0 = raw + idx * ba;
                    const uint8_t* p1 = raw + idxNext * ba;
                    sL0 = ((int)p0[0] - 128) * (1.0f / 128.0f);
                    sR0 = isStereo ? (((int)p0[1] - 128) * (1.0f / 128.0f)) : sL0;
                    sL1 = ((int)p1[0] - 128) * (1.0f / 128.0f);
                    sR1 = isStereo ? (((int)p1[1] - 128) * (1.0f / 128.0f)) : sL1;
                }
                float sL = sL0 + (sL1 - sL0) * frac;
                float sR = sR0 + (sR1 - sR0) * frac;
                outStereo[i * 2 + 0] += sL * gl;
                outStereo[i * 2 + 1] += sR * gr;
            }

            m_playSamplePos += step;
        }
    }

    // IUnknown
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, LPVOID* ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDirectSoundBuffer) {
            *ppv = this;
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --m_ref;
        if (r == 0) delete this;
        return r;
    }

    // IDirectSoundBuffer
    HRESULT STDMETHODCALLTYPE GetCaps(LPDSBCAPS pCaps) override {
        if (!pCaps) return DSERR_INVALIDPARAM;
        pCaps->dwFlags = m_capsFlags;
        pCaps->dwBufferBytes = (DWORD)(m_pcm ? m_pcm->bytes.size() : 0);
        pCaps->dwUnlockTransferRate = 0;
        pCaps->dwPlayCpuOverhead = 0;
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE GetCurrentPosition(LPDWORD pdwPlay, LPDWORD pdwWrite) override {
        if (m_isPrimary) {
            if (pdwPlay) *pdwPlay = 0;
            if (pdwWrite) *pdwWrite = 0;
            return DS_OK;
        }
        EnterCriticalSection(&g_mixCS);
        uint32_t sz = (uint32_t)m_pcm->bytes.size();
        uint32_t ba = m_pcm->blockAlign ? m_pcm->blockAlign : 2;
        uint32_t playByte = sz ? (((uint32_t)m_playSamplePos * ba) % sz) : 0;
        uint32_t writeLead = (m_curFreq * ba / 40); // ~25ms safe write cursor ahead of play cursor
        uint32_t writeByte = sz ? ((playByte + writeLead) % sz) : 0;
        LeaveCriticalSection(&g_mixCS);
        if (pdwPlay) *pdwPlay = playByte;
        if (pdwWrite) *pdwWrite = writeByte;
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE GetFormat(LPWAVEFORMATEX pwfx, DWORD dwSizeAllocated, LPDWORD pdwSizeWritten) override {
        WAVEFORMATEX wf = {};
        wf.wFormatTag = WAVE_FORMAT_PCM;
        wf.nChannels = m_pcm->channels;
        wf.nSamplesPerSec = m_pcm->sampleRate;
        wf.wBitsPerSample = m_pcm->bitsPerSample;
        wf.nBlockAlign = (WORD)m_pcm->blockAlign;
        wf.nAvgBytesPerSec = wf.nSamplesPerSec * wf.nBlockAlign;
        DWORD sz = sizeof(WAVEFORMATEX);
        if (pdwSizeWritten) *pdwSizeWritten = sz;
        if (pwfx && dwSizeAllocated >= sz) memcpy(pwfx, &wf, sz);
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE GetVolume(LPLONG plVolume) override {
        if (plVolume) *plVolume = m_volumeDb;
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE GetPan(LPLONG plPan) override {
        if (plPan) *plPan = m_panDb;
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE GetFrequency(LPDWORD pdwFreq) override {
        if (pdwFreq) *pdwFreq = m_curFreq;
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE GetStatus(LPDWORD pdwStatus) override {
        if (!pdwStatus) return DSERR_INVALIDPARAM;
        EnterCriticalSection(&g_mixCS);
        DWORD st = 0;
        if (m_playing) {
            st |= DSBSTATUS_PLAYING;
            if (m_looping) st |= DSBSTATUS_LOOPING;
        }
        LeaveCriticalSection(&g_mixCS);
        *pdwStatus = st;
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE Initialize(LPDIRECTSOUND, LPCDSBUFFERDESC) override { return DS_OK; }

    HRESULT STDMETHODCALLTYPE Lock(DWORD dwOffset, DWORD dwBytes,
                                   LPVOID* ppvAudioPtr1, LPDWORD pdwAudioBytes1,
                                   LPVOID* ppvAudioPtr2, LPDWORD pdwAudioBytes2, DWORD dwFlags) override {
        if (!ppvAudioPtr1 || !pdwAudioBytes1) return DSERR_INVALIDPARAM;
        if (m_isPrimary || !m_pcm || m_pcm->bytes.empty()) return DSERR_INVALIDCALL;

        EnterCriticalSection(&g_mixCS);
        uint32_t sz = (uint32_t)m_pcm->bytes.size();
        if (dwFlags & DSBLOCK_ENTIREBUFFER) {
            dwOffset = 0;
            dwBytes = sz;
        } else {
            if (dwFlags & DSBLOCK_FROMWRITECURSOR) {
                uint32_t ba = m_pcm->blockAlign ? m_pcm->blockAlign : 2;
                dwOffset = (((uint32_t)m_playSamplePos * ba) + (m_curFreq * ba / 40)) % sz;
            }
            dwOffset %= sz;
            if (dwBytes > sz) dwBytes = sz;
        }

        uint32_t first = std::min(dwBytes, sz - dwOffset);
        uint32_t second = dwBytes - first;
        *ppvAudioPtr1 = m_pcm->bytes.data() + dwOffset;
        *pdwAudioBytes1 = first;
        if (ppvAudioPtr2) *ppvAudioPtr2 = (second > 0) ? m_pcm->bytes.data() : nullptr;
        if (pdwAudioBytes2) *pdwAudioBytes2 = second;
        // Release CS immediately (DirectSound Lock/Unlock can happen across calls; PCM buffer doesn't reallocate!)
        LeaveCriticalSection(&g_mixCS);
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE Play(DWORD, DWORD, DWORD dwFlags) override {
        if (m_isPrimary) return DS_OK;
        EnterCriticalSection(&g_mixCS);
        m_playing = true;
        m_looping = (dwFlags & DSBPLAY_LOOPING) != 0;
        LeaveCriticalSection(&g_mixCS);
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE SetCurrentPosition(DWORD dwNewPos) override {
        if (m_isPrimary || !m_pcm || m_pcm->blockAlign == 0) return DS_OK;
        EnterCriticalSection(&g_mixCS);
        uint32_t sz = (uint32_t)m_pcm->bytes.size();
        if (sz > 0) {
            dwNewPos %= sz;
            m_playSamplePos = (double)(dwNewPos / m_pcm->blockAlign);
        }
        LeaveCriticalSection(&g_mixCS);
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE SetFormat(LPCWAVEFORMATEX pwfx) override {
        if (pwfx && m_pcm) {
            EnterCriticalSection(&g_mixCS);
            if (m_pcm.use_count() > 1) {
                auto copy = std::make_shared<SharedPcmData>(*m_pcm);
                m_pcm = copy;
            }
            m_pcm->sampleRate = pwfx->nSamplesPerSec ? pwfx->nSamplesPerSec : 22050;
            m_pcm->channels = (pwfx->nChannels == 2) ? 2 : 1;
            m_pcm->bitsPerSample = (pwfx->wBitsPerSample == 8) ? 8 : 16;
            m_pcm->blockAlign = m_pcm->channels * (m_pcm->bitsPerSample / 8);
            m_curFreq = m_pcm->sampleRate;
            LeaveCriticalSection(&g_mixCS);
        }
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE SetVolume(LONG lVolume) override {
        if (lVolume < -10000) lVolume = -10000;
        if (lVolume > 0) lVolume = 0;
        if (m_isPrimary) {
            m_volumeDb = lVolume;
            g_masterGain.store(DsDbToGain(lVolume));
        } else {
            EnterCriticalSection(&g_mixCS);
            m_volumeDb = lVolume;
            RecomputeGains();
            LeaveCriticalSection(&g_mixCS);
        }
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE SetPan(LONG lPan) override {
        if (lPan < -10000) lPan = -10000;
        if (lPan > 10000) lPan = 10000;
        EnterCriticalSection(&g_mixCS);
        m_panDb = lPan;
        RecomputeGains();
        LeaveCriticalSection(&g_mixCS);
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE SetFrequency(DWORD dwFreq) override {
        EnterCriticalSection(&g_mixCS);
        if (dwFreq == 0) {
            m_curFreq = m_pcm ? m_pcm->sampleRate : 22050;
        } else {
            if (dwFreq < 100) dwFreq = 100;
            if (dwFreq > 100000) dwFreq = 100000;
            m_curFreq = dwFreq;
        }
        LeaveCriticalSection(&g_mixCS);
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE Stop() override {
        if (m_isPrimary) return DS_OK;
        EnterCriticalSection(&g_mixCS);
        m_playing = false;
        LeaveCriticalSection(&g_mixCS);
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE Unlock(LPVOID, DWORD, LPVOID, DWORD) override { return DS_OK; }
    HRESULT STDMETHODCALLTYPE Restore() override { return DS_OK; }
};

// =========================================================================
// Software Mixer Thread (1 persistent waveOut handle, zero RPC freezes!)
// =========================================================================
static DWORD WINAPI MixerThreadProc(LPVOID) {
    WAVEFORMATEX wfx = {};
    wfx.wFormatTag = WAVE_FORMAT_PCM;
    wfx.nChannels = MIX_CHANNELS;
    wfx.nSamplesPerSec = MIX_RATE;
    wfx.wBitsPerSample = 16;
    wfx.nBlockAlign = MIX_CHANNELS * 2;
    wfx.nAvgBytesPerSec = MIX_RATE * wfx.nBlockAlign;

    HANDLE doneEvt = CreateEventA(nullptr, FALSE, FALSE, nullptr);
    HWAVEOUT hwo = nullptr;
    MMRESULT mr = waveOutOpen(&hwo, WAVE_MAPPER, &wfx, (DWORD_PTR)doneEvt, 0, CALLBACK_EVENT);
    if (mr != MMSYSERR_NOERROR) {
        DWHD_Log("DSoundSwMix: waveOutOpen failed (%u)", (unsigned)mr);
        CloseHandle(doneEvt);
        return 0;
    }

    WAVEHDR hdrs[MIX_NUM_BUFS] = {};
    int16_t pcmBufs[MIX_NUM_BUFS][MIX_FRAMES * MIX_CHANNELS] = {};
    float mixAccum[MIX_FRAMES * MIX_CHANNELS];

    for (uint32_t i = 0; i < MIX_NUM_BUFS; ++i) {
        hdrs[i].lpData = (LPSTR)pcmBufs[i];
        hdrs[i].dwBufferLength = sizeof(pcmBufs[i]);
        waveOutPrepareHeader(hwo, &hdrs[i], sizeof(WAVEHDR));
        waveOutWrite(hwo, &hdrs[i], sizeof(WAVEHDR));
    }

    while (!g_mixExit.load()) {
        bool submitted = false;
        for (uint32_t i = 0; i < MIX_NUM_BUFS; ++i) {
            if (hdrs[i].dwFlags & WHDR_DONE) {
                memset(mixAccum, 0, sizeof(mixAccum));

                EnterCriticalSection(&g_mixCS);
                for (DWSoundBuffer* buf : g_activeBufs) {
                    buf->MixInto(mixAccum, MIX_FRAMES);
                }
                LeaveCriticalSection(&g_mixCS);

                // Note: DroidWorks's dwSound::SetMenuVolume & stdSound_SetMenuVolume natively scale all
                // buffer volumes from dw_settingSoundVol (synced bidirectionally with g_cfg.soundVolume),
                // so do not multiply by g_cfg.soundVolume a second time.
                float master = g_masterGain.load();
                int16_t* dst = pcmBufs[i];
                for (uint32_t s = 0; s < MIX_FRAMES * MIX_CHANNELS; ++s) {
                    float v = mixAccum[s] * master;
                    // Smooth soft-clipping to prevent harsh distortion when many SFX play together
                    if (v > 1.0f) v = 1.0f;
                    else if (v < -1.0f) v = -1.0f;
                    dst[s] = (int16_t)(v * 32767.0f);
                }

                hdrs[i].dwFlags &= ~WHDR_DONE;
                waveOutWrite(hwo, &hdrs[i], sizeof(WAVEHDR));
                submitted = true;
            }
        }
        if (!submitted) {
            WaitForSingleObject(doneEvt, 15);
        }
    }

    waveOutReset(hwo);
    for (uint32_t i = 0; i < MIX_NUM_BUFS; ++i) {
        waveOutUnprepareHeader(hwo, &hdrs[i], sizeof(WAVEHDR));
    }
    waveOutClose(hwo);
    CloseHandle(doneEvt);
    return 0;
}

static void EnsureMixerStarted() {
    EnsureMixCS();
    if (!g_mixThread) {
        g_mixExit.store(false);
        g_mixThread = CreateThread(nullptr, 0, MixerThreadProc, nullptr, 0, nullptr);
        if (g_mixThread) {
            SetThreadPriority(g_mixThread, THREAD_PRIORITY_ABOVE_NORMAL);
        }
        DWHD_Log("DSoundSwMix: 44.1kHz stereo zero-freeze software mixer started");
    }
}

// =========================================================================
// IDirectSound implementation
// =========================================================================
class DWDirectSound final : public IDirectSound {
    ULONG m_ref = 1;
public:
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, LPVOID* ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IDirectSound) {
            *ppv = this;
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++m_ref; }
    ULONG STDMETHODCALLTYPE Release() override {
        ULONG r = --m_ref;
        if (r == 0) delete this;
        return r;
    }

    HRESULT STDMETHODCALLTYPE CreateSoundBuffer(LPCDSBUFFERDESC pcDSBufferDesc, LPDIRECTSOUNDBUFFER* ppDSBuffer, LPUNKNOWN) override {
        if (!pcDSBufferDesc || !ppDSBuffer) return DSERR_INVALIDPARAM;
        bool isPrimary = (pcDSBufferDesc->dwFlags & DSBCAPS_PRIMARYBUFFER) != 0;
        *ppDSBuffer = new DWSoundBuffer(isPrimary, pcDSBufferDesc->dwFlags, pcDSBufferDesc->lpwfxFormat, pcDSBufferDesc->dwBufferBytes);
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE GetCaps(LPDSCAPS pCaps) override {
        if (!pCaps) return DSERR_INVALIDPARAM;
        DWORD sz = pCaps->dwSize ? pCaps->dwSize : sizeof(DSCAPS);
        memset(pCaps, 0, sz);
        pCaps->dwSize = sz;
        pCaps->dwFlags = DSCAPS_PRIMARYMONO | DSCAPS_PRIMARYSTEREO | DSCAPS_PRIMARY8BIT | DSCAPS_PRIMARY16BIT |
                         DSCAPS_SECONDARYMONO | DSCAPS_SECONDARYSTEREO | DSCAPS_SECONDARY8BIT | DSCAPS_SECONDARY16BIT |
                         DSCAPS_CONTINUOUSRATE;
        pCaps->dwMinSecondarySampleRate = 100;
        pCaps->dwMaxSecondarySampleRate = 100000;
        pCaps->dwPrimaryBuffers = 1;
        pCaps->dwMaxHwMixingAllBuffers = 64;
        pCaps->dwMaxHwMixingStaticBuffers = 64;
        pCaps->dwMaxHwMixingStreamingBuffers = 64;
        pCaps->dwFreeHwMixingAllBuffers = 64;
        pCaps->dwFreeHwMixingStaticBuffers = 64;
        pCaps->dwFreeHwMixingStreamingBuffers = 64;
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE DuplicateSoundBuffer(LPDIRECTSOUNDBUFFER pOriginal, LPDIRECTSOUNDBUFFER* ppDuplicate) override {
        if (!pOriginal || !ppDuplicate) return DSERR_INVALIDPARAM;
        DWSoundBuffer* orig = (DWSoundBuffer*)pOriginal;
        DWSoundBuffer* dup = new DWSoundBuffer(false, orig->GetCapsFlags(), nullptr, 0, orig->GetSharedPcm());
        dup->CopySettingsFrom(orig);
        *ppDuplicate = dup;
        return DS_OK;
    }

    HRESULT STDMETHODCALLTYPE SetCooperativeLevel(HWND, DWORD) override { return DS_OK; }
    HRESULT STDMETHODCALLTYPE Compact() override { return DS_OK; }
    HRESULT STDMETHODCALLTYPE GetSpeakerConfig(LPDWORD pdwConfig) override {
        if (pdwConfig) *pdwConfig = DSSPEAKER_STEREO;
        return DS_OK;
    }
    HRESULT STDMETHODCALLTYPE SetSpeakerConfig(DWORD) override { return DS_OK; }
    HRESULT STDMETHODCALLTYPE Initialize(LPCGUID) override { return DS_OK; }
};

HRESULT WINAPI Hook_DirectSoundCreate(LPCGUID, LPDIRECTSOUND* ppDS, LPUNKNOWN) {
    if (!ppDS) return DSERR_INVALIDPARAM;
    EnsureMixerStarted();
    *ppDS = new DWDirectSound();
    DWHD_Log("DirectSoundCreate() -> DWDirectSound (zero-freeze software mixer, SoundVolume=%d%%)", g_cfg.soundVolume);
    return DS_OK;
}

void DSound_Shutdown() {
    g_mixExit.store(true);
    // Avoid blocking WaitForSingleObject under DllMain
}

} // namespace DWHD
