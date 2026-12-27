package org.voxstudio.app

object Native {
    init { System.loadLibrary("voxstudio") }
    external fun init(sampleRate: Int, framesPerBurst: Int, sdk: Int)
    external fun start(): Boolean
    external fun stop()
    external fun play()
    external fun pause()
    external fun seek(frame: Long)
    external fun position(): Long
    external fun isPlaying(): Boolean
    external fun isBroken(): Boolean
    external fun inputPeak(): Float
    external fun record(path: String): Boolean
    external fun stopRecording(): Long
    external fun setClip(track: Int, path: String, start: Long): Boolean
    external fun setMix(track: Int, gain: Float, pan: Float, mute: Boolean, solo: Boolean)
    external fun setParam(track: Int, id: Int, value: Float)
    external fun getParams(track: Int): FloatArray
    external fun setMonitor(on: Boolean)
    external fun setLatencyOffset(ms: Float)
    external fun stats(): String
    external fun convert(raw: String, inRate: Int, channels: Int, out: String, outRate: Int): Boolean
    external fun exportWav(path: String, rate: Int, bits: Int): Boolean
    external fun analyzeKey(track: Int): Int
}
