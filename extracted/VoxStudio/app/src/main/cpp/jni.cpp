#include "engine.h"
#include <jni.h>
#include <climits>

static vox::Engine* engine() { static auto* e = new vox::Engine(); return e; }
static std::string str(JNIEnv* env, jstring s) {
    const char* c = env->GetStringUTFChars(s, nullptr); std::string r(c); env->ReleaseStringUTFChars(s, c); return r;
}
static vox::ChannelStrip& strip(int t) { return t < 0 ? engine()->mixer.master : engine()->mixer.tracks[t % vox::kTracks].strip; }

#define FN(type, name) extern "C" JNIEXPORT type JNICALL Java_org_voxstudio_app_Native_##name
FN(void, init)(JNIEnv*, jobject, jint sr, jint burst, jint sdk) { engine()->init(sr, burst, sdk); }
FN(jboolean, start)(JNIEnv*, jobject) { return engine()->start(); }
FN(void, stop)(JNIEnv*, jobject) { engine()->stop(); }
FN(void, play)(JNIEnv*, jobject) { if (engine()->pos >= engine()->mixer.length()) engine()->pos = 0; engine()->playing = true; }
FN(void, pause)(JNIEnv*, jobject) { engine()->playing = false; }
FN(void, seek)(JNIEnv*, jobject, jlong f) { engine()->pos = f; }
FN(jlong, position)(JNIEnv*, jobject) { return engine()->pos; }
FN(jboolean, isPlaying)(JNIEnv*, jobject) { return engine()->playing.load(); }
FN(jboolean, isBroken)(JNIEnv*, jobject) { return engine()->broken.load(); }
FN(jfloat, inputPeak)(JNIEnv*, jobject) { return engine()->inPeak; }
FN(jboolean, record)(JNIEnv* env, jobject, jstring p) { return engine()->record(str(env, p)); }
FN(jlong, stopRecording)(JNIEnv*, jobject) {  // Long.MIN_VALUE = échec
    bool ok; jlong start = engine()->stopRecording(ok); return ok ? start : LLONG_MIN;
}
FN(jboolean, setClip)(JNIEnv* env, jobject, jint t, jstring p, jlong start) { return engine()->setClip(t, str(env, p), start); }
FN(void, setMix)(JNIEnv*, jobject, jint t, jfloat g, jfloat p, jboolean m, jboolean s) {
    auto& tr = engine()->mixer.tracks[t % vox::kTracks]; tr.gain = g; tr.pan = p; tr.mute = m; tr.solo = s;
}
FN(void, setParam)(JNIEnv*, jobject, jint t, jint id, jfloat v) { if (id >= 0 && id < vox::PARAM_COUNT) strip(t).params[id] = v; }
FN(jfloatArray, getParams)(JNIEnv* env, jobject, jint t) {
    float v[vox::PARAM_COUNT]; for (int i = 0; i < vox::PARAM_COUNT; ++i) v[i] = strip(t).params[i];
    jfloatArray a = env->NewFloatArray(vox::PARAM_COUNT); env->SetFloatArrayRegion(a, 0, vox::PARAM_COUNT, v); return a;
}
FN(void, setMonitor)(JNIEnv*, jobject, jboolean on) { engine()->monitor = on; }
FN(void, setLatencyOffset)(JNIEnv*, jobject, jfloat ms) { engine()->latencyOffsetMs = ms; }
FN(jstring, stats)(JNIEnv* env, jobject) { return env->NewStringUTF(engine()->stats().c_str()); }
FN(jboolean, convert)(JNIEnv* env, jobject, jstring raw, jint inRate, jint ch, jstring out, jint outRate) {
    return vox::convertRaw(str(env, raw).c_str(), inRate, ch, str(env, out).c_str(), outRate);
}
FN(jboolean, exportWav)(JNIEnv* env, jobject, jstring p, jint rate, jint bits) { return engine()->mixer.exportWav(str(env, p), rate, bits); }
FN(jint, analyzeKey)(JNIEnv*, jobject, jint t) { return engine()->mixer.analyzeKey(t % vox::kTracks); }
