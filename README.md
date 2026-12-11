# MIOT — Projet IoT (ESP32 + MQTT + Flask)

Projet IoT complet : un **ESP32 émetteur** (télécommande IR + capteur de lumière)
publie ses mesures sur un broker MQTT public, un **serveur Python** (Flask)
traduit les codes IR en ordres, les historise dans Firebase et affiche un
**tableau de bord web**, et un **ESP32 récepteur** exécute les ordres
(lampe RGB, relais, servo, buzzer) puis renvoie son état.

```
┌───────────┐  iot/ir/code            ┌─────────────┐
│ Publisher │  iot/capteurs/ldr  ───► │   HiveMQ    │
│  (ESP32)  │                         │ broker :1883│
└───────────┘                         └──────┬──────┘
                                             │ iot/actionneurs/cmd
                                             ▼
                                     ┌──────────────┐
                                     │  Subscriber  │
                                     │   (ESP32)    │
                                     └──────┬───────┘
                                            │ iot/actionneurs/etat
                                            ▼
   Tableau de bord  ◄──── serveur.py ──── HiveMQ + Firebase Realtime DB
```

## 1. Contenu du dépôt

| Chemin | Rôle |
| --- | --- |
| `server.py` | Serveur Flask : MQTT, traduction IR → ordres, stockage Firebase, API + dashboard |
| `templates/index.html` | Tableau de bord (servo, lampe, relais, LDR, journal temps réel) |
| `requirements.txt` | Dépendances Python |
| `run.cmd` | Lancement en un clic sous Windows (Windows seulement) |
| `Publisher/` | Projet PlatformIO de l'ESP32 émetteur (IR + LDR + OLED) |
| `Subscriber/` | Projet PlatformIO de l'ESP32 récepteur (servo, relais, buzzer, LED RGB) |
| `cerveau.js` | Ancienne version Node du middleware — **non utilisée** par la version actuelle |

## 2. Prérequis

