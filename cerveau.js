// Cerveau du projet 11.
// Aujourd'hui il tourne sur le PC. Le jour du materiel, ce fichier
// est copie sur la Raspberry Pi et le broker Aedes est remplace par Mosquitto.

const fs = require("fs");
const net = require("net");
const path = require("path");
const express = require("express");
const mqtt = require("mqtt");
const { DatabaseSync } = require("node:sqlite");

const MQTT_PORT = 1883;
const HTTP_PORT = 3000;
const SEUIL_SOMBRE = 2500;

const TABLE_IR = {
  FF30CF: { action: "lampe", valeur: true },
  FF18E7: { action: "lampe", valeur: false },
  FF7A85: { action: "relais", valeur: true },
  FF10EF: { action: "relais", valeur: false },
  FF38C7: { action: "servo", angle: 90 },
  FF5AA5: { action: "servo", angle: 0 },
  FF42BD: { action: "buzzer" },
};

// Cle de service Firebase : FIREBASE_CLE, puis firebase-cle.json,
// puis n'importe quel fichier *firebase-adminsdk*.json du dossier.
function trouverCle() {
  if (process.env.FIREBASE_CLE) return path.resolve(process.env.FIREBASE_CLE);
  const parDefaut = path.join(__dirname, "firebase-cle.json");
  if (fs.existsSync(parDefaut)) return parDefaut;
  const candidat = fs
    .readdirSync(__dirname)
    .filter((f) => /firebase-adminsdk.*\.json$/i.test(f))
    .map((f) => path.join(__dirname, f))
    .find((f) => fs.statSync(f).isFile());
  return candidat || null;
}

// URL de la Realtime Database : FIREBASE_URL, puis firebase-url.txt,
// sinon deduite du project_id de la cle.
function trouverUrl(cle) {
  if (process.env.FIREBASE_URL) return process.env.FIREBASE_URL.trim();
  const urlPath = path.join(__dirname, "firebase-url.txt");
  if (fs.existsSync(urlPath)) return fs.readFileSync(urlPath, "utf8").trim();
  return "https://" + cle.project_id + "-default-rtdb.europe-west1.firebasedatabase.app";
}

// Chemin dans la Realtime Database : FIREBASE_PATH, puis firebase-path.txt,
// sinon projet11/evenements.
function trouverCheminBase() {
  let brut = process.env.FIREBASE_PATH;
  if (!brut) {
    const p = path.join(__dirname, "firebase-path.txt");
    if (fs.existsSync(p)) brut = fs.readFileSync(p, "utf8").trim();
  }
  return String(brut || "projet11/evenements")
    .split("/")
    .filter(Boolean)
    .join("/");
}

// Broker MQTT : MQTT_URL, puis mqtt-url.txt, sinon le broker local Aedes.
// Un fichier mqtt-url.txt pointant vers HiveMQ rend les cartes Wokwi joignables.
function trouverMqttUrl() {
  if (process.env.MQTT_URL) return process.env.MQTT_URL.trim();
  const p = path.join(__dirname, "mqtt-url.txt");
  if (fs.existsSync(p)) return fs.readFileSync(p, "utf8").trim();
  return "mqtt://127.0.0.1:" + MQTT_PORT;
}

const MQTT_URL = trouverMqttUrl();
const BROKER_LOCAL = /^(mqtt:\/\/)?(127\.0\.0\.1|localhost)(:\d+)?\/?$/.test(MQTT_URL);

const clePath = trouverCle();
const cheminBase = trouverCheminBase();
let cloud = null;
let cloudBase = cheminBase;
let stockage = "locale";

// La base locale existe toujours : elle sert de secours si Firebase tombe.
const dataDir = path.join(__dirname, "data");
fs.mkdirSync(dataDir, { recursive: true });
const db = new DatabaseSync(path.join(dataDir, "iot_ir.sqlite"));
db.exec(`
  CREATE TABLE IF NOT EXISTS evenements (
    id INTEGER PRIMARY KEY AUTOINCREMENT,
    type TEXT NOT NULL,
    donnees TEXT NOT NULL,
    date_evt TEXT DEFAULT CURRENT_TIMESTAMP
  )
`);

