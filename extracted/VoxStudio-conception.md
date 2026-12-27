# VoxStudio : conception

## 1. Architecture

    UI (Kotlin, Views) ──JNI : paramètres atomiques──► Moteur (C++ / Oboe)
    Micro ─► callback audio ─► ring buffer sans verrou ─► thread d'écriture ─► WAV float32
    WAV (mmap + préchargement) ─► piste : voix ─► espace ─► gain/pan ─► bus master ─► sortie
    Import : MediaCodec ─► PCM float ─► rééchantillonnage ─► WAV du projet
    Export : même mixeur, hors ligne ─► SRC ─► dither ─► WAV, ou FLAC/AAC par MediaCodec

| Module | Fichiers | Rôle |
|---|---|---|
| Moteur audio | engine.cpp | flux, transport, enregistrement |
| Mixeur et DSP | mixer.h, dsp.h | portable, testé sur PC |
| Fichiers audio | wav.h, AudioIo.kt | WAV, SRC, codecs |
| Interface | MainActivity.kt, Params.kt | pistes, effets, dialogues |
| Persistance | project.json (écriture atomique) | pistes et réglages |

Règle temps réel : dans le callback, aucune allocation, aucun verrou, aucun accès fichier explicite.
Réserve : la lecture par mmap peut provoquer un défaut de page si le préchargement est en retard.
Si des craquements apparaissent sur un appareil lent, passer à un streaming par ring buffer.

## 2. Choix techniques

- C++17 pour l'audio : pas de ramasse-miettes dans le chemin temps réel.
- Oboe 1.11.2 : AAudio à partir d'Android 8.1, OpenSL ES en dessous.
- Views classiques, sans AndroidX : APK léger, rendu GPU minimal.
- SDK minimum 21 (Android 5.0), plancher du NDK r28. Compromis : latence souvent élevée avant 8.1.

### Latence
- Modes LowLatency et Exclusive demandés ; repli automatique en Shared.
- Buffer de sortie = 2 bursts. Un burst : souvent 96 à 240 trames (2 à 5 ms à 48 kHz).
  Si les xruns montent, essayer 3 bursts (setBufferSizeInFrames dans engine.cpp).
- Projet à la fréquence native de l'appareil, pour garder le chemin rapide.
- Écoute directe sans effets, casque filaire. Le Bluetooth ajoute une latence très supérieure.
- Alignement des prises : latences d'entrée et de sortie rapportées par le système, plus réglage manuel.
- Mesure : bouton « Audio » (API, burst, xruns), application OboeTester du dépôt Oboe
  (mesure aller-retour avec câble loopback), ou enregistrement d'un clic et comparaison des pics.

## 3. Plug-ins

Charge CPU : ordre de grandeur estimé par piste mono à 48 kHz sur un cœur d'entrée de gamme. Non mesuré.

| Module demandé | Dans le prototype | Option libre | Difficulté | CPU estimé | Risque |
|---|---|---|---|---|---|
| EQ 2 bandes, coupe-bas | maison (biquads RBJ) | inutile | faible | < 1 % | clics si réglage brusque |
| EQ chirurgical / accordable | 1 bande paramétrique, Q jusqu'à 18 | inutile | faible | < 1 % | ajouter des bandes et un analyseur |
| EQ dynamique | 1 bande | inutile | moyenne | 1 % | réglage des constantes de temps |
| De-Esser | maison, soustraction du haut | inutile | moyenne | 1 % | zézaiement si excessif |
| Denoise | expandeur seulement | RNNoise (BSD) | faible / moyenne | < 1 % / à mesurer | l'expandeur n'ôte pas le bruit sous la voix ; RNNoise exige 48 kHz |
| Compresseur | maison | inutile | faible | 1 % | pompage |
| Type RVox | « Niveleur vocal » maison | aucune copie exacte | moyenne | 1 % | réglage à l'oreille |
| Saturation | tanh | Airwindows (MIT) | faible | 1 % | repliement : ajouter un suréchantillonnage |
| Enhancer | excitateur d'aigus | inutile | faible | 1 % | dureté, repliement |
| Delay | maison | inutile | faible | < 1 % | |
| Reverb | type Freeverb | Freeverb (domaine public) | faible | 2 à 4 % | son métallique |
| Chœur vocal | 3 retards modulés | inutile | faible | 2 % | effet chorus, pas une vraie chorale |
| Limiteur master | crête-échantillon | libebur128 (MIT) pour les LUFS | moyenne | 1 % | pas de true peak ni de lookahead |
| Auto-Key | YIN + profils de Krumhansl, hors ligne | libKeyFinder (GPL) | moyenne | ponctuel | confond relatives majeure et mineure |
| Auto-Tune | YIN + décaleur synchrone | Signalsmith Stretch (MIT), Rubber Band (GPL), WORLD (BSD modifiée) | **très élevée** | 3 à 8 % | artefacts, formants, erreurs d'octave |
| Newtone | **non implémenté** | WORLD ou Signalsmith Stretch | **très élevée** | hors ligne | voir ci-dessous |

Noms : Auto-Tune, RVox et Newtone sont des produits d'éditeurs tiers. Utilisez vos propres noms dans l'application.

### Alternatives réalistes
- **Auto-Tune** : garder la correction simple (fournie), pour de petites corrections avec la bonne tonalité.
  Étape suivante : détecteur pYIN avec lissage, puis décalage par Signalsmith Stretch avec gestion des formants.
  Le faire au rendu de la piste (hors temps réel) coûte moins de CPU et sonne mieux.
- **Newtone** : éditeur hors ligne par notes. Détecter les notes, les afficher en blocs, permettre de les
  déplacer au demi-ton, resynthétiser seulement les notes modifiées. Sans étirement ni courbe libre au début.

## 4. Feuille de route

| Étape | Livrable | Critère de validation | État |
|---|---|---|---|
| 1 | Enregistrement et lecture faible latence | 10 min sans xrun, prises alignées | code fourni, à valider sur appareil |
| 2 | Chaîne d'effets, A/B, bypass, import, export | écoute comparative, export relu dans un autre logiciel | base fournie |
| 3 | RNNoise, suréchantillonnage, LUFS, true peak, MP3 (LAME, LGPL), Ogg | mesures de référence | à faire |
| 4 | Forme d'onde, timeline, découpe, annulation, métronome | montage d'un morceau complet | à faire |
| 5 | Correction avancée et éditeur de notes | tests sur plusieurs voix | à faire |
| 6 | Interface finale : thème, potentiomètres, vumètres, profils tablette | tests utilisateurs | à faire |

## Limites actuelles
- 8 pistes, une prise par piste (les anciens fichiers restent dans le stockage privé).
- Pas d'export MP3 (Android n'a pas d'encodeur MP3 ; ajouter LAME). L'import MP3 passe par MediaCodec.
- FLAC en 16 bits, sans durée totale dans l'en-tête. AAC limité à 48 kHz.
- Exporter en 96 kHz n'ajoute aucune qualité à un projet en 48 kHz.
- La correction de hauteur ne traite que les sources mono.
- Désinstaller l'application efface les projets : exporter avant.
