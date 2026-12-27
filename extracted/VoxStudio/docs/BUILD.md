# Compiler VoxStudio

Internet est nécessaire une fois sur le PC (Gradle, SDK, Oboe). L'application n'en a jamais besoin.

## Avec Android Studio
1. Installer une version récente d'Android Studio compatible avec AGP 9.5.
2. File > Open > dossier VoxStudio. Accepter la synchronisation.
3. SDK Manager : Android SDK Platform 36, Build-Tools 36, NDK 28.2.13676358, CMake 3.22.1.
4. Brancher le téléphone (débogage USB activé) puis Run, ou Build > Build APK(s).
   APK debug : app/build/outputs/apk/debug/app-debug.apk (déjà signé avec la clé de debug).

La première synchronisation peut prendre plus de quelques minutes à cause des téléchargements.

## APK release signé
Créer la clé une seule fois, à la racine du projet, et la sauvegarder (sans elle, pas de mise à jour) :

    keytool -genkeypair -v -keystore vox.jks -keyalg RSA -keysize 4096 -validity 10000 -alias vox

Créer keystore.properties à la racine (ne pas le partager) :

    storeFile=vox.jks
    storePassword=VOTRE_MOT_DE_PASSE
    keyAlias=vox
    keyPassword=VOTRE_MOT_DE_PASSE

Puis :

    ./gradlew assembleRelease          (Windows : gradlew.bat assembleRelease)

Sortie : app/build/outputs/apk/release/app-release.apk
Vérifier : apksigner verify -v app-release.apk
Installer : adb install app-release.apk, ou copier l'APK sur le téléphone et autoriser la source.

## Sans Android Studio
Pousser le dossier sur un dépôt GitHub : le workflow .github/workflows/build.yml produit un APK debug
téléchargeable dans l'onglet Actions.

## Paramètres
| Paramètre | Valeur |
|---|---|
| AGP / Gradle / JDK | 9.5.3 / 9.6.0 / 17 |
| compileSdk / targetSdk / minSdk | 36 / 36 / 21 |
| NDK / CMake | 28.2.13676358 / 3.22.1 |
| STL | c++_shared (requis par le paquet prefab d'Oboe) |
| ABI | armeabi-v7a, arm64-v8a, x86_64 |

## Permissions
Une seule : RECORD_AUDIO (demandée au premier enregistrement). Pas d'INTERNET.
L'import et l'export utilisent le sélecteur de fichiers du système, sans permission de stockage.

## Tests DSP sur PC (Linux, macOS)
    cd tests && g++ -std=c++17 -O2 -I../app/src/main/cpp host_test.cpp -o t && ./t

## Liste de contrôle au premier lancement
1. Bouton Audio : noter l'API (AAudio ou OpenSLES), le mode et le burst.
2. Enregistrer 30 s avec casque filaire, relire, vérifier l'alignement.
3. Importer un MP3, activer des effets, exporter en WAV 24 bits.
4. Brancher et débrancher le casque pendant la lecture.
