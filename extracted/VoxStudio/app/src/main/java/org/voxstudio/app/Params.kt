package org.voxstudio.app

/** Même ordre que l'énumération Param de dsp.h. */
class Knob(val id: Int, val label: String, val min: Float, val max: Float)
class Module(val name: String, val onId: Int, val knobs: List<Knob>)

val MODULES = listOf(
    Module("Denoise (expandeur)", 0, listOf(Knob(1, "Seuil dB", -80f, -20f))),
    Module("Correction de hauteur", 2, listOf(Knob(3, "Tonique 0=Do … 11=Si", 0f, 11f),
        Knob(4, "Gamme 0=chrom. 1=maj. 2=min.", 0f, 2f), Knob(5, "Intensité", 0f, 1f), Knob(6, "Vitesse ms", 1f, 200f))),
    Module("EQ 2 bandes + coupe-bas + chirurgical", 7, listOf(Knob(8, "Coupe-bas Hz", 20f, 300f),
        Knob(9, "Graves dB", -12f, 12f), Knob(10, "Aigus dB", -12f, 12f), Knob(11, "Bande : fréquence Hz", 60f, 12000f),
        Knob(12, "Bande : Q", 0.3f, 18f), Knob(13, "Bande : gain dB", -18f, 12f))),
    Module("EQ dynamique", 14, listOf(Knob(15, "Fréquence Hz", 100f, 10000f), Knob(16, "Seuil dB", -60f, 0f), Knob(17, "Atténuation max dB", 0f, 12f))),
    Module("De-esser", 18, listOf(Knob(19, "Fréquence Hz", 3000f, 10000f), Knob(20, "Seuil dB", -60f, 0f))),
    Module("Compresseur", 21, listOf(Knob(22, "Seuil dB", -48f, 0f), Knob(23, "Ratio", 1f, 20f), Knob(24, "Attaque ms", 0.1f, 100f),
        Knob(25, "Relâchement ms", 20f, 600f), Knob(26, "Gain de sortie dB", 0f, 18f))),
    Module("Niveleur vocal (un bouton)", 27, listOf(Knob(28, "Quantité", 0f, 1f))),
    Module("Saturation", 29, listOf(Knob(30, "Drive dB", 0f, 24f))),
    Module("Enhancer (air)", 31, listOf(Knob(32, "Quantité", 0f, 1f))),
    Module("Chœur vocal", 33, listOf(Knob(34, "Mix", 0f, 1f))),
    Module("Delay", 35, listOf(Knob(36, "Temps ms", 20f, 1000f), Knob(37, "Feedback", 0f, 0.9f), Knob(38, "Mix", 0f, 1f))),
    Module("Reverb", 39, listOf(Knob(40, "Taille", 0f, 1f), Knob(41, "Amortissement", 0f, 1f), Knob(42, "Mix", 0f, 1f))),
    Module("Limiteur", 43, listOf(Knob(44, "Plafond dB", -12f, 0f)))
)
val INTEGER_PARAMS = setOf(3, 4)
