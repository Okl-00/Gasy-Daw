// Tests sur PC : g++ -std=c++17 -O2 -I../app/src/main/cpp host_test.cpp -o t && ./t
#include "mixer.h"
#include <cassert>
#include <cstdio>
#include <cstdlib>
using namespace vox;

static std::vector<float> sine(float f, int n, float a = 0.5f) {
    std::vector<float> x(n); for (int i = 0; i < n; ++i) x[i] = a * std::sin(2 * kPi * f * i / 48000); return x;
}
static float measure(const std::vector<float>& x) {  // passages par zéro montants, 2e moitié
    int c = 0; float a = -1, b = 0;
    for (size_t i = x.size() / 2; i + 1 < x.size(); ++i) if (x[i] <= 0 && x[i+1] > 0) {
        float t = i - x[i] / (x[i+1] - x[i]); if (a < 0) a = t; b = t; ++c;
    }
    return (c - 1) * 48000 / (b - a);
}
int main() {
    auto x = sine(452, 96000);
    PitchCorrector pc; pc.prepare(48000);
    for (size_t i = 0; i < x.size(); i += 256) pc.process(&x[i], int(std::min<size_t>(256, x.size() - i)));
    float f = measure(x); printf("correction 452 Hz -> %.2f Hz\n", f); assert(std::fabs(f - 440) < 3);

    float h[12] = {}; h[0] = 6; h[2] = 3; h[4] = 4; h[5] = 3; h[7] = 5; h[9] = 3; h[11] = 2;
    assert(estimateKey(h) == 0); puts("auto-key : do majeur");

    static ChannelStrip s; s.prepare(48000);
    for (int on : {GATE_ON, TUNE_ON, EQ_ON, DYN_ON, DEESS_ON, COMP_ON, LEVEL_ON, SAT_ON, AIR_ON, CHOIR_ON, DLY_ON, REV_ON, LIM_ON}) s.params[on] = 1;
    float l[256], r[256], peak = 0; auto src = sine(220, 256 * 400, 0.9f);
    for (int b = 0; b < 400; ++b) {
        std::memcpy(l, &src[b*256], sizeof l); s.process(l, r, 256, true);
        for (int i = 0; i < 256; ++i) { assert(std::isfinite(l[i]) && std::isfinite(r[i])); peak = std::max(peak, std::max(std::fabs(l[i]), std::fabs(r[i]))); }
    }
    printf("chaîne complète, crête %.3f\n", peak); assert(peak <= db2lin(-1) + 1e-4f && peak > 0.05f);

    auto raw = sine(1000, 44100); FILE* o = fopen("t.raw", "wb"); fwrite(raw.data(), 4, raw.size(), o); fclose(o);
    assert(convertRaw("t.raw", 44100, 1, "t.wav", 48000));
    Clip* c = new Clip(); assert(c->open("t.wav")); assert(std::llabs(c->frames - 48000) <= 1); puts("rééchantillonnage + WAV");
    static Mixer m; m.prepare(48000); m.tracks[0].clip = c;
    for (int bits : {16, 24, 32}) assert(m.exportWav("out.wav", 44100, bits));
    puts("export 16/24/32f\nOK"); delete c;
    remove("t.raw"); remove("t.wav"); remove("out.wav");
}