if (clePath) {
  const { initializeApp, cert } = require("firebase-admin/app");
  const { getDatabase } = require("firebase-admin/database");
  const cle = JSON.parse(fs.readFileSync(clePath, "utf8"));
  const databaseURL = trouverUrl(cle);
  initializeApp({ credential: cert(cle), databaseURL });
  console.log("Cle Firebase : " + path.basename(clePath));
  cloud = getDatabase().ref(cheminBase);
  stockage = "firebase";
  console.log("Base cloud Realtime Database : " + databaseURL + " (chemin " + cheminBase + ")");
} else {
  console.log("Pas de cle Firebase : base locale uniquement (firebase-cle.json ou *firebase-adminsdk*.json).");
}

const etat = {
  ldr: null,
  lampe: false,
  relais: false,
  servo: 0,
  dernierCode: null,
};

function maintenant() {
  return new Date().toISOString().slice(0, 19).replace("T", " ");
}

// Firebase peut rester bloque quand le reseau tombe : on borne chaque appel
// pour pouvoir basculer sur la base locale.
const DELAI_CLOUD = 4000;

function avecDelai(promesse, ms, nom) {
  let minuteur;
  const delai = new Promise((_, rejeter) => {
    minuteur = setTimeout(() => rejeter(new Error(nom + " : delai depasse")), ms);
    if (minuteur.unref) minuteur.unref();
  });
  return Promise.race([promesse, delai]).finally(() => clearTimeout(minuteur));
}

function sauverLocal(type, donnees) {
  db.prepare("INSERT INTO evenements (type, donnees) VALUES (?, ?)").run(
    type,
    JSON.stringify(donnees)
  );
}

async function sauver(type, donnees) {
  if (cloud) {
    try {
      await avecDelai(
        cloud.push({ type, donnees, date_evt: maintenant() }),
        DELAI_CLOUD,
        "ecriture Firebase"
      );
      return;
    } catch (err) {
      console.warn("Firebase injoignable, evenement garde en local : " + err.message);
    }
  }
  sauverLocal(type, donnees);
}

function historiqueLocal() {
  return db
    .prepare(
      "SELECT id, type, donnees, date_evt FROM evenements ORDER BY id DESC LIMIT 30"
    )
    .all()
    .map((row) => ({
      id: row.id,
      type: row.type,
      donnees: JSON.parse(row.donnees),
      date_evt: row.date_evt,
    }));
}

async function historique() {
  if (cloud) {
    try {
      const snap = await avecDelai(
        cloud.orderByKey().limitToLast(30).get(),
        DELAI_CLOUD,
        "lecture Firebase"
      );
      const lignes = [];
      snap.forEach((enfant) => {
        const row = enfant.val();
        lignes.push({ id: enfant.key, type: row.type, donnees: row.donnees, date_evt: row.date_evt });
      });
      stockage = "firebase";
      return lignes.reverse();
    } catch (err) {
      console.warn("Lecture Firebase impossible, historique local : " + err.message);
      stockage = "locale";
    }
  }
  return historiqueLocal();
}

