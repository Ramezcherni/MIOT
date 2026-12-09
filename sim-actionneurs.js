// Remplace l'ESP32 n°2 tant que la carte n'est pas branchee.
// Il recoit les ordres et affiche l'etat que les vrais composants montreraient.

const mqtt = require("mqtt");

const client = mqtt.connect("mqtt://127.0.0.1:1883", {
  clientId: "sim-actionneurs",
});

const etat = { lampe: false, relais: false, servo: 0 };

client.on("connect", () => {
  client.subscribe("iot/actionneurs/cmd");
  console.log("Simulateur actionneurs connecte (a la place de l'ESP32 n°2).");
  console.log("En attente : lampe, relais, servo, buzzer.");
});

client.on("message", (topic, msg) => {
  const cmd = JSON.parse(msg.toString());

  if (cmd.action === "lampe") etat.lampe = Boolean(cmd.valeur);
  else if (cmd.action === "relais") etat.relais = Boolean(cmd.valeur);
  else if (cmd.action === "servo") etat.servo = Number(cmd.angle);
  else if (cmd.action === "buzzer") console.log("BIP  (buzzer 200 ms)");
  else {
    console.log("Ordre ignore :", cmd);
    return;
  }

  console.log(
    "Lampe", etat.lampe ? "ON" : "OFF",
    "| Relais", etat.relais ? "ON" : "OFF",
    "| Volet", etat.servo + " deg"
  );
  client.publish("iot/actionneurs/etat", JSON.stringify(etat));
});
