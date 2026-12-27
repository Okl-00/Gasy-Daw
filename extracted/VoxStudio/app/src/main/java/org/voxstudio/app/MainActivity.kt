package org.voxstudio.app

import android.Manifest
import android.app.Activity
import android.app.AlertDialog
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.Color
import android.graphics.drawable.GradientDrawable
import android.media.AudioManager
import android.net.Uri
import android.os.*
import android.view.View
import android.view.ViewGroup
import android.view.WindowManager
import android.widget.*
import org.json.JSONArray
import org.json.JSONObject
import java.io.File

private const val TRACKS = 8
private const val REQ_IMPORT = 1
private const val REQ_EXPORT = 2
private const val REQ_MIC = 3

private class TrackState {
    var file = ""; var start = 0L; var gain = 1f; var pan = 0f; var mute = false; var solo = false
    var other: FloatArray? = null  // réglages de la mémoire A/B non active
    var slotB = false
}

class MainActivity : Activity() {
    private val tracks = Array(TRACKS) { TrackState() }
    private var rate = 48000
    private var selected = 0
    private var recFile: File? = null
    private var busy = false
    private var visible = false
    private var exportFormat = 0
    private var exportRate = 48000
    private var masterOther: FloatArray? = null
    private var masterSlotB = false
    private var endBypass: (() -> Unit)? = null
    private lateinit var status: TextView
    private lateinit var meter: ProgressBar
    private lateinit var list: LinearLayout
    private lateinit var recButton: Button
    private val ui = Handler(Looper.getMainLooper())
    private val projectFile get() = File(filesDir, "project.json")