async function main() {
  // Broker local Aedes seulement si MQTT_URL vise la machine :
  // sinon on se connecte directement au broker distant (HiveMQ).
  if (BROKER_LOCAL) {
    const { Aedes } = await import("aedes");
    const broker = await Aedes.createBroker();
    const brokerTcp = net.createServer(broker.handle);

    await new Promise((resolve, reject) => {
      brokerTcp.once("error", (err) => {
        if (err.code === "EADDRINUSE") {
          console.log("Broker MQTT deja actif sur le port " + MQTT_PORT);
          resolve();
          return;
        }
        reject(err);
      });
      brokerTcp.listen(MQTT_PORT, resolve);
    });
    console.log("Broker MQTT local pret sur mqtt://127.0.0.1:" + MQTT_PORT);
  } else {
    console.log("Broker MQTT distant : " + MQTT_URL);
  }

  const client = mqtt.connect(MQTT_URL, {
    clientId: "cerveau-" + Math.random().toString(16).slice(2, 8),
    reconnectPeriod: 3000,
  });

  client.on("error", (err) => console.warn("MQTT : " + err.message));
  client.on("reconnect", () => console.log("MQTT : reconnexion a " + MQTT_URL));
  client.on("offline", () => console.warn("MQTT : hors ligne"));

  // Verifie l'ordre avant de le publier : un angle hors 0-180 bloquerait
  // le servo, et un angle non numerique ne doit pas partir sur le topic.
  function ordonner(cmd) {
    if (cmd.action === "servo") {
      const angle = Number(cmd.angle);
      if (!Number.isFinite(angle)) return false;
      cmd = { action: "servo", angle: Math.max(0, Math.min(180, Math.round(angle))) };
      etat.servo = cmd.angle;
    }
    if (cmd.action === "lampe") etat.lampe = Boolean(cmd.valeur);
    if (cmd.action === "relais") etat.relais = Boolean(cmd.valeur);
    client.publish("iot/actionneurs/cmd", JSON.stringify(cmd));
    return true;
  }

  client.on("connect", () => {
    client.subscribe([
      "iot/ir/code",
      "iot/capteurs/ldr",
      "iot/actionneurs/etat",
    ]);
    console.log("Cerveau abonne aux topics des deux ESP32");
  });

  client.on("message", async (topic, msg) => {
    let data;
    try {
      data = JSON.parse(msg.toString());
    } catch {
      console.log("Message ignore, JSON invalide");
      return;
    }

    if (topic === "iot/capteurs/ldr") {
      etat.ldr = Number(data.ldr);
      if (etat.ldr > SEUIL_SOMBRE && !etat.lampe) {
        ordonner({ action: "lampe", valeur: true });
        await sauver("auto_lumiere", { ldr: etat.ldr });
      }
    }

    if (topic === "iot/ir/code") {
      const code = String(data.code || "").toUpperCase();
      etat.dernierCode = code;
      const cmd = TABLE_IR[code];
      if (cmd) ordonner(cmd);
      await sauver("commande_ir", {
        code,
        action: cmd ? cmd.action : "inconnue",
      });
      console.log("Code IR", code, cmd ? cmd.action : "inconnu");
    }

    if (topic === "iot/actionneurs/etat") {
      if ("lampe" in data) etat.lampe = Boolean(data.lampe);
      if ("relais" in data) etat.relais = Boolean(data.relais);
      if ("servo" in data) etat.servo = Number(data.servo);
      await sauver("etat", data);
    }
  });

  const app = express();
  app.use(express.json());
  app.use(express.static(path.join(__dirname, "public")));

  app.get("/etat", (req, res) =>
    res.json({
      ...etat,
      stockage,
      cheminBase: cloud ? cloudBase : "data/iot_ir.sqlite",
      mqtt: MQTT_URL,
    })
  );

  app.get("/historique", async (req, res) => {
    res.json(await historique());
  });

  app.post("/commande", async (req, res) => {
    const cmd = req.body || {};
    if (!cmd.action) return res.status(400).json({ ok: false });
    if (!ordonner(cmd)) return res.status(400).json({ ok: false, erreur: "angle invalide" });
    await sauver("commande_web", cmd);
    res.json({ ok: true });
  });

  app.post("/ir", (req, res) => {
    const code = String((req.body && req.body.code) || "").toUpperCase();
    if (!code) return res.status(400).json({ ok: false });
    client.publish("iot/ir/code", JSON.stringify({ code }));
    res.json({ ok: true });
  });

  app.listen(HTTP_PORT, () => {
    console.log("Page web : http://localhost:" + HTTP_PORT);
    console.log("Laisse cette fenetre ouverte.");
    console.log("Puis ouvre deux autres terminaux dans ce dossier :");
    console.log("  node sim-capteurs.js");
    console.log("  node sim-actionneurs.js");
  });
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