- **Python 3.10 ou plus récent** (avec `python` dans le PATH)
- **Node/PlatformIO** : [VS Code](https://code.visualstudio.com/) + extension
  **PlatformIO IDE** (ou PlatformIO Core en ligne de commande)
- Extension **Wokwi** pour VS Code (simulation des deux ESP32)
- Un compte Firebase avec une **Realtime Database** (facultatif : sans lui, le
  serveur continue de fonctionner en mémoire)

## 3. Lancer le serveur

### Option A — Windows, en un clic

Double-clique sur **`run.cmd`**. Le script installe les dépendances si besoin,
puis démarre le serveur et ouvre le tableau de bord :
<http://localhost:5000>

### Option B — manuel (Windows, macOS ou Linux)

```bash
python -m pip install -r requirements.txt
python server.py
```

Puis ouvrir <http://localhost:5000>.

Le broker utilisé par défaut est **`broker.hivemq.com:1883`** (public, aucun
compte nécessaire). Le terminal doit afficher `[MQTT] connecte a ...` ; en cas
de coupure, la reconnexion est automatique.

### Variables d'environnement (facultatives)

| Variable | Défaut | Rôle |
| --- | --- | --- |
| `MQTT_HOST` | `broker.hivemq.com` | Broker MQTT |
| `MQTT_PORT` | `1883` | Port du broker |
| `HTTP_PORT` | `5000` | Port du tableau de bord |
| `SEUIL_SOMBRE` | `2500` | Seuil LDR d'allumage automatique de la lampe |
| `FIREBASE_CLE` | — | Chemin du fichier de clé de service Firebase |
| `FIREBASE_URL` | — | URL de la Realtime Database |
| `FIREBASE_PATH` | `projet11/evenements` | Chemin des événements dans la base |

Exemple (bash) : `MQTT_HOST=test.mosquitto.org HTTP_PORT=5001 python server.py`

### Configurer Firebase (facultatif)

1. Console Firebase → *Paramètres du projet* → *Comptes de service* →
   **Générer une nouvelle clé privée** : cela télécharge un fichier
   `...-firebase-adminsdk-....json`.
2. Place ce fichier à la racine du projet **(il est ignoré par Git : ne le
   publie jamais)**. Le serveur le détecte automatiquement.
3. Crée une **Realtime Database** et vérifie que l'URL est du type
   `https://<projet>-default-rtdb.europe-west1.firebasedatabase.app`.
   Si besoin, écris cette URL dans `firebase-url.txt` ou utilise `FIREBASE_URL`.

Si Firebase n'est pas configuré, le badge du dashboard indique
« Mémoire · Firebase hors ligne » : tout le reste continue de fonctionner.

## 4. Les cartes ESP32 (Wokwi)

Les deux dossiers `Publisher/` et `Subscriber/` sont des projets
**PlatformIO** prêts pour Wokwi.

1. Ouvre `Publisher/` dans VS Code (extension PlatformIO installée) et clique
   sur **Build**. Recommence avec `Subscriber/`.
2. Dans les deux dossiers, `wokwi.toml` pointe déjà vers
   `.pio/build/esp32dev/firmware.bin` et `firmware.elf`.
3. Ouvre `diagram.json` puis lance la simulation avec la commande Wokwi
   (*Start Simulation*).
4. Les cartes se connectent au Wi-Fi `Wokwi-GUEST` puis au broker
   `broker.hivemq.com` : le PC n'a rien à configurer en plus.

> Pour utiliser un autre broker, modifie `MQTT_HOST` dans
> `Publisher/src/main.cpp` et `Subscriber/src/main.cpp`, puis rebuild.

### Ce que fait l'émetteur (`Publisher`)

- décode la télécommande IR et publie `{"code":"FF16E9"}` sur `iot/ir/code` ;
- lit la LDR et publie `{"ldr":1850}` sur `iot/capteurs/ldr` toutes les 2 s ;
- affiche les informations sur l'écran OLED.

### Ce que fait le récepteur (`Subscriber`)

- écoute `iot/actionneurs/cmd` ;
- exécute les ordres : `lampe` (couleur blanche), `relais`, `servo` (0–180°),
  `buzzer` ;
- republie son état sur `iot/actionneurs/etat`.

## 5. Utiliser le tableau de bord

Une fois le serveur et au moins une carte lancés :

- **Servo** : curseur 0–180° ou boutons *Fermer / Mi-ouvert / Ouvrir*.
- **Lampe** : *Allumer* / *Éteindre*.
- **Relais** : *Fermer* / *Ouvrir*.
- **Buzzer** : *Bip*.
- **Télécommande IR** : simule l'émetteur en publiant un code IR.
- **Journal temps réel** : messages IR, LDR, ordres, états et automatismes ;
  les événements sont aussi écrits dans Firebase quand il est configuré.

Un **automatisme** allume la lampe si la luminosité LDR passe au-dessus du
seuil `SEUIL_SOMBRE` (30 s minimum entre deux déclenchements).

Les commandes sont reçues et appliquées par le subscriber uniquement : la
position du servo affichée est toujours celle **rapportée** par la carte.

## 6. Topics et format des messages

| Topic | Publié par | Écouté par | Charge utile |
| --- | --- | --- | --- |
| `iot/ir/code` | Publisher | serveur | `{"code":"FF16E9"}` |
| `iot/capteurs/ldr` | Publisher | serveur | `{"ldr":1850}` |
| `iot/actionneurs/cmd` | serveur | Subscriber | `{"action":"servo","angle":90}` |
| `iot/actionneurs/etat` | Subscriber | serveur | `{"lampe":true,"relais":false,"servo":90}` |

Ordres acceptés sur `iot/actionneurs/cmd` :

```json
{"action": "lampe",  "valeur": true}
{"action": "relais", "valeur": false}
{"action": "servo",  "angle": 110}
{"action": "buzzer"}
```

## 7. Correspondance télécommande / actions

| Code IR | Action | Bouton (exemple) |
| --- | --- | --- |
| `FF16E9` | Lampe ON | 0 |
| `FF0CF3` | Lampe OFF | 1 |
| `FF18E7` | Relais OFF | 2 |
| `FF5EA1` | Relais ON | 3 |
| `FF08F7` | Servo 0° | 4 |
| `FF1CE3` | Servo 90° | 5 |
| `FF5AA5` | Servo 180° | 6 |
| `FF42BD` | Buzzer | 7 |

Pour changer un code, appuie sur la touche voulue et lis le code affiché dans
la console du publisher et sur son écran OLED, puis mets à jour `TABLE_IR`
dans `server.py`.

## 8. API du serveur

| Méthode | Route | Description |
| --- | --- | --- |
| `GET` | `/` | Tableau de bord |
| `GET` | `/api/etat` | État complet (MQTT, appareils, actionneurs, compteurs) |
| `GET` | `/api/historique` | Derniers événements enregistrés |
| `POST` | `/api/commande` | Envoie un ordre (même JSON que ci-dessus) |
| `POST` | `/api/ir` | Simule un code IR, ex. `{"code":"FF16E9"}` |

## 9. Dépannage

| Symptôme | Piste |
| --- | --- |
| `[ERREUR] Python introuvable` | Installe Python 3.10+ en cochant « Add python.exe to PATH » |
| Le badge MQTT reste rouge | Vérifie la connexion Internet, le broker et le port 1883 |
| « Mémoire · Firebase hors ligne » | Clé de service absente/invalide ou URL de la base incorrecte (survole le badge pour la raison) |
| Les cartes n'apparaissent pas | Build PlatformIO terminé ? Simulation lancée ? Même broker dans les deux firmwares ? |
| Rien ne bouge sur la carte | Un autre client utilise le même `clientId` (deux simulations identiques) |
| Le servo ne réagit pas | Le code IR n'existe pas dans `TABLE_IR` : le journal affiche « aucun ordre connu » |

## 10. Sécurité

- Le fichier de clé Firebase (`*firebase-adminsdk*.json`) contient un secret
  et **ne doit jamais être poussé sur GitHub**, il est déjà dans `.gitignore`.
- `broker.hivemq.com` est un broker public : tout le monde peut lire les
  topics. Ne publie aucune donnée sensible.
