# DjentForge (VST3 pour Reaper)

## Obtenir le plugin sans rien installer (GitHub)
1. Créez un dépôt sur github.com et envoyez-y le contenu de ce dossier.
2. Le dossier `.github` est caché. S'il manque : Add file > Create new file,
   nom `.github/workflows/build.yml`, collez le contenu de `build.yml.txt`.
3. Onglet Actions > build > téléchargez l'artefact Windows ou macOS.

## Ou compiler chez vous (CMake, Git, Visual Studio 2022 C++ ou Xcode)
    cmake -B build -DCMAKE_BUILD_TYPE=Release
    cmake --build build --config Release

## Installer
- Windows : copier `DjentForge.vst3` dans `C:\Program Files\Common Files\VST3`
- macOS : dans `~/Library/Audio/Plug-Ins/VST3`, puis
  `xattr -cr ~/Library/Audio/Plug-Ins/VST3/DjentForge.vst3`
- Reaper : Options > Preferences > Plug-ins > VST > Re-scan

## Utilisation
Guitare sur l'entrée gauche (ou piste mono), en entrée Hi-Z.
Chaîne : entrée, gate, tight, push, ampli, tonalité, super cut, master, IR, EQ, chorus, delay, sortie.
Double-clic sur un potard : valeur par défaut.

Point de départ : Gain 6, Tight 7, Push 6, Middle 6, Super Cut 3, et une IR de baffle 4x12.

JUCE est soumis à sa propre licence (AGPLv3 ou commerciale) si vous distribuez le plugin.

## Accordeur
En bas de la fenêtre (référence La 440 Hz). Vert = juste. « Muet » coupe la sortie pendant l'accordage.
