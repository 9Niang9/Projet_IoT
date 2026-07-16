# CuveGuard — Surveillance de cuve d'eau avec remplissage automatique

Projet IoT — Master 1 IA
Groupe : **GROUPE1** *(à adapter dans le nom du zip rendu)*

## 1. Contenu du dépôt

```
diagram.json        Câblage Wokwi (ESP32 + HC-SR04 + DHT22 + relais + LEDs + buzzer)
sketch.ino           Firmware ESP32
libraries.txt        Bibliothèques Arduino nécessaires
agent.py              Agent Python (décision automatique + télémétrie agent)
config.example.py    Modèle de configuration (tokens masqués) — à copier en config.py
requirements.txt      Dépendances Python de l'agent
dashboard.json         Export du dashboard ThingsBoard (à importer)
demo.mp4/webm         Vidéo de démonstration (15 min max)
```

## 2. Prérequis

- Un compte [Wokwi](https://wokwi.com) (gratuit, suffisant pour ce projet).
- Un compte sur **eu.thingsboard.cloud**.
- Python 3.10+ pour l'agent.

## 3. Lancer la simulation Wokwi

1. Créer un nouveau projet Wokwi (ESP32) et importer `diagram.json`, `sketch.ino` et `libraries.txt`
   (ou copier-coller le contenu de `sketch.ino` dans l'éditeur en ligne).
2. Dans `sketch.ino`, renseigner le vrai **Access Token** du device ESP32 (`TB_TOKEN`), obtenu à
   l'étape 4 ci-dessous.
3. Lancer la simulation. Le Serial Monitor affiche la connexion Wi-Fi, la connexion MQTT, puis les
   lectures de capteurs et la télémétrie envoyée toutes les 2 secondes.
4. **Faire varier le niveau d'eau** : pendant la simulation, cliquer sur le capteur HC-SR04 dans
   Wokwi pour ouvrir son slider de distance, et le déplacer pour simuler une cuve qui se vide/remplit.
   - Distance proche de `DIST_CUVE_PLEINE_CM` (2 cm par défaut) → cuve pleine (~100 %).
   - Distance proche de `DIST_CUVE_VIDE_CM` (20 cm par défaut) → cuve vide (~0 %).
   - Ces deux constantes sont modifiables en haut de `sketch.ino` selon votre montage.

## 4. Configuration ThingsBoard

1. Se connecter sur `eu.thingsboard.cloud` et créer **deux devices** :
   - `ESP32-CuveGuard` (profil par défaut) → noter son **Access Token** (utilisé dans `sketch.ino`)
     et son **Device ID** (onglet *Details*, utilisé dans `config.py` de l'agent).
   - `Agent-CuveGuard` → noter son **Access Token** (utilisé dans `config.py`, clé
     `AGENT_DEVICE_TOKEN`).
2. Vérifier qu'un utilisateur (tenant ou customer) existe avec un identifiant/mot de passe utilisable
   par l'agent pour l'API REST (login utilisé dans `config.py`, clés `TB_USERNAME` / `TB_PASSWORD`).
3. Importer le dashboard : **Dashboards → Import dashboard → sélectionner `dashboard.json`**.
   Une fois importé, vérifier que les widgets sont bien reliés au device `ESP32-CuveGuard`
   (et `Agent-CuveGuard` pour les widgets `agentDecision` / `observedLevelPct`) — l'import peut
   demander de réassocier les alias de device si les noms diffèrent.

## 5. Lancer l'agent Python

```bash
pip install -r requirements.txt
cp config.example.py config.py
# éditer config.py avec vos vraies valeurs (host, identifiants, device ID, token agent)
python agent.py
```

L'agent tourne en boucle (toutes les `INTERVALLE_BOUCLE_S` secondes, 5 s par défaut) :
il lit `waterLevelPct` / `manualMode` / `pumpOn` sur ThingsBoard, applique les seuils 30 % / 90 %
si le mode est automatique, envoie la RPC `setPump` si nécessaire, et publie sa propre télémétrie
(`agentDecision`, `observedLevelPct`, `pumpCommandSent`, `autoMode`).

**Important** : en mode manuel (basculé depuis le dashboard), l'agent n'envoie jamais de RPC
`setPump` — il se contente d'observer et publie `agentDecision = "HOLD"`.

## 6. Points de configuration à connaître

- **Anti-rafale pompe** : géré à deux niveaux —
  - firmware : délai minimum de 3 s entre deux changements d'état réels du relais
    (`MIN_PUMP_TOGGLE_INTERVAL_MS` dans `sketch.ino`) ;
  - agent : ne renvoie une commande que si l'état cible diffère de l'état actuel connu (`pumpOn`).
- **Alerte locale** : LED rouge dès que le niveau passe sous 30 % (`alertLevel = 1`), buzzer
  additionnel sous 15 % (`alertLevel = 2`). Gérée entièrement côté firmware, indépendamment du
  MQTT/agent.
- **Calibration HC-SR04** : à ajuster selon la hauteur réelle du capteur dans votre montage
  (`DIST_CUVE_VIDE_CM`, `DIST_CUVE_PLEINE_CM` dans `sketch.ino`).

## 7. Sécurité / rendu

Le fichier `config.py` (avec les vrais tokens/mots de passe) **ne doit pas** être inclus dans le
zip rendu — seul `config.example.py` (valeurs masquées) y figure. De même, `TB_TOKEN` dans
`sketch.ino` doit être remis à une valeur factice avant l'export si le sketch réel est laissé dans
le zip.
