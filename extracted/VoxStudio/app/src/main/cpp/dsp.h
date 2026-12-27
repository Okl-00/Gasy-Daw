// DSP portable (aucune dépendance Android). Temps réel : aucune allocation dans process().
#pragma once
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <vector>

namespace vox {
constexpr float kPi = 3.14159265358979f;
inline float db2lin(float d) { return std::pow(10.f, d * 0.05f); }
inline float lin2db(float x) { return 20.f * std::log10(std::max(x, 1e-9f)); }
inline float coefMs(float ms, float sr) { return std::exp(-1.f / (std::max(ms, 0.01f) * 0.001f * sr)); }

inline void enableFlushToZero() {
#if defined(__aarch64__)
    uint64_t r; asm volatile("mrs %0, fpcr" : "=r"(r)); asm volatile("msr fpcr, %0" :: "r"(r | (1u << 24)));
#elif defined(__arm__) && defined(__ARM_FP)
    uint32_t r; asm volatile("vmrs %0, fpscr" : "=r"(r)); asm volatile("vmsr fpscr, %0" :: "r"(r | (1u << 24)));
#endif
}

struct Biquad {  // formules RBJ, forme transposée II
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    enum Type { HighPass, BandPass, Peak, LowShelf, HighShelf };
    void set(Type t, float sr, float f, float q, float gainDb = 0) {
        f = std::clamp(f, 10.f, sr * 0.45f);
        float w = 2 * kPi * f / sr, c = std::cos(w), s = std::sin(w), al = s / (2 * q);
        float A = std::pow(10.f, gainDb / 40), k = 2 * std::sqrt(A) * al, a0 = 1;
        switch (t) {
            case HighPass: b0 = (1+c)/2; b1 = -(1+c); b2 = b0; a0 = 1+al; a1 = -2*c; a2 = 1-al; break;
            case BandPass: b0 = al; b1 = 0; b2 = -al; a0 = 1+al; a1 = -2*c; a2 = 1-al; break;
            case Peak:     b0 = 1+al*A; b1 = -2*c; b2 = 1-al*A; a0 = 1+al/A; a1 = -2*c; a2 = 1-al/A; break;
            case LowShelf:
                b0 = A*((A+1)-(A-1)*c+k); b1 = 2*A*((A-1)-(A+1)*c); b2 = A*((A+1)-(A-1)*c-k);
                a0 = (A+1)+(A-1)*c+k; a1 = -2*((A-1)+(A+1)*c); a2 = (A+1)+(A-1)*c-k; break;
            case HighShelf:
                b0 = A*((A+1)+(A-1)*c+k); b1 = -2*A*((A-1)+(A+1)*c); b2 = A*((A+1)+(A-1)*c-k);
                a0 = (A+1)-(A-1)*c+k; a1 = 2*((A-1)-(A+1)*c); a2 = (A+1)-(A-1)*c-k; break;
        }
        b0 /= a0; b1 /= a0; b2 /= a0; a1 /= a0; a2 /= a0;
    }
    float run(float x) { float y = b0*x + z1; z1 = b1*x - a1*y + z2; z2 = b2*x - a2*y; return y; }
    void reset() { z1 = z2 = 0; }
};

struct Envelope {
    float v = 0, a = 0, r = 0;
    void set(float atkMs, float relMs, float sr) { a = coefMs(atkMs, sr); r = coefMs(relMs, sr); }
    float run(float x) { float c = x > v ? a : r; v = x + c * (v - x); return v; }
};

// Détecteur YIN sur signal décimé par 2.
struct PitchDetector {
    static constexpr int W = 512, MAXTAU = 360, N = W + MAXTAU;
    float ring[N] = {}, buf[N] = {}, d[MAXTAU] = {}, half = 0, freq = 0, sr = 24000;
    int w = 0, odd = 0, count = 0;
    void prepare(float fullRate) { sr = fullRate / 2; reset(); }
    void reset() { std::memset(ring, 0, sizeof ring); w = odd = count = 0; freq = 0; half = 0; }
    bool push(float x) {  // true quand une nouvelle estimation est disponible
        if ((odd ^= 1)) { half = x; return false; }
        ring[w] = 0.5f * (half + x); w = (w + 1) % N;
        if (++count < 256) return false;
        count = 0; analyse(); return true;
    }
    void analyse() {
        for (int i = 0; i < N; ++i) buf[i] = ring[(w + i) % N];
        float energy = 0; for (int i = 0; i < W; ++i) energy += buf[i] * buf[i];
        freq = 0; if (energy / W < 1e-5f) return;
        int minTau = std::max(2, int(sr / 1000)), maxTau = std::min(MAXTAU - 1, int(sr / 70));
        float run = 0; d[0] = 1;
        for (int t = 1; t <= maxTau; ++t) {
            float s = 0; for (int i = 0; i < W; ++i) { float e = buf[i] - buf[i + t]; s += e * e; }
            run += s; d[t] = run > 0 ? s * t / run : 1;
        }
        for (int t = minTau; t < maxTau; ++t) if (d[t] < 0.15f) {
            while (t + 1 < maxTau && d[t + 1] < d[t]) ++t;
            float den = d[t-1] - 2*d[t] + d[t+1];
            float off = std::fabs(den) > 1e-9f ? 0.5f * (d[t-1] - d[t+1]) / den : 0;
            freq = sr / (t + off); return;
        }
    }
};

// Correction de hauteur : YIN + décaleur à ligne à retard synchrone à la période.
struct PitchCorrector {
    static constexpr int SIZE = 8192;
    float ring[SIZE] = {}, sr = 48000, phase = 0.5f, win = 960, targetWin = 960;
    float semis = 0, targetSemis = 0, ratio = 1;
    int w = 0, key = 0, scale = 0; float amount = 1, speedMs = 30;
    PitchDetector det;
    void prepare(float s) { sr = s; det.prepare(s); reset(); }
    void reset() { std::memset(ring, 0, sizeof ring); det.reset(); w = 0; phase = 0.5f; semis = targetSemis = 0; ratio = 1; }
    static bool inScale(int pc, int key, int scale) {
        static const int maj[12] = {1,0,1,0,1,1,0,1,0,1,0,1}, mn[12] = {1,0,1,1,0,1,0,1,1,0,1,0};
        int rel = ((pc - key) % 12 + 12) % 12;
        return scale == 0 || (scale == 1 ? maj[rel] : mn[rel]);
    }
    void retarget() {
        if (det.freq <= 0) { targetSemis = 0; return; }
        float midi = 69 + 12 * std::log2(det.freq / 440);
        int base = int(std::lround(midi)); float best = 99;
        for (int n = base - 2; n <= base + 2; ++n)
            if (inScale(((n % 12) + 12) % 12, key, scale) && std::fabs(n - midi) < std::fabs(best)) best = n - midi;
        targetSemis = best * amount;
        targetWin = std::clamp(2 * sr / det.freq, 96.f, 2800.f);
    }
    float tap(float delay) const {
        float p = w - delay; if (p < 0) p += SIZE;
        int i = int(p); float f = p - i;
        return ring[i % SIZE] * (1 - f) + ring[(i + 1) % SIZE] * f;
    }
    void process(float* x, int n) {
        float smooth = coefMs(speedMs, sr);
        for (int i = 0; i < n; ++i) {
            ring[w] = x[i];
            if (det.push(x[i])) retarget();
            semis = targetSemis + smooth * (semis - targetSemis);
            if ((i & 15) == 0) ratio = std::pow(2.f, semis / 12);
            win += 0.001f * (targetWin - win);
            if (det.freq > 0) { phase += (1 - ratio) / win; phase -= std::floor(phase); }
            else phase += 0.002f * (0.5f - phase);  // non voisé : revient à une seule tête de lecture
            float p2 = phase + 0.5f; p2 -= std::floor(p2);
            float g = std::sin(kPi * phase); g *= g;
            x[i] = g * tap(phase * win + 2) + (1 - g) * tap(p2 * win + 2);
            w = (w + 1) % SIZE;
        }
    }
};

// Auto-Key : profils de Krumhansl. Retour 0..11 majeur, 12..23 mineur, -1 inconnu.
inline int estimateKey(const float hist[12]) {
    static const float maj[12] = {6.35f,2.23f,3.48f,2.33f,4.38f,4.09f,2.52f,5.19f,2.39f,3.66f,2.29f,2.88f};
    static const float mn[12]  = {6.33f,2.68f,3.52f,5.38f,2.60f,3.53f,2.54f,4.75f,3.98f,2.69f,3.34f,3.17f};
    float mh = 0; for (int i = 0; i < 12; ++i) mh += hist[i] / 12;
    int best = -1; float bestR = 0;
    for (int m = 0; m < 2; ++m) for (int k = 0; k < 12; ++k) {
        const float* p = m ? mn : maj;
        float mp = 0; for (int i = 0; i < 12; ++i) mp += p[i] / 12;
        float num = 0, a = 0, b = 0;
        for (int i = 0; i < 12; ++i) { float x = hist[(i + k) % 12] - mh, y = p[i] - mp; num += x*y; a += x*x; b += y*y; }
        float r = a > 0 ? num / std::sqrt(a * b) : 0;
        if (r > bestR) { bestR = r; best = m * 12 + k; }
    }
    return best;
}

struct DelayLine {
    std::vector<float> b; int w = 0;
    void prepare(int n) { b.assign(std::max(n, 2), 0.f); w = 0; }
    float read(int d) const { int n = int(b.size()); int i = w - std::clamp(d, 1, n - 1); return b[i < 0 ? i + n : i]; }
    void write(float x) { b[w] = x; if (++w >= int(b.size())) w = 0; }
    void reset() { std::fill(b.begin(), b.end(), 0.f); }
};

struct Reverb {  // type Freeverb : 4 peignes + 2 passe-tout par canal
    DelayLine comb[2][4], ap[2][2]; int cl[2][4] = {}, al[2][2] = {}; float lp[2][4] = {};
    void prepare(float sr) {
        static const int C[4] = {1116, 1277, 1422, 1557}, A[2] = {556, 341};
        for (int c = 0; c < 2; ++c) {
            for (int i = 0; i < 4; ++i) { cl[c][i] = int((C[i] + c*23) * sr / 44100); comb[c][i].prepare(cl[c][i] + 1); lp[c][i] = 0; }
            for (int i = 0; i < 2; ++i) { al[c][i] = int((A[i] + c*23) * sr / 44100); ap[c][i].prepare(al[c][i] + 1); }
        }
    }
    void reset() { for (int c = 0; c < 2; ++c) { for (int i = 0; i < 4; ++i) { comb[c][i].reset(); lp[c][i] = 0; } for (auto& a : ap[c]) a.reset(); } }
    float run(int c, float in, float size, float damp) {
        float out = 0, fb = 0.7f + 0.28f * size;
        for (int i = 0; i < 4; ++i) {
            float y = comb[c][i].read(cl[c][i]);
            lp[c][i] = y * (1 - damp * 0.4f) + lp[c][i] * damp * 0.4f;
            comb[c][i].write(in * 0.12f + lp[c][i] * fb); out += y;
        }
        for (int i = 0; i < 2; ++i) { float y = ap[c][i].read(al[c][i]); ap[c][i].write(out + y * 0.5f); out = y - out; }
        return out;
    }
};

// L'ordre de cette liste est recopié dans Params.kt.
enum Param {
    GATE_ON, GATE_THR, TUNE_ON, TUNE_KEY, TUNE_SCALE, TUNE_AMT, TUNE_SPEED,
    EQ_ON, HPF_F, LOW_DB, HIGH_DB, PEAK_F, PEAK_Q, PEAK_DB,
    DYN_ON, DYN_F, DYN_THR, DYN_RANGE, DEESS_ON, DEESS_F, DEESS_THR,
    COMP_ON, COMP_THR, COMP_RATIO, COMP_ATK, COMP_REL, COMP_MAKEUP,
    LEVEL_ON, LEVEL_AMT, SAT_ON, SAT_DRIVE, AIR_ON, AIR_AMT, CHOIR_ON, CHOIR_MIX,
    DLY_ON, DLY_MS, DLY_FB, DLY_MIX, REV_ON, REV_SIZE, REV_DAMP, REV_MIX,
    LIM_ON, LIM_CEIL, PARAM_COUNT
};
constexpr float kDefaults[PARAM_COUNT] = {
    0,-50, 0,0,1,1,30,  0,80,0,0,1000,1,0,  0,3000,-25,6, 0,6500,-28,
    0,-18,3,10,120,0,  0,0.5f, 0,6, 0,0.3f, 0,0.4f,
    0,300,0.3f,0.2f, 0,0.6f,0.5f,0.2f,  0,-1 };

class ChannelStrip {
public:
    std::atomic<float> params[PARAM_COUNT];
    ChannelStrip() { for (int i = 0; i < PARAM_COUNT; ++i) params[i] = kDefaults[i]; }
    void prepare(float s) {
        sr = s; tune.prepare(s); rev.prepare(s);
        for (int c = 0; c < 2; ++c) { dly[c].prepare(int(s * 1.01f)); cho[c].prepare(int(s * 0.05f)); }
        reset();
    }
    void reset() {
        for (int c = 0; c < 2; ++c) { for (auto& f : eq[c]) f.reset(); dynF[c].reset(); dynDet[c].reset();
            essHp[c].reset(); airHp[c].reset(); dly[c].reset(); cho[c].reset(); }
        tune.reset(); rev.reset();
        gateEnv = dynEnv = essEnv = compEnv = levEnv = Envelope(); gateGain = 1; levGain = 1; limGain = 1; lfo = 0;
    }
    // mono=true : source mono, les traitements de voix ne tournent qu'une fois.
    void process(float* l, float* r, int n, bool mono) {
        float p[PARAM_COUNT]; for (int i = 0; i < PARAM_COUNT; ++i) p[i] = params[i].load(std::memory_order_relaxed);
        float* ch[2] = {l, r}; const int nc = mono ? 1 : 2;
        if (p[GATE_ON] > 0.5f) {  // réducteur de bruit par expansion vers le bas
            gateEnv.set(2, 80, sr); float open = coefMs(3, sr), close = coefMs(150, sr), thr = db2lin(p[GATE_THR]);
            for (int i = 0; i < n; ++i) {
                float e = gateEnv.run(peak(ch, nc, i)), t = e > thr ? 1.f : 0.1f;
                gateGain = t + (t > gateGain ? open : close) * (gateGain - t);
                for (int c = 0; c < nc; ++c) ch[c][i] *= gateGain;
            }
        }
        if (p[TUNE_ON] > 0.5f && mono) {
            tune.key = int(p[TUNE_KEY]); tune.scale = int(p[TUNE_SCALE]); tune.amount = p[TUNE_AMT]; tune.speedMs = p[TUNE_SPEED];
            tune.process(l, n);
        }
        if (p[EQ_ON] > 0.5f) for (int c = 0; c < nc; ++c) {
            eq[c][0].set(Biquad::HighPass, sr, p[HPF_F], 0.707f);
            eq[c][1].set(Biquad::LowShelf, sr, 200, 0.707f, p[LOW_DB]);
            eq[c][2].set(Biquad::HighShelf, sr, 5000, 0.707f, p[HIGH_DB]);
            eq[c][3].set(Biquad::Peak, sr, p[PEAK_F], p[PEAK_Q], p[PEAK_DB]);
            for (int i = 0; i < n; ++i) for (auto& f : eq[c]) ch[c][i] = f.run(ch[c][i]);
        }
        if (p[DYN_ON] > 0.5f) {  // EQ dynamique
            dynEnv.set(5, 90, sr);
            for (int c = 0; c < nc; ++c) dynDet[c].set(Biquad::BandPass, sr, p[DYN_F], 1.5f);
            for (int s = 0; s < n; s += 32) {
                int e = std::min(n, s + 32);
                float cut = std::clamp(lin2db(dynEnv.v) - p[DYN_THR], 0.f, p[DYN_RANGE]);
                for (int c = 0; c < nc; ++c) dynF[c].set(Biquad::Peak, sr, p[DYN_F], 1.5f, -cut);
                for (int i = s; i < e; ++i) {
                    float det = 0;
                    for (int c = 0; c < nc; ++c) { det = std::max(det, std::fabs(dynDet[c].run(ch[c][i]))); ch[c][i] = dynF[c].run(ch[c][i]); }
                    dynEnv.run(det);
                }
            }
        }
        if (p[DEESS_ON] > 0.5f) {
            essEnv.set(1, 60, sr);
            for (int c = 0; c < nc; ++c) essHp[c].set(Biquad::HighPass, sr, p[DEESS_F], 0.707f);
            for (int i = 0; i < n; ++i) {
                float h[2] = {0, 0}, det = 0;
                for (int c = 0; c < nc; ++c) { h[c] = essHp[c].run(ch[c][i]); det = std::max(det, std::fabs(h[c])); }
                float over = std::clamp(lin2db(essEnv.run(det)) - p[DEESS_THR], 0.f, 12.f), k = 1 - db2lin(-over);
                for (int c = 0; c < nc; ++c) ch[c][i] -= k * h[c];
            }
        }
        if (p[COMP_ON] > 0.5f) {
            compEnv.set(p[COMP_ATK], p[COMP_REL], sr);
            float slope = 1 - 1 / std::max(p[COMP_RATIO], 1.f), mk = db2lin(p[COMP_MAKEUP]);
            for (int i = 0; i < n; ++i) {
                float over = lin2db(compEnv.run(peak(ch, nc, i))) - p[COMP_THR];
                float g = over > 0 ? db2lin(-over * slope) * mk : mk;
                for (int c = 0; c < nc; ++c) ch[c][i] *= g;
            }
        }
        if (p[LEVEL_ON] > 0.5f) {  // niveleur vocal à un bouton
            levEnv.set(30, 300, sr); float amt = p[LEVEL_AMT], sm = coefMs(80, sr);
            for (int i = 0; i < n; ++i) {
                float db = lin2db(levEnv.run(peak(ch, nc, i)));
                float want = db > -55 ? db2lin(std::clamp((-12 - db) * amt, -18.f, 12.f)) : 1.f;
                levGain = want + sm * (levGain - want);
                for (int c = 0; c < nc; ++c) ch[c][i] *= levGain;
            }
        }
        if (p[SAT_ON] > 0.5f) {
            float d = db2lin(p[SAT_DRIVE]), norm = 1 / std::tanh(d);
            for (int c = 0; c < nc; ++c) for (int i = 0; i < n; ++i) ch[c][i] = std::tanh(d * ch[c][i]) * norm * 0.9f;
        }
        if (p[AIR_ON] > 0.5f) for (int c = 0; c < nc; ++c) {  // enhancer : harmoniques aiguës
            airHp[c].set(Biquad::HighPass, sr, 3500, 0.707f);
            for (int i = 0; i < n; ++i) ch[c][i] += p[AIR_AMT] * std::tanh(3 * airHp[c].run(ch[c][i])) * 0.33f;
        }
        if (mono) std::memcpy(r, l, n * sizeof(float));
        if (p[CHOIR_ON] > 0.5f) {  // 3 voix désaccordées par retard modulé
            for (int i = 0; i < n; ++i) {
                lfo += 1 / sr; if (lfo >= 100) lfo -= 100;
                for (int c = 0; c < 2; ++c) {
                    float x = ch[c][i], sum = 0;
                    for (int v = 0; v < 3; ++v) {
                        float ms = 12 + 6 * v + 3 * std::sin(2 * kPi * (0.3f + 0.17f * v) * lfo + c * 2.1f + v);
                        float d = ms * 0.001f * sr; int di = int(d); float f = d - di;
                        sum += cho[c].read(di) * (1 - f) + cho[c].read(di + 1) * f;
                    }
                    cho[c].write(x); ch[c][i] = x + p[CHOIR_MIX] * sum * 0.4f;
                }
            }
        }
        if (p[DLY_ON] > 0.5f) {
            int d = int(p[DLY_MS] * 0.001f * sr);
            for (int c = 0; c < 2; ++c) for (int i = 0; i < n; ++i) {
                float y = dly[c].read(d); dly[c].write(ch[c][i] + y * std::min(p[DLY_FB], 0.9f)); ch[c][i] += y * p[DLY_MIX];
            }
        }
        if (p[REV_ON] > 0.5f) for (int i = 0; i < n; ++i) {
            float in = 0.5f * (l[i] + r[i]);
            l[i] += p[REV_MIX] * rev.run(0, in, p[REV_SIZE], p[REV_DAMP]);
            r[i] += p[REV_MIX] * rev.run(1, in, p[REV_SIZE], p[REV_DAMP]);
        }
        if (p[LIM_ON] > 0.5f) {  // limiteur crête-échantillon (pas true peak)
            float ceil = db2lin(p[LIM_CEIL]), rel = coefMs(100, sr);
            for (int i = 0; i < n; ++i) {
                float pk = std::max(std::fabs(l[i]), std::fabs(r[i])), need = pk > ceil ? ceil / pk : 1.f;
                limGain = std::min(need, 1 + rel * (limGain - 1));
                l[i] *= limGain; r[i] *= limGain;
            }
        }
    }
private:
    static float peak(float* const* ch, int nc, int i) {
        float a = std::fabs(ch[0][i]); return nc > 1 ? std::max(a, std::fabs(ch[1][i])) : a;
    }
    float sr = 48000, gateGain = 1, levGain = 1, limGain = 1, lfo = 0;
    Biquad eq[2][4], dynF[2], dynDet[2], essHp[2], airHp[2];
    Envelope gateEnv, dynEnv, essEnv, compEnv, levEnv;
    PitchCorrector tune; DelayLine dly[2], cho[2]; Reverb rev;
};
}  // namespace vox
