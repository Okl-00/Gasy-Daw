// Mixeur portable : identique pour la lecture temps réel et l'export.
#pragma once
#include "dsp.h"
#include "wav.h"
#include <string>

namespace vox {
constexpr int kTracks = 8, kBlock = 256;

struct Track {
    std::atomic<Clip*> clip{nullptr};
    std::atomic<float> gain{1}, pan{0};
    std::atomic<bool> mute{false}, solo{false};
    ChannelStrip strip;
};

class Mixer {
public:
    Track tracks[kTracks];
    ChannelStrip master;
    int rate = 48000;
    Mixer() { master.params[LIM_ON] = 1; }
    void prepare(int r) { rate = r; for (auto& t : tracks) t.strip.prepare(float(r)); master.prepare(float(r)); }
    void reset() { for (auto& t : tracks) t.strip.reset(); master.reset(); }
    int64_t length() const {
        int64_t n = 0;
        for (auto& t : tracks) if (Clip* c = t.clip.load()) n = std::max(n, c->start + c->frames);
        return n;
    }
    // n <= kBlock trames, sortie stéréo entrelacée. monitor (mono) peut être nul.
    void render(float* out, int n, int64_t pos, bool playing, const float* monitor) {
        float ml[kBlock], mr[kBlock], l[kBlock], r[kBlock];
        std::memset(ml, 0, n * sizeof(float)); std::memset(mr, 0, n * sizeof(float));
        bool anySolo = false; for (auto& t : tracks) anySolo |= t.solo.load();
        for (auto& t : tracks) {
            Clip* c = t.clip.load(std::memory_order_acquire); if (!c) continue;
            for (int i = 0; i < n; ++i) {
                int64_t j = pos + i - c->start;
                if (playing && j >= 0 && j < c->frames) { l[i] = c->data[j*c->channels]; r[i] = c->data[j*c->channels + c->channels - 1]; }
                else l[i] = r[i] = 0;
            }
            t.strip.process(l, r, n, c->channels == 1);
            if (t.mute.load() || (anySolo && !t.solo.load())) continue;
            float g = t.gain.load(), p = t.pan.load(), gl = g * std::min(1.f, 1 - p), gr = g * std::min(1.f, 1 + p);
            for (int i = 0; i < n; ++i) { ml[i] += gl * l[i]; mr[i] += gr * r[i]; }
        }
        if (monitor) for (int i = 0; i < n; ++i) { ml[i] += monitor[i]; mr[i] += monitor[i]; }
        master.process(ml, mr, n, false);
        for (int i = 0; i < n; ++i) { out[2*i] = std::clamp(ml[i], -1.f, 1.f); out[2*i+1] = std::clamp(mr[i], -1.f, 1.f); }
    }
    // Export hors ligne : flux audio arrêtés obligatoirement.
    bool exportWav(const std::string& path, int outRate, int bits) {
        std::string tmp = path + ".f32"; FILE* f = fopen(tmp.c_str(), "wb"); if (!f) return false;
        reset(); float out[2 * kBlock]; int64_t total = length() + 3 * rate; bool ok = true;
        for (int64_t pos = 0; ok && pos < total; pos += kBlock) {
            int n = int(std::min<int64_t>(kBlock, total - pos));
            render(out, n, pos, true, nullptr);
            ok = fwrite(out, 8, n, f) == size_t(n);
        }
        fclose(f); reset();
        std::string mid = path + ".mid.wav";
        ok = ok && convertRaw(tmp.c_str(), rate, 2, mid.c_str(), outRate);
        ::remove(tmp.c_str());
        { Clip c; ok = ok && c.open(mid.c_str());
          if (ok) { WavWriter w; ok = w.open(path.c_str(), 2, outRate, bits) && w.write(c.data, size_t(c.frames * 2)); } }
        ::remove(mid.c_str()); return ok;
    }
    int analyzeKey(int track) {
        Clip* c = tracks[track].clip.load(); if (!c) return -1;
        PitchDetector d; d.prepare(float(c->rate)); float hist[12] = {};
        for (int64_t i = 0; i < c->frames; ++i)
            if (d.push(c->data[i * c->channels]) && d.freq > 0)
                hist[((int(std::lround(69 + 12 * std::log2(d.freq / 440))) % 12) + 12) % 12] += 1;
        return estimateKey(hist);
    }
};
}  // namespace vox
