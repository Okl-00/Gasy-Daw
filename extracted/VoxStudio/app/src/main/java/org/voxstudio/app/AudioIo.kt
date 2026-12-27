package org.voxstudio.app

import android.content.Context
import android.media.*
import android.net.Uri
import java.io.*
import java.nio.ByteBuffer
import java.nio.ByteOrder

/** Décodage et encodage avec les codecs du système : aucun réseau. À appeler hors du thread UI. */
object AudioIo {
    /** Décode vers du PCM float brut. Retourne (fréquence, canaux). */
    fun decode(ctx: Context, uri: Uri, raw: File): Pair<Int, Int> {
        val ex = MediaExtractor()
        var codec: MediaCodec? = null
        try {
            ex.setDataSource(ctx, uri, null)
            val track = (0 until ex.trackCount).firstOrNull {
                ex.getTrackFormat(it).getString(MediaFormat.KEY_MIME)!!.startsWith("audio/")
            } ?: throw IOException("Aucune piste audio")
            val fmt = ex.getTrackFormat(track)
            ex.selectTrack(track)
            var rate = fmt.getInteger(MediaFormat.KEY_SAMPLE_RATE)
            var ch = fmt.getInteger(MediaFormat.KEY_CHANNEL_COUNT)
            var encoding = if (fmt.containsKey("pcm-encoding")) fmt.getInteger("pcm-encoding") else 2
            val c = MediaCodec.createDecoderByType(fmt.getString(MediaFormat.KEY_MIME)!!)
            codec = c
            c.configure(fmt, null, null, 0)
            c.start()
            val info = MediaCodec.BufferInfo()
            var inputDone = false
            BufferedOutputStream(FileOutputStream(raw)).use { out ->
                while (true) {
                    if (!inputDone) {
                        val i = c.dequeueInputBuffer(10_000)
                        if (i >= 0) {
                            val n = ex.readSampleData(c.getInputBuffer(i)!!, 0)
                            if (n < 0) { c.queueInputBuffer(i, 0, 0, 0, MediaCodec.BUFFER_FLAG_END_OF_STREAM); inputDone = true }
                            else { c.queueInputBuffer(i, 0, n, ex.sampleTime, 0); ex.advance() }
                        }
                    }
                    val o = c.dequeueOutputBuffer(info, 10_000)
                    if (o == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                        val f = c.outputFormat
                        rate = f.getInteger(MediaFormat.KEY_SAMPLE_RATE)
                        ch = f.getInteger(MediaFormat.KEY_CHANNEL_COUNT)
                        if (f.containsKey("pcm-encoding")) encoding = f.getInteger("pcm-encoding")
                    } else if (o >= 0) {
                        val b = c.getOutputBuffer(o)!!
                        b.position(info.offset); b.limit(info.offset + info.size)
                        out.write(toFloat(b.slice().order(ByteOrder.nativeOrder()), encoding))
                        c.releaseOutputBuffer(o, false)
                        if (info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM != 0) break
                    }
                }
            }
            return rate to ch
        } finally {
            codec?.release()
            ex.release()
        }
    }

    private fun toFloat(b: ByteBuffer, enc: Int): ByteArray {
        val bytes = when (enc) { 4, 22 -> 4; 21 -> 3; else -> 2 }
        val n = b.remaining() / bytes
        val out = ByteBuffer.allocate(n * 4).order(ByteOrder.nativeOrder())
        for (i in 0 until n) out.putFloat(when (enc) {
            4 -> b.float
            22 -> b.int / 2147483648f
            21 -> {  // 24 bits petit-boutiste
                val v = (b.get().toInt() and 255) or ((b.get().toInt() and 255) shl 8) or (b.get().toInt() shl 16)
                v / 8388608f
            }
            else -> b.short / 32768f
        })
        return out.array()
    }

    /** WAV 16 bits stéréo -> FLAC (flux natif) ou AAC-LC (.m4a). */
    fun encode(wav: File, out: File, rate: Int, flac: Boolean) {
        val mime = if (flac) "audio/flac" else "audio/mp4a-latm"
        val fmt = MediaFormat.createAudioFormat(mime, rate, 2)
        if (flac) fmt.setInteger(MediaFormat.KEY_FLAC_COMPRESSION_LEVEL, 5)
        else {
            fmt.setInteger(MediaFormat.KEY_AAC_PROFILE, MediaCodecInfo.CodecProfileLevel.AACObjectLC)
            fmt.setInteger(MediaFormat.KEY_BIT_RATE, 256_000)
        }
        fmt.setInteger(MediaFormat.KEY_MAX_INPUT_SIZE, 16384)
        val c = MediaCodec.createEncoderByType(mime)
        var muxer: MediaMuxer? = null
        var file: FileOutputStream? = null
        try {
            c.configure(fmt, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
            c.start()
            if (flac) file = FileOutputStream(out) else muxer = MediaMuxer(out.path, MediaMuxer.OutputFormat.MUXER_OUTPUT_MPEG_4)
            var track = -1
            var frames = 0L
            var inputDone = false
            val info = MediaCodec.BufferInfo()
            val chunk = ByteArray(8192)
            DataInputStream(BufferedInputStream(FileInputStream(wav))).use { src ->
                src.readFully(ByteArray(44))
                while (true) {
                    if (!inputDone) {
                        val i = c.dequeueInputBuffer(10_000)
                        if (i >= 0) {
                            val buf = c.getInputBuffer(i)!!
                            buf.clear()
                            val n = src.read(chunk, 0, minOf(chunk.size, buf.capacity() and 3.inv()))
                            val pts = frames * 1_000_000 / rate
                            if (n <= 0) { c.queueInputBuffer(i, 0, 0, pts, MediaCodec.BUFFER_FLAG_END_OF_STREAM); inputDone = true }
                            else { buf.put(chunk, 0, n); frames += n / 4; c.queueInputBuffer(i, 0, n, pts, 0) }
                        }
                    }
                    val o = c.dequeueOutputBuffer(info, 10_000)
                    if (o == MediaCodec.INFO_OUTPUT_FORMAT_CHANGED) {
                        muxer?.let { track = it.addTrack(c.outputFormat); it.start() }
                    } else if (o >= 0) {
                        val b = c.getOutputBuffer(o)!!
                        b.position(info.offset); b.limit(info.offset + info.size)
                        if (flac) { val a = ByteArray(info.size); b.get(a); file!!.write(a) }
                        else if (info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG == 0 && info.size > 0) muxer!!.writeSampleData(track, b, info)
                        c.releaseOutputBuffer(o, false)
                        if (info.flags and MediaCodec.BUFFER_FLAG_END_OF_STREAM != 0) break
                    }
                }
            }
            muxer?.stop()
        } finally {
            c.release(); muxer?.release(); file?.close()
        }
    }
}
