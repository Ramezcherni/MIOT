// Remplace l'ESP32 n°1 tant que la carte n'est pas branchee.
// Il publie la luminosite et les codes de la telecommande.

const readline = require("readline");
const mqtt = require("mqtt");

const client = mqtt.connect("mqtt://127.0.0.1:1883", {
  clientId: "sim-capteurs",
});

let ldr = 400;

client.on("connect", () => {
  console.log("Simulateur capteurs connecte (a la place de l'ESP32 n°1).");
  console.log("Commandes :");
  console.log("  jour");
  console.log("  sombre");
  console.log("  lum 1800");
  console.log("  ir FF30CF");
  setInterval(() => {
    client.publish("iot/capteurs/ldr", JSON.stringify({ ldr }));
  }, 2000);
});

const rl = readline.createInterface({
  input: process.stdin,
  output: process.stdout,
});

rl.on("line", (line) => {
  const [cmd, arg] = line.trim().split(/\s+/);
  if (cmd === "jour") ldr = 400;
  else if (cmd === "sombre") ldr = 3000;
  else if (cmd === "lum") ldr = Number(arg);
  else if (cmd === "ir" && arg) {
    const code = arg.toUpperCase();
    client.publish("iot/ir/code", JSON.stringify({ code }));
    console.log("Code envoye :", code);
  } else {
    console.log("Commande inconnue.");
    return;
  }
  console.log("Luminosite en cours :", ldr);
});
