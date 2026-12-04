# Installer des plugins CLAP dans ChooChooTracker

## Choisir le bon fichier

Prendre la version **CLAP** du plugin, pour le bon OS et la bonne architecture.
Un plugin Windows ne fonctionne pas sous Linux, et un plugin Linux x86_64 ne
fonctionne pas sur une console ARM64. Renommer un VST en `.clap` ne le convertit
pas. Sur macOS, conserver le bundle `.clap` complet.

Installer aussi les ressources et dependances demandees par le fabricant.
Relancer ChooChooTracker apres installation. Les synthetiseurs apparaissent dans
la famille d'instruments **CLAP**, les effets dans la famille d'inserts **CLAP**.
ChooChooTracker expose les parametres, pas la fenetre graphique du plugin.

## Dossiers reconnus

| Plateforme | Installation utilisateur | Installation globale |
| --- | --- | --- |
| Windows | `%LOCALAPPDATA%\Programs\Common\CLAP` | `%COMMONPROGRAMFILES%\CLAP` |
| Linux | `~/.clap` | `/usr/lib/clap` |
| macOS | `~/Library/Audio/Plug-Ins/CLAP` | `/Library/Audio/Plug-Ins/CLAP` |

`~` designe le dossier personnel du processus qui lance CCT, pas forcement celui
de la session SSH. Sous Windows, coller le chemin avec les `%...%` dans la barre
d'adresse de l'Explorateur.

Pour un autre dossier, definir **CLAP_PATH** avant de lancer CCT. Plusieurs
chemins se separent par `;` sous Windows et par `:` sous Linux/macOS. Ces chemins
s'ajoutent aux dossiers ci-dessus. CCT parcourt aussi leurs sous-dossiers.

Les versions Web et PS4 ne peuvent pas charger de plugins CLAP natifs.

## Consoles Linux ARM64 : NextUI, PortMaster, SNDStation

Utiliser des plugins **Linux AArch64 / ARM64**, compatibles avec les bibliotheques
systeme de la console. Les plugins Android ARM64 ne sont pas interchangeables
avec ceux de Linux.

### Configuration de la console NextUI de test

- Copier les fichiers `.clap` dans **`CLAP` a la racine de la microSD**, soit
  `/mnt/SDCARD/CLAP`.
- Le dossier standard `/usr/lib/clap` a ete relie a ce dossier sur cet OS.
  Ce lien evite de remplir la memoire interne et fonctionne meme lorsque NextUI
  lance les applications avec `HOME=/`.
- Garder le sous-dossier **`CLAP/lib`** : il contient les dependances privees des
  plugins de test, sans remplacer les bibliotheques systeme.
- Ce lien est une configuration de cette installation, pas une fonction
  automatique du `.pak`. Sur un autre OS ou une autre installation, configurer
  le dossier standard ou `CLAP_PATH` a nouveau.

Sur PortMaster et SNDStation, utiliser les dossiers Linux ci-dessus ou
`CLAP_PATH` ; ne pas supposer que le dossier personnel est le dossier du jeu.

## Plugins precompiles installes pour les tests

Source officielle :
[DPF-Plugins v1.7, Linux ARM64](https://github.com/DISTRHO/DPF-Plugins/releases/tag/v1.7).

- **Nekobi** : synthetiseur, 8 parametres.
- **MVerb** : reverberation, 9 parametres.
- **3 Band EQ** : egaliseur, 6 parametres.

Leurs chemins de bibliotheques ont ete ajustes pour utiliser `CLAP/lib`.
Detection, parametres, sauvegarde/restauration d'etat et traitement audio ont ete
verifies sur la console avec l'hote CLAP de CCT. Ces plugins sont installes pour
les tests personnels ; ils ne sont pas inclus dans le paquet CCT distribue.

**Limite de ce lot :** aucun de ces trois plugins n'annonce de parametres
`CLAP_PARAM_IS_MODULATABLE`. Leurs parametres restent editables manuellement,
mais ne sont donc pas proposes en FX lanes ni en destinations de modulation.
Pour tester ces fonctions, choisir un plugin qui expose cette capacite CLAP.
Le navigateur de presets natifs exige aussi les extensions CLAP
`preset-discovery` et `preset-load` ; tous les plugins ne les implementent pas.