    private val poll = object : Runnable {
        override fun run() {
            if (Native.isBroken() && !busy) { finishRecording(); Native.start() }  // casque débranché, etc.
            val s = Native.position() / rate
            status.text = "%02d:%02d  ·  %s".format(s / 60, s % 60, if (recFile != null) "ENREGISTREMENT" else if (Native.isPlaying()) "lecture" else "arrêt")
            meter.progress = (Native.inputPeak() * 100).toInt()
            ui.postDelayed(this, 100)
        }
    }

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        val am = getSystemService(AUDIO_SERVICE) as AudioManager
        rate = am.getProperty(AudioManager.PROPERTY_OUTPUT_SAMPLE_RATE)?.toIntOrNull() ?: 48000
        val saved = runCatching { JSONObject(projectFile.readText()) }.getOrNull()
        if (saved != null) rate = saved.optInt("rate", rate)  // la fréquence d'un projet ne change pas
        val burst = am.getProperty(AudioManager.PROPERTY_OUTPUT_FRAMES_PER_BUFFER)?.toIntOrNull() ?: 192
        Native.init(rate, burst, Build.VERSION.SDK_INT)
        buildUi()
        if (saved != null) load(saved)
        refresh()
    }

    override fun onStart() { super.onStart(); visible = true; if (!busy) Native.start(); ui.post(poll) }
    override fun onStop() {
        visible = false; ui.removeCallbacks(poll); finishRecording(); endBypass?.invoke(); save(); Native.stop(); super.onStop()
    }

    // ---------- interface ----------
    private fun dp(v: Int) = (v * resources.displayMetrics.density).toInt()
    private fun button(text: String, action: (Button) -> Unit) = Button(this).apply {
        this.text = text; isAllCaps = false; minWidth = 0; minimumWidth = 0; minHeight = dp(48)
        setOnClickListener { action(this) }
    }
    private fun row(vararg views: View) = LinearLayout(this).apply {
        for (v in views) addView(v, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f))
    }
    private fun slider(value: Float, min: Float, max: Float, change: (Float) -> Unit) = SeekBar(this).apply {
        this.max = 1000; progress = ((value - min) / (max - min) * 1000).toInt()
        setPadding(dp(16), dp(12), dp(16), dp(12))
        setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(s: SeekBar, p: Int, user: Boolean) { if (user) change(min + p / 1000f * (max - min)) }
            override fun onStartTrackingTouch(s: SeekBar) {}
            override fun onStopTrackingTouch(s: SeekBar) {}
        })
    }
    private fun label(t: String, size: Float = 13f) = TextView(this).apply { text = t; textSize = size; setTextColor(Color.LTGRAY) }
    private fun toast(t: String) = Toast.makeText(this, t, Toast.LENGTH_LONG).show()

    private fun buildUi() {
        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL; setBackgroundColor(Color.rgb(14, 15, 20))
            setPadding(dp(8), dp(8), dp(8), dp(8)); fitsSystemWindows = true
        }
        status = label("", 18f)
        meter = ProgressBar(this, null, android.R.attr.progressBarStyleHorizontal).apply { max = 100 }
        recButton = button("● Rec") { toggleRecord() }
        root.addView(status); root.addView(meter)
        root.addView(row(recButton,
            button("▶ Lire") { Native.play() },
            button("■ Stop") { finishRecording(); Native.pause(); Native.seek(0) },
            button("Écoute") { b -> b.isSelected = !b.isSelected; Native.setMonitor(b.isSelected)
                b.text = if (b.isSelected) "Écoute ✓" else "Écoute"
                if (b.isSelected) toast("Branchez un casque filaire pour éviter le larsen.") }))
        root.addView(row(button("Importer") { pickImport() }, button("Exporter") { askExport() },
            button("Master") { effects(-1) }, button("Audio") { audioInfo() }))
        list = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL }
        root.addView(ScrollView(this).apply { addView(list) }, LinearLayout.LayoutParams(-1, 0, 1f))
        setContentView(root)
    }

    private fun refresh() {
        list.removeAllViews()
        val columns = maxOf(1, resources.configuration.screenWidthDp / 360)  // 1 sur téléphone, 2+ sur tablette
        var line: LinearLayout? = null
        for (i in 0 until TRACKS) {
            if (i % columns == 0) line = LinearLayout(this).also { list.addView(it) }
            line!!.addView(card(i), LinearLayout.LayoutParams(0, -2, 1f).apply { setMargins(dp(4), dp(4), dp(4), dp(4)) })
        }
    }

    private fun card(i: Int): View {
        val t = tracks[i]
        fun mix() = Native.setMix(i, t.gain, t.pan, t.mute, t.solo)
        return LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL; setPadding(dp(8), dp(8), dp(8), dp(8))
            background = GradientDrawable().apply {
                setColor(Color.rgb(27, 29, 38)); cornerRadius = dp(10).toFloat()
                if (i == selected) setStroke(dp(2), Color.rgb(255, 92, 92))
            }
            addView(row(
                button("Piste ${i + 1}" + if (t.file.isEmpty()) "" else " ♪") { if (recFile == null) { selected = i; refresh() } },
                button(if (t.mute) "M ✓" else "M") { t.mute = !t.mute; mix(); refresh() },
                button(if (t.solo) "S ✓" else "S") { t.solo = !t.solo; mix(); refresh() },
                button("FX") { effects(i) },
                button("✕") { if (t.file.isNotEmpty() && recFile == null) AlertDialog.Builder(this@MainActivity)
                    .setMessage("Retirer l'audio de la piste ${i + 1} ?")
                    .setPositiveButton("Retirer") { _, _ -> Native.setClip(i, "", 0); t.file = ""; save(); refresh() }
                    .setNegativeButton("Annuler", null).show() }))
            addView(label("Gain")); addView(slider(t.gain, 0f, 2f) { t.gain = it; mix() })
            addView(label("Panoramique")); addView(slider(t.pan, -1f, 1f) { t.pan = it; mix() })
        }
    }

    // ---------- enregistrement ----------
    private fun toggleRecord() {
        if (recFile != null) { finishRecording(); return }
        if (Build.VERSION.SDK_INT >= 23 && checkSelfPermission(Manifest.permission.RECORD_AUDIO) != PackageManager.PERMISSION_GRANTED) {
            requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), REQ_MIC); return
        }
        val f = File(filesDir, "take_${System.currentTimeMillis()}.wav")
        if (!Native.isPlaying()) Native.seek(0)
        Native.setClip(selected, "", 0)  // le fichier précédent reste sur le disque
        if (!Native.record(f.path)) { restoreClip(selected); toast("Micro indisponible"); return }
        recFile = f; recButton.text = "■ Fin prise"
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
    }

    private fun finishRecording() {
        val f = recFile ?: return
        recFile = null
        val start = Native.stopRecording()
        val t = tracks[selected]
        if (start != Long.MIN_VALUE && Native.setClip(selected, f.path, start)) { t.file = f.name; t.start = start }
        else { restoreClip(selected); toast("Prise vide ou erreur d'écriture") }
        recButton.text = "● Rec"
        window.clearFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        save(); refresh()
    }

    private fun restoreClip(i: Int) { if (tracks[i].file.isNotEmpty()) Native.setClip(i, File(filesDir, tracks[i].file).path, tracks[i].start) }

    override fun onRequestPermissionsResult(code: Int, p: Array<out String>, r: IntArray) {
        if (code == REQ_MIC && r.firstOrNull() == PackageManager.PERMISSION_GRANTED) { Native.start(); toast("Micro autorisé : touchez Rec.") }
    }

    // ---------- effets ----------
    private fun effects(track: Int) {
        val box = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setPadding(dp(16), dp(8), dp(16), dp(8)) }
        fun set(id: Int, v: Float) = Native.setParam(track, id, v)
        var bypassed: FloatArray? = null
        fun restoreBypass() { bypassed?.let { old -> MODULES.forEach { set(it.onId, old[it.onId]) } }; bypassed = null }
        fun fill() {
            box.removeAllViews()
            val values = Native.getParams(track)
            val slotB = if (track < 0) masterSlotB else tracks[track].slotB
            box.addView(row(button("▶ / ❚❚") { if (Native.isPlaying()) Native.pause() else Native.play() },
                button(if (slotB) "Mémoire B" else "Mémoire A") {
                    restoreBypass()
                    val current = Native.getParams(track)
                    val next = (if (track < 0) masterOther else tracks[track].other) ?: current
                    next.forEachIndexed { id, v -> set(id, v) }
                    if (track < 0) { masterOther = current; masterSlotB = !masterSlotB }
                    else { tracks[track].other = current; tracks[track].slotB = !slotB }
                    fill()
                },
                button(if (bypassed != null) "Bypass ✓" else "Bypass") {
                    if (bypassed == null) { bypassed = Native.getParams(track); MODULES.forEach { set(it.onId, 0f) } } else restoreBypass()
                    fill()
                }))
            if (track >= 0) box.addView(button("Auto-Key : détecter la tonalité de la piste") {
                val k = Native.analyzeKey(track)
                if (k < 0) toast("Tonalité introuvable") else {
                    set(3, (k % 12).toFloat()); set(4, if (k < 12) 1f else 2f)
                    toast("Estimation : " + listOf("Do","Do#","Ré","Ré#","Mi","Fa","Fa#","Sol","Sol#","La","La#","Si")[k % 12] + if (k < 12) " majeur" else " mineur")
                    fill()
                }
            })
            if (bypassed != null) return
            for (m in MODULES) {
                box.addView(Switch(this).apply {
                    text = m.name; textSize = 16f; isChecked = values[m.onId] > 0.5f; setPadding(0, dp(14), 0, dp(4))
                    setOnCheckedChangeListener { _, on -> set(m.onId, if (on) 1f else 0f) }
                })
                for (k in m.knobs) {
                    fun fmt(v: Float) = "${k.label} : " + if (k.id in INTEGER_PARAMS) "${v.toInt()}" else "%.2f".format(v)
                    val text = label(fmt(values[k.id]))
                    box.addView(text)
                    box.addView(slider(values[k.id], k.min, k.max) {
                        val v = if (k.id in INTEGER_PARAMS) Math.round(it).toFloat() else it
                        set(k.id, v); text.text = fmt(v)
                    })
                }
            }
        }
        fill()
        endBypass = { restoreBypass() }
        AlertDialog.Builder(this).setTitle(if (track < 0) "Bus master" else "Effets, piste ${track + 1}")
            .setView(ScrollView(this).apply { addView(box) }).setPositiveButton("Fermer", null)
            .setOnDismissListener { restoreBypass(); endBypass = null; save() }.show()
    }

    private fun audioInfo() {
        val box = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setPadding(dp(16), dp(8), dp(16), dp(8)) }
        val prefs = getPreferences(MODE_PRIVATE)
        val offset = prefs.getFloat("offset", 0f)
        val text = label("Correction manuelle de latence : ${offset.toInt()} ms")
        box.addView(label(Native.stats(), 14f)); box.addView(text)
        box.addView(slider(offset, -100f, 200f) {
            prefs.edit().putFloat("offset", it).apply(); Native.setLatencyOffset(it); text.text = "Correction manuelle de latence : ${it.toInt()} ms"
        })
        box.addView(label("Prises trop tardives : augmentez. Appliqué à la prochaine prise."))
        AlertDialog.Builder(this).setTitle("Audio").setView(box).setPositiveButton("Fermer", null).show()
    }

    // ---------- import / export ----------
    private fun pickImport() {
        if (recFile != null) return
        startActivityForResult(Intent(Intent.ACTION_OPEN_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE).setType("audio/*"), REQ_IMPORT)
    }

    private fun askExport() {
        if (recFile != null || tracks.all { it.file.isEmpty() }) { toast("Rien à exporter"); return }
        val formats = arrayOf("WAV 24 bits", "WAV 32 bits float", "WAV 16 bits", "FLAC 16 bits", "AAC 256 kb/s (.m4a)")
        val rates = arrayOf("44100", "48000", "96000")
        fun spinner(items: Array<String>, sel: Int) = Spinner(this).apply {
            adapter = ArrayAdapter(this@MainActivity, android.R.layout.simple_spinner_dropdown_item, items); setSelection(sel)
        }
        val f = spinner(formats, 0); val r = spinner(rates, 1)
        val box = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setPadding(dp(16), dp(8), dp(16), dp(8)); addView(f); addView(r) }
        AlertDialog.Builder(this).setTitle("Exporter (dither TPDF en 16/24 bits)").setView(box)
            .setPositiveButton("Choisir le fichier") { _, _ ->
                exportFormat = f.selectedItemPosition
                exportRate = rates[r.selectedItemPosition].toInt()
                if (exportFormat == 4 && exportRate > 48000) exportRate = 48000
                val (mime, ext) = when (exportFormat) { 3 -> "audio/flac" to "flac"; 4 -> "audio/mp4" to "m4a"; else -> "audio/wav" to "wav" }
                startActivityForResult(Intent(Intent.ACTION_CREATE_DOCUMENT).addCategory(Intent.CATEGORY_OPENABLE)
                    .setType(mime).putExtra(Intent.EXTRA_TITLE, "mix.$ext"), REQ_EXPORT)
            }.setNegativeButton("Annuler", null).show()
    }

    override fun onActivityResult(code: Int, result: Int, data: Intent?) {
        val uri = data?.data ?: return
        if (result != RESULT_OK) return
        if (code == REQ_IMPORT) importFile(selected, uri) else if (code == REQ_EXPORT) exportFile(uri)
    }

    private fun background(title: String, work: () -> Unit, done: () -> Unit) {
        busy = true
        val dialog = AlertDialog.Builder(this).setMessage(title).setCancelable(false).show()
        Thread {
            val error = try { work(); null } catch (e: Exception) { e.message ?: e.javaClass.simpleName }
            ui.post {
                busy = false; dialog.dismiss()
                if (error == null) done() else toast("Échec : $error")
            }
        }.start()
    }

    private fun importFile(i: Int, uri: Uri) {
        val raw = File(cacheDir, "import.f32")
        val out = File(filesDir, "import_${System.currentTimeMillis()}.wav")
        background("Import…", {
            val (inRate, ch) = AudioIo.decode(this, uri, raw)
            check(Native.convert(raw.path, inRate, ch, out.path, rate)) { "conversion impossible" }
            raw.delete()
        }) {
            if (Native.setClip(i, out.path, 0)) { tracks[i].file = out.name; tracks[i].start = 0; save(); refresh() }
        }
    }

    private fun exportFile(uri: Uri) {
        val format = exportFormat; val outRate = exportRate
        busy = true
        Native.stop()  // le rendu hors ligne utilise les mêmes effets que le temps réel
        val wav = File(cacheDir, "render.wav")
        val encoded = File(cacheDir, "render.enc")
        background("Rendu en cours…", {
            val bits = when (format) { 0 -> 24; 1 -> 32; else -> 16 }
            check(Native.exportWav(wav.path, outRate, bits)) { "rendu impossible (espace disque ?)" }
            val result = if (format >= 3) { AudioIo.encode(wav, encoded, outRate, format == 3); encoded } else wav
            contentResolver.openOutputStream(uri)!!.use { o -> result.inputStream().use { it.copyTo(o) } }
            wav.delete(); encoded.delete()
        }) { toast("Export terminé"); if (visible) Native.start() }
    }

    // ---------- persistance ----------
    private fun array(a: FloatArray) = JSONArray().also { j -> a.forEach { j.put(it.toDouble()) } }
    private fun apply(track: Int, a: JSONArray) { for (id in 0 until a.length()) Native.setParam(track, id, a.getDouble(id).toFloat()) }

    private fun save() {
        val list = JSONArray()
        tracks.forEachIndexed { i, t ->
            list.put(JSONObject().put("file", t.file).put("start", t.start).put("gain", t.gain.toDouble())
                .put("pan", t.pan.toDouble()).put("mute", t.mute).put("solo", t.solo).put("fx", array(Native.getParams(i))))
        }
        val json = JSONObject().put("rate", rate).put("tracks", list).put("master", array(Native.getParams(-1)))
        val tmp = File(filesDir, "project.tmp")
        tmp.writeText(json.toString()); tmp.renameTo(projectFile)  // écriture atomique
    }

    private fun load(j: JSONObject) {
        val list = j.getJSONArray("tracks")
        for (i in 0 until minOf(TRACKS, list.length())) {
            val o = list.getJSONObject(i); val t = tracks[i]
            t.file = o.optString("file"); t.start = o.optLong("start"); t.gain = o.optDouble("gain", 1.0).toFloat()
            t.pan = o.optDouble("pan").toFloat(); t.mute = o.optBoolean("mute"); t.solo = o.optBoolean("solo")
            apply(i, o.getJSONArray("fx")); Native.setMix(i, t.gain, t.pan, t.mute, t.solo); restoreClip(i)
        }
        apply(-1, j.getJSONArray("master"))
        Native.setLatencyOffset(getPreferences(MODE_PRIVATE).getFloat("offset", 0f))
    }
}
