#pragma once
#include "mixer.h"
#include <oboe/Oboe.h>
#include <memory>
#include <mutex>
#include <thread>

namespace vox {
class Engine : public oboe::AudioStreamDataCallback, public oboe::AudioStreamErrorCallback {
public:
    Mixer mixer;
    std::atomic<int64_t> pos{0};
    std::atomic<bool> playing{false}, recording{false}, monitor{false}, broken{false};
    std::atomic<float> inPeak{0}, latencyOffsetMs{0};

    void init(int sampleRate, int framesPerBurst, int sdk);
    bool start();
    void stop();
    bool record(const std::string& path);
    int64_t stopRecording(bool& ok);   // position de départ compensée (peut être négative)
    bool setClip(int track, const std::string& path, int64_t startFrame);  // chemin vide = retirer
    std::string stats();

    oboe::DataCallbackResult onAudioReady(oboe::AudioStream*, void* data, int32_t frames) override;
    void onErrorAfterClose(oboe::AudioStream*, oboe::Result) override { broken = true; playing = false; }
private:
    static constexpr uint32_t kRing = 1 << 18;  // environ 5 s à 48 kHz
    float ring[kRing];
    std::atomic<uint32_t> head{0}, tail{0}, dropped{0};
    std::atomic<uint64_t> callbacks{0};
    std::atomic<int64_t> recStart{-1};
    std::shared_ptr<oboe::AudioStream> out, in;
    std::thread writer, prefetcher;
    std::atomic<bool> writerRun{false}, prefetchRun{false}, writeFailed{false};
    std::mutex clipLock;
    WavWriter wav;
    int burst = 192, sdkInt = 21, warmup = 0; int64_t latencyFrames = 0;
    void drain();
};
}  // namespace vox
