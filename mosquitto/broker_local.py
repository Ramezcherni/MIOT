#!/usr/bin/env python3
"""Broker MQTT local minimal pour SmartSense, si Mosquitto n'est pas installe.

Ecoute sur 0.0.0.0:1883, accepte les connexions anonymes, relaie les messages
et conserve les messages retained (etat du Subscriber).
"""

import socket
import struct
import threading

HOST = "0.0.0.0"
PORT = 1883

clients = []
retained = {}
verrou = threading.Lock()


def lire_exact(conn, n):
    data = b""
    while len(data) < n:
        morceau = conn.recv(n - len(data))
        if not morceau:
            return None
        data += morceau
    return data


def lire_paquet(conn):
    entete = lire_exact(conn, 1)
    if not entete:
        return None
    multiplicateur = 1
    longueur = 0
    while True:
        octet = lire_exact(conn, 1)
        if not octet:
            return None
        valeur = octet[0]
        longueur += (valeur & 127) * multiplicateur
        if (valeur & 128) == 0:
            break
        multiplicateur *= 128
        if multiplicateur > 128 ** 3:
            return None
    corps = lire_exact(conn, longueur) if longueur else b""
    if corps is None:
        return None
    return entete[0], corps


def encoder_longueur(n):
    out = bytearray()
    while True:
        octet = n % 128
        n //= 128
        if n:
            octet |= 128
        out.append(octet)
        if not n:
            return bytes(out)


def lire_chaine(buf, i):
    taille = struct.unpack("!H", buf[i:i + 2])[0]
    i += 2
    texte = buf[i:i + taille].decode("utf-8", "replace")
    return texte, i + taille


def correspond(filtre, topic):
    f = filtre.split("/")
    t = topic.split("/")
    for i, part in enumerate(f):
        if part == "#":
            return True
        if i >= len(t):
            return False
        if part != "+" and part != t[i]:
            return False
    return len(f) == len(t)


def paquet_publish(topic, payload, retain=False):
    topic_b = topic.encode("utf-8")
    corps = struct.pack("!H", len(topic_b)) + topic_b + payload
    flags = 0x31 if retain else 0x30
    return bytes([flags]) + encoder_longueur(len(corps)) + corps


def envoyer(client, data):
    try:
        client["conn"].sendall(data)
        return True
    except OSError:
        return False


def diffuser(topic, payload, retain, origine):
    if retain:
        with verrou:
            if payload:
                retained[topic] = payload
            else:
                retained.pop(topic, None)
    with verrou:
        destinataires = list(clients)
    message = paquet_publish(topic, payload, retain=False)
    for client in destinataires:
        if client is origine:
            continue
        if any(correspond(filtre, topic) for filtre in client["abonnements"]):
            envoyer(client, message)


def traiter(conn, adresse):
    client = {"conn": conn, "abonnements": set(), "will": None}
    with verrou:
        clients.append(client)
    print(f"[broker] client {adresse}")
    try:
        while True:
            paquet = lire_paquet(conn)
            if not paquet:
                break
            typ, corps = paquet
            commande = typ >> 4
            if commande == 1:
                proto, i = lire_chaine(corps, 0)
                niveau = corps[i]
                flags = corps[i + 1]
                i += 3
                client_id, i = lire_chaine(corps, i)
                if flags & 0x04:
                    will_topic, i = lire_chaine(corps, i)
                    will_len = struct.unpack("!H", corps[i:i + 2])[0]
                    i += 2
                    will_msg = corps[i:i + will_len]
                    i += will_len
                    client["will"] = (will_topic, will_msg, bool(flags & 0x20))
                conn.sendall(b"\x20\x02\x00\x00")
                print(f"[broker] connecte {client_id} ({proto} v{niveau})")
            elif commande == 3:
                qos = (typ >> 1) & 0x03
                topic, i = lire_chaine(corps, 0)
                if qos:
                    packet_id = corps[i:i + 2]
                    i += 2
                    conn.sendall(b"\x40\x02" + packet_id)
                payload = corps[i:]
                diffuser(topic, payload, bool(typ & 0x01), client)
            elif commande == 8:
                packet_id = corps[0:2]
                i = 2
                codes = bytearray()
                nouveaux = []
                while i < len(corps):
                    filtre, i = lire_chaine(corps, i)
                    i += 1
                    client["abonnements"].add(filtre)
                    nouveaux.append(filtre)
                    codes.append(0)
                reponse = packet_id + bytes(codes)
                conn.sendall(b"\x90" + encoder_longueur(len(reponse)) + reponse)
                with verrou:
                    copies = list(retained.items())
                for topic, payload in copies:
                    if any(correspond(filtre, topic) for filtre in nouveaux):
                        envoyer(client, paquet_publish(topic, payload, retain=True))
            elif commande == 12:
                conn.sendall(b"\xd0\x00")
            elif commande == 14:
                client["will"] = None
                break
            elif commande == 6:
                conn.sendall(b"\x70\x02" + corps[0:2])
    except OSError:
        pass
    finally:
        will = client["will"]
        with verrou:
            if client in clients:
                clients.remove(client)
        try:
            conn.close()
        except OSError:
            pass
        if will:
            diffuser(will[0], will[1], will[2], None)
        print(f"[broker] deconnecte {adresse}")


def main():
    serveur = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    serveur.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    serveur.bind((HOST, PORT))
    serveur.listen(16)
    print(f"Broker MQTT SmartSense sur {HOST}:{PORT}")
    while True:
        conn, adresse = serveur.accept()
        threading.Thread(target=traiter, args=(conn, adresse), daemon=True).start()


if __name__ == "__main__":
    main()
