#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace vox {
// WAV PCM 16/24 bits (dither TPDF) ou float 32 bits.
class WavWriter {
    FILE* f = nullptr; int ch = 1, sr = 48000, bits = 32; uint32_t bytes = 0, seed = 1;
    float rnd() { seed = seed * 1664525u + 1013904223u; return (seed >> 8) * (1.f / 16777216.f); }
    void u32(uint32_t v) { fwrite(&v, 4, 1, f); }
    void u16(uint16_t v) { fwrite(&v, 2, 1, f); }
    void header() {
        fseek(f, 0, SEEK_SET);
        fwrite("RIFF", 1, 4, f); u32(36 + bytes); fwrite("WAVEfmt ", 1, 8, f); u32(16);
        u16(bits == 32 ? 3 : 1); u16(ch); u32(sr); u32(sr * ch * bits / 8); u16(ch * bits / 8); u16(bits);
        fwrite("data", 1, 4, f); u32(bytes);
    }
public:
    bool open(const char* path, int channels, int rate, int depth) {
        f = fopen(path, "wb"); if (!f) return false;
        ch = channels; sr = rate; bits = depth; bytes = 0; header(); return true;
    }
    bool write(const float* x, size_t n) {
        if (!f) return false;
        if (bits == 32) { size_t w = fwrite(x, 4, n, f); bytes += uint32_t(w * 4); return w == n; }
        const float full = bits == 16 ? 32767.f : 8388607.f;
        for (size_t i = 0; i < n; ++i) {
            float d = rnd() - rnd();  // TPDF, +/- 1 LSB
            int32_t v = int32_t(std::lround(std::clamp(x[i] * full + d, -full - 1, full)));
            if (fwrite(&v, 1, bits / 8, f) != size_t(bits / 8)) return false;
            bytes += bits / 8;
        }
        return true;
    }
    void close() { if (!f) return; header(); fclose(f); f = nullptr; }
    ~WavWriter() { close(); }
};

// Piste projetée en mémoire (WAV float32 écrit par l'application) : peu de RAM résidente.
struct Clip {
    void* map = MAP_FAILED; size_t size = 0; const float* data = nullptr;
    int channels = 1, rate = 48000; int64_t frames = 0, start = 0;
    bool open(const char* path) {
        int fd = ::open(path, O_RDONLY); if (fd < 0) return false;
        struct stat st{}; if (fstat(fd, &st) != 0 || st.st_size < 44) { ::close(fd); return false; }
        size = size_t(st.st_size); map = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0); ::close(fd);
        if (map == MAP_FAILED) return false;
        const char* p = static_cast<const char*>(map);
        uint16_t fmt, c, b; uint32_t r, len;
        memcpy(&fmt, p + 20, 2); memcpy(&c, p + 22, 2); memcpy(&r, p + 24, 4); memcpy(&b, p + 34, 2); memcpy(&len, p + 40, 4);
        if (memcmp(p, "RIFF", 4) || memcmp(p + 36, "data", 4) || fmt != 3 || b != 32 || c < 1 || c > 2) return false;
        channels = c; rate = int(r); data = reinterpret_cast<const float*>(p + 44);
        frames = int64_t(std::min<size_t>(len, size - 44) / (4 * c)); return true;
    }
    void prefetch(int64_t from, int64_t count) const {  // charge les pages hors du thread audio
        volatile float sink = 0;
        int64_t a = std::max<int64_t>(0, from), b = std::min(frames, from + count);
        for (int64_t i = a * channels; i < b * channels; i += 1024) sink = data[i];
        (void)sink;
    }
    ~Clip() { if (map != MAP_FAILED) munmap(map, size); }
};

// Rééchantillonneur sinc fenêtré (hors temps réel).
class Resampler {
    static constexpr int TAPS = 32, PHASES = 512; std::vector<float> table; double step;
public:
    Resampler(int in, int out) : table((PHASES + 1) * TAPS), step(double(in) / out) {
        double cut = std::min(1.0, double(out) / in) * 0.95, pi = 3.141592653589793;
        for (int p = 0; p <= PHASES; ++p) {
            double sum = 0;
            for (int t = 0; t < TAPS; ++t) {
                double x = t - (TAPS / 2 - 1) - double(p) / PHASES, s = x == 0 ? 1 : std::sin(pi*cut*x) / (pi*cut*x);
                double u = (x + TAPS / 2) / TAPS, win = 0.42 - 0.5*std::cos(2*pi*u) + 0.08*std::cos(4*pi*u);
                table[p*TAPS + t] = float(s * win * cut); sum += s * win * cut;
            }
            for (int t = 0; t < TAPS; ++t) table[p*TAPS + t] /= float(sum);
        }
    }
    int64_t outFrames(int64_t in) const { return int64_t(in / step); }
    float at(const float* x, int64_t frames, int channels, int c, int64_t n) const {
        double pos = n * step; int64_t i = int64_t(pos); double fr = (pos - i) * PHASES;
        int p = int(fr); float a = float(fr - p), y = 0;
        for (int t = 0; t < TAPS; ++t) {
            int64_t j = i + t - (TAPS / 2 - 1); if (j < 0 || j >= frames) continue;
            y += (table[p*TAPS + t] * (1 - a) + table[(p+1)*TAPS + t] * a) * x[j * channels + c];
        }
        return y;
    }
};

// PCM float brut -> WAV float32 mono/stéréo à la fréquence demandée.
inline bool convertRaw(const char* raw, int inRate, int inCh, const char* out, int outRate) {
    int fd = ::open(raw, O_RDONLY); if (fd < 0) return false;
    struct stat st{}; fstat(fd, &st); size_t size = size_t(st.st_size);
    if (size == 0 || inCh < 1 || inRate < 1) { ::close(fd); return false; }
    void* m = mmap(nullptr, size, PROT_READ, MAP_PRIVATE, fd, 0); ::close(fd);
    if (m == MAP_FAILED) return false;
    const float* x = static_cast<const float*>(m); int64_t frames = int64_t(size / (4 * inCh));
    int oc = std::min(inCh, 2); Resampler rs(inRate, outRate); WavWriter w; bool ok = w.open(out, oc, outRate, 32);
    int64_t total = inRate == outRate ? frames : rs.outFrames(frames);
    float block[2048]; int k = 0;
    for (int64_t n = 0; ok && n < total; ++n) {
        for (int c = 0; c < oc; ++c) block[k++] = inRate == outRate ? x[n*inCh + c] : rs.at(x, frames, inCh, c, n);
        if (k >= 2048 - 1 || n == total - 1) { ok = w.write(block, k); k = 0; }
    }
    munmap(m, size); return ok;
}
}  // namespace vox
