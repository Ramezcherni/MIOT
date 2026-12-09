// Scénarios de démo du projet 11, sans cartes.
// Usage : node tests/demo.js
// Le cerveau doit déjà tourner (node cerveau.js).

const mqtt = require("mqtt");

const BASE = "http://127.0.0.1:3000";
const resultats = [];

function note(nom, ok, detail) {
  resultats.push({ nom, ok });
  console.log((ok ? "OK    " : "ECHEC ") + nom + (detail ? "  " + detail : ""));
}

function attendre(ms) {
  return new Promise((resolve) => setTimeout(resolve, ms));
}

async function etat() {
  return (await fetch(BASE + "/etat")).json();
}

async function jusquA(test, nom) {
  let dernier;
  for (let i = 0; i < 25; i++) {
    dernier = await etat();
    if (test(dernier)) {
      note(nom, true);
      return dernier;
    }
    await attendre(120);
  }
  note(nom, false, JSON.stringify(dernier));
  return dernier;
}

async function touche(code) {
  const reponse = await fetch(BASE + "/ir", {
    method: "POST",
    headers: { "Content-Type": "application/json" },
    body: JSON.stringify({ code }),
  });
  if (!reponse.ok) throw new Error("POST /ir " + reponse.status);
}

async function luminosite(ldr) {
  const client = mqtt.connect("mqtt://127.0.0.1:1883", { clientId: "demo-ldr" });
  await new Promise((resolve, reject) => {
    client.once("connect", resolve);
    client.once("error", reject);
  });
  client.publish("iot/capteurs/ldr", JSON.stringify({ ldr }));
  await attendre(200);
  client.end(true);
}

async function main() {
  await etat();
  console.log("Scénarios projet 11\n");

  await touche("FF30CF");
  await jusquA((e) => e.dernierCode === "FF30CF" && e.lampe === true, "Touche 1 — lampe ON");

  await touche("FF18E7");
  await jusquA((e) => e.dernierCode === "FF18E7" && e.lampe === false, "Touche 2 — lampe OFF");

  await luminosite(3000);
  await jusquA((e) => e.ldr === 3000 && e.lampe === true, "Pièce sombre — lampe allumée seule");

  await luminosite(400);
  await jusquA((e) => e.ldr === 400 && e.lampe === true, "Lumière du jour — la lampe reste allumée");

  await touche("FF7A85");
  await jusquA((e) => e.dernierCode === "FF7A85" && e.relais === true, "Touche 3 — relais ON");

  await touche("FF10EF");
  await jusquA((e) => e.dernierCode === "FF10EF" && e.relais === false, "Touche 4 — relais OFF");

  await touche("FF38C7");
  await jusquA((e) => e.dernierCode === "FF38C7" && e.servo === 90, "Touche 5 — volet 90°");

  await touche("FF5AA5");
  await jusquA((e) => e.dernierCode === "FF5AA5" && e.servo === 0, "Touche 6 — volet 0°");

  const avantBuzzer = await etat();
  await touche("FF42BD");
  await attendre(300);
  const apresBuzzer = await etat();
  const hist = await (await fetch(BASE + "/historique")).json();
  const bip = hist.some((l) => l.type === "commande_ir" && l.donnees.action === "buzzer");
  const buzzerNaPasBougeLeReste =
    apresBuzzer.lampe === avantBuzzer.lampe &&
    apresBuzzer.relais === avantBuzzer.relais &&
    apresBuzzer.servo === avantBuzzer.servo &&
    apresBuzzer.dernierCode === "FF42BD";
  note("Touche 7 — buzzer, sans changer lampe ni volet", bip && buzzerNaPasBougeLeReste);

  const avantInconnu = await etat();
  await touche("AABBCC");
  await jusquA(
    (e) =>
      e.dernierCode === "AABBCC" &&
      e.lampe === avantInconnu.lampe &&
      e.relais === avantInconnu.relais &&
      e.servo === avantInconnu.servo,
    "Code inconnu — enregistré, aucun appareil ne bouge"
  );

  const pageRemote = await fetch(BASE + "/");
  const pageHist = await fetch(BASE + "/historique.html");
  note("Page télécommande disponible", pageRemote.ok);
  note("Page historique disponible", pageHist.ok);

  const final = await (await fetch(BASE + "/historique")).json();
  const aLeSombre = final.some((l) => l.type === "auto_lumiere" && l.donnees.ldr === 3000);
  const aLInconnu = final.some((l) => l.type === "commande_ir" && l.donnees.action === "inconnue");
  note("Historique contient la lumière automatique", aLeSombre);
  note("Historique contient le code inconnu", aLInconnu);

  const echecs = resultats.filter((r) => !r.ok).length;
  console.log("\n" + (resultats.length - echecs) + "/" + resultats.length + " scénarios réussis");
  process.exit(echecs ? 1 : 0);
}

main().catch((err) => {
  console.error("Le cerveau ne répond pas. Lance d'abord : node cerveau.js");
  console.error(err.message);
  process.exit(1);
});
