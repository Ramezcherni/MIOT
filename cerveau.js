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
  FF0CF3: { action: "lampe", valeur: true },
  FF18E7: { action: "lampe", valeur: false },
  FF16E9: { action: "lampe", valeur: false },
  FF7A85: { action: "relais", valeur: true },
  FF10EF: { action: "relais", valeur: false },
  FF38C7: { action: "servo", angle: 90 },
  FF5AA5: { action: "servo", angle: 0 },
  FF42BD: { action: "buzzer" },
};

const clePath = path.join(__dirname, "firebase-cle.json");
let cloud = null;
let db = null;

if (fs.existsSync(clePath)) {
  const { initializeApp, cert } = require("firebase-admin/app");
  const { getDatabase } = require("firebase-admin/database");
  const cle = JSON.parse(fs.readFileSync(clePath, "utf8"));
  const urlPath = path.join(__dirname, "firebase-url.txt");
  const databaseURL = fs.existsSync(urlPath)
    ? fs.readFileSync(urlPath, "utf8").trim()
    : "https://miot-eb044-default-rtdb.europe-west1.firebasedatabase.app";
  initializeApp({ credential: cert(cle), databaseURL });
  cloud = getDatabase().ref("projet11/evenements");
  console.log("Base cloud Realtime Database : " + databaseURL);
} else {
  const dataDir = path.join(__dirname, "data");
  fs.mkdirSync(dataDir, { recursive: true });
  db = new DatabaseSync(path.join(dataDir, "iot_ir.sqlite"));
  db.exec(`
    CREATE TABLE IF NOT EXISTS evenements (
      id INTEGER PRIMARY KEY AUTOINCREMENT,
      type TEXT NOT NULL,
      donnees TEXT NOT NULL,
      date_evt TEXT DEFAULT CURRENT_TIMESTAMP
    )
  `);
  console.log("Base locale. Ajoute firebase-cle.json pour passer sur Firebase.");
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

async function sauver(type, donnees) {
  if (cloud) {
    await cloud.push({ type, donnees, date_evt: maintenant() });
    return;
  }
  db.prepare("INSERT INTO evenements (type, donnees) VALUES (?, ?)").run(
    type,
    JSON.stringify(donnees)
  );
}

async function historique() {
  if (cloud) {
    const snap = await cloud.orderByKey().limitToLast(30).get();
    const lignes = [];
    snap.forEach((enfant) => {
      const row = enfant.val();
      lignes.push({ id: enfant.key, type: row.type, donnees: row.donnees, date_evt: row.date_evt });
    });
    return lignes.reverse();
  }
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

async function main() {
  const { Aedes } = await import("aedes");
  const broker = await Aedes.createBroker();
  const brokerTcp = net.createServer(broker.handle);

  await new Promise((resolve, reject) => {
    brokerTcp.once("error", reject);
    brokerTcp.listen(MQTT_PORT, resolve);
  });
  console.log("Broker MQTT pret sur mqtt://127.0.0.1:" + MQTT_PORT);

  const mqttUrl = process.env.MQTT_URL || "mqtt://broker.hivemq.com";
  const client = mqtt.connect(mqttUrl, {
    clientId: "cerveau-" + Math.random().toString(16).slice(2, 8),
  });

  function ordonner(cmd) {
    if (cmd.action === "lampe") etat.lampe = Boolean(cmd.valeur);
    if (cmd.action === "relais") etat.relais = Boolean(cmd.valeur);
    if (cmd.action === "servo") etat.servo = Number(cmd.angle);
    client.publish("iot/actionneurs/cmd", JSON.stringify(cmd));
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

  app.get("/etat", (req, res) => res.json(etat));

  app.get("/historique", async (req, res) => {
    res.json(await historique());
  });

  app.post("/commande", async (req, res) => {
    const cmd = req.body || {};
    if (!cmd.action) return res.status(400).json({ ok: false });
    ordonner(cmd);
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
