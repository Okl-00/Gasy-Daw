#include "engine.h"
#include <chrono>
#include <sstream>

namespace vox {
using namespace std::chrono_literals;

void Engine::init(int sampleRate, int framesPerBurst, int sdk) {
    burst = framesPerBurst > 0 ? framesPerBurst : 192; sdkInt = sdk;
    oboe::DefaultStreamValues::SampleRate = sampleRate;
    oboe::DefaultStreamValues::FramesPerBurst = burst;
    mixer.prepare(sampleRate);
}

bool Engine::start() {
    stop(); broken = false;
    // AAudio (Android 8.1+) ou OpenSL ES : Oboe choisit seul.
    oboe::AudioStreamBuilder o;
    o.setDirection(oboe::Direction::Output)
     ->setPerformanceMode(oboe::PerformanceMode::LowLatency)
     ->setSharingMode(oboe::SharingMode::Exclusive)   // retombe en Shared si refusé
     ->setUsage(oboe::Usage::Game)
     ->setFormat(oboe::AudioFormat::Float)->setFormatConversionAllowed(true)
     ->setChannelCount(2)->setChannelConversionAllowed(true)
     ->setSampleRate(mixer.rate)->setSampleRateConversionQuality(oboe::SampleRateConversionQuality::Medium)
     ->setDataCallback(this)->setErrorCallback(this);
    if (o.openStream(out) != oboe::Result::OK) return false;
    out->setBufferSizeInFrames(out->getFramesPerBurst() * 2);

    oboe::AudioStreamBuilder i;
    i.setDirection(oboe::Direction::Input)
     ->setPerformanceMode(oboe::PerformanceMode::LowLatency)
     ->setSharingMode(oboe::SharingMode::Exclusive)
     ->setFormat(oboe::AudioFormat::Float)->setFormatConversionAllowed(true)
     ->setChannelCount(1)->setChannelConversionAllowed(true)
     ->setSampleRate(mixer.rate)->setSampleRateConversionQuality(oboe::SampleRateConversionQuality::Medium)
     ->setInputPreset(sdkInt >= 29 ? oboe::InputPreset::VoicePerformance : oboe::InputPreset::VoiceRecognition);
    if (i.openStream(in) != oboe::Result::OK) in.reset();  // sans micro : lecture seule
    warmup = 20;
    if (in) in->requestStart();
    if (out->requestStart() != oboe::Result::OK) { stop(); return false; }

    prefetchRun = true;
    prefetcher = std::thread([this] {
        while (prefetchRun) {
            { std::lock_guard<std::mutex> g(clipLock);
              for (auto& t : mixer.tracks) if (Clip* c = t.clip.load()) c->prefetch(pos - c->start, 2 * mixer.rate); }
            std::this_thread::sleep_for(100ms);
        }
    });
    return true;
}

void Engine::stop() {
    if (recording) { bool ok; stopRecording(ok); }  // l'interface arrête la prise avant ; filet de sécurité
    playing = false;
    prefetchRun = false; if (prefetcher.joinable()) prefetcher.join();
    if (out) { out->stop(); out->close(); out.reset(); }
    if (in) { in->stop(); in->close(); in.reset(); }
}

oboe::DataCallbackResult Engine::onAudioReady(oboe::AudioStream*, void* data, int32_t frames) {
    enableFlushToZero();
    float* dst = static_cast<float*>(data);
    float mic[kBlock];
    if (in && warmup > 0) {  // vide l'entrée au démarrage pour ne pas accumuler de latence
        while (true) { auto r = in->read(mic, kBlock, 0); if (!r || r.value() < kBlock) break; }
        --warmup;
    }
    const bool isPlaying = playing.load(), isRec = recording.load();
    float peak = 0;
    for (int done = 0; done < frames; ) {
        int n = std::min<int>(kBlock, frames - done), got = 0;
        if (in && warmup == 0) { auto r = in->read(mic, n, 0); if (r) got = r.value(); }
        for (int i = 0; i < got; ++i) peak = std::max(peak, std::fabs(mic[i]));
        const int64_t p = pos.load();
        if (isRec && got > 0) {
            int64_t none = -1; recStart.compare_exchange_strong(none, p);
            uint32_t h = head.load(std::memory_order_relaxed), t = tail.load(std::memory_order_acquire);
            if (kRing - (h - t) >= uint32_t(got)) {
                for (int i = 0; i < got; ++i) ring[(h + i) & (kRing - 1)] = mic[i];
                head.store(h + got, std::memory_order_release);
            } else dropped += got;
        }
        if (got < n) std::memset(mic + got, 0, (n - got) * sizeof(float));
        mixer.render(dst + 2 * done, n, p, isPlaying, monitor ? mic : nullptr);
        if (isPlaying) pos.store(p + n);
        done += n;
    }
    inPeak = peak;
    if (isPlaying && !isRec && pos.load() >= mixer.length()) playing = false;
    callbacks.fetch_add(1);
    return oboe::DataCallbackResult::Continue;
}

void Engine::drain() {
    uint32_t t = tail.load(std::memory_order_relaxed), h = head.load(std::memory_order_acquire);
    while (t != h) {
        uint32_t i = t & (kRing - 1), n = std::min(h - t, kRing - i);
        if (!wav.write(ring + i, n)) writeFailed = true;
        t += n; tail.store(t, std::memory_order_release);
    }
}

bool Engine::record(const std::string& path) {
    if (!in || !out || recording) return false;
    if (!wav.open(path.c_str(), 1, mixer.rate, 32)) return false;
    head = 0; tail = 0; dropped = 0; recStart = -1; writeFailed = false;
    auto lo = out->calculateLatencyMillis(); auto li = in->calculateLatencyMillis();
    double ms = (lo && li) ? lo.value() + li.value()
                           : 1000.0 * (out->getBufferSizeInFrames() + 2 * in->getFramesPerBurst()) / mixer.rate;
    latencyFrames = int64_t((ms + latencyOffsetMs) * mixer.rate / 1000);
    writerRun = true;
    writer = std::thread([this] { while (writerRun) { drain(); std::this_thread::sleep_for(10ms); } drain(); });
    recording = true; playing = true;
    return true;
}

int64_t Engine::stopRecording(bool& ok) {
    ok = false;
    if (!recording) return 0;
    recording = false; playing = false;
    const uint64_t c = callbacks.load();
    for (int i = 0; i < 100 && callbacks.load() < c + 1; ++i) std::this_thread::sleep_for(2ms);
    writerRun = false; if (writer.joinable()) writer.join();
    wav.close();
    ok = recStart >= 0 && !writeFailed;
    return recStart - latencyFrames;
}

bool Engine::setClip(int track, const std::string& path, int64_t startFrame) {
    if (track < 0 || track >= kTracks) return false;
    Clip* next = nullptr;
    if (!path.empty()) {
        next = new Clip();
        if (!next->open(path.c_str())) { delete next; return false; }
        next->start = startFrame;
    }
    std::lock_guard<std::mutex> g(clipLock);
    Clip* old = mixer.tracks[track].clip.exchange(next);
    if (old && out && !broken) {  // attend que le callback ait lâché l'ancien clip
        const uint64_t c = callbacks.load();
        for (int i = 0; i < 500 && callbacks.load() < c + 2; ++i) std::this_thread::sleep_for(2ms);
        if (callbacks.load() < c + 2) return true;  // une fuite vaut mieux qu'un accès après libération
    }
    delete old; return true;
}

std::string Engine::stats() {
    if (!out) return "audio arrêté";
    std::ostringstream s;
    s << oboe::convertToText(out->getAudioApi()) << " / " << oboe::convertToText(out->getSharingMode())
      << "\nfréquence " << out->getSampleRate() << " Hz, burst " << out->getFramesPerBurst()
      << ", buffer " << out->getBufferSizeInFrames();
    auto lat = out->calculateLatencyMillis();
    if (lat) s << "\nlatence sortie " << int(lat.value()) << " ms";
    if (in) { auto li = in->calculateLatencyMillis(); if (li) s << ", entrée " << int(li.value()) << " ms"; }
    auto x = out->getXRunCount(); if (x) s << "\nxruns " << x.value();
    s << ", échantillons perdus " << dropped.load();
    return s.str();
}
}  // namespace vox
