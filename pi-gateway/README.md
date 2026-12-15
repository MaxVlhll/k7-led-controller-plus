# Passerelle Raspberry Pi pour K7 Controller Plus

Un Raspberry Pi branché en Ethernet sur votre réseau, avec un dongle WiFi par rampe, rend les contrôleurs ESP32 accessibles depuis la maison sans changer de WiFi. Les ESP32 continuent de piloter les rampes : si le Pi s'arrête, l'éclairage n'est pas affecté.

Ce que fait la passerelle :

- **Accès depuis la maison** : `http://<ip-du-pi>:8081` pour la première rampe, `:8082` pour la seconde.
- **Heure toujours juste** : le Pi renvoie l'heure aux contrôleurs toutes les heures, changement d'heure compris.
- **Mises à jour** : le Pi vérifie la page de flash toutes les 6 heures et installe les nouvelles versions lui-même si vous l'activez, ou les signale seulement.
- **Page d'état** sur `http://<ip-du-pi>:8080`, et `/status` en JSON pour Home Assistant (exemple dans `homeassistant.yaml`).

## Matériel

- Un Raspberry Pi relié à votre réseau en Ethernet (voir le tableau ci-dessous pour chaque modèle).
- Un accès WiFi par rampe : le WiFi intégré du Pi s'il en a un, plus des dongles USB reconnus par Linux sans pilote à compiler.
- Le Pi doit capter le WiFi des deux rampes : placez-le près du bac.

## Selon votre Raspberry Pi

L'installateur reconnaît le modèle, affiche ce qu'il lui faut et applique seul les réglages nécessaires.

| Modèle | Système à installer | WiFi pour 2 rampes | Alimentation | Réglages en plus |
|---|---|---|---|---|
| Pi 1 B+, Pi 2 | Pi OS Lite 32 bits | 2 dongles | 2 A minimum | `max_usb_current=1` ajouté par l'installateur, redémarrage nécessaire |
| Pi 3 B, Pi 3 B+ | Pi OS Lite 64 ou 32 bits | WiFi intégré + 1 dongle | 2,5 A | aucun |
| Pi 4, Pi 400 | Pi OS Lite 64 bits | WiFi intégré + 1 dongle | 3 A USB-C | aucun |
| Pi 5 | Pi OS Lite 64 bits | WiFi intégré + 1 dongle | 5 A USB-C (27 W) | avec une alimentation 3 A, ajoutez `usb_max_current_enable=1` dans `config.txt` |
| Pi Zero 2 W | Pi OS Lite 64 bits | WiFi intégré + 1 dongle | 2,5 A | adaptateur Ethernet USB et hub USB (un seul port OTG) |
| Pi Zero W | Pi OS Lite 32 bits | WiFi intégré + 1 dongle | 2,5 A | adaptateur Ethernet USB et hub USB |

**Pi avec WiFi intégré** : le WiFi intégré sert une rampe et le dongle l'autre. Dans `gateway.conf`, mettez l'adresse MAC du WiFi intégré (interface `wlan0`, pilote `brcmfmac`) pour une rampe, celle du dongle pour l'autre. Le Pi doit être connecté à votre réseau en Ethernet, pas par son WiFi intégré. L'installateur désactive l'économie d'énergie du WiFi, qui coupe les connexions sur les puces des Raspberry Pi.

**Pi 1 B+ et Pi 2** : après la première installation, redémarrez le Pi (`sudo reboot`) avant de brancher les deux dongles, pour que le réglage USB soit pris en compte. Si un dongle disparaît malgré tout, branchez-les sur un hub USB alimenté.

**Pi Zero** : sans port Ethernet, branchez un adaptateur Ethernet USB sur le port OTG (celui marqué USB, pas PWR) avec un adaptateur micro USB vers USB-A. Le dongle se branche alors sur un petit hub USB, entre l'adaptateur Ethernet et le Pi.

**Pi 3, 4, 5** : prévoir la portée du WiFi intégré, souvent un peu plus faible que celle d'un dongle à antenne. Si une rampe décroche, attribuez-lui le dongle plutôt que le WiFi intégré.

Pour voir ce qui s'applique à votre Pi sans rien installer : `sudo bash lib/pi-model.sh notes`.

## Pourquoi des espaces réseau séparés

Les deux rampes utilisent les mêmes adresses (rampe en `192.168.4.1`, contrôleur en `192.168.4.200`). Chaque dongle est donc placé dans son propre espace réseau Linux (`k7-gauche`, `k7-droite`), relié au Pi par un lien interne (`10.77.1.x`, `10.77.2.x`). Les ports 8081 et 8082 relaient vers le bon contrôleur. Chaque dongle est reconnu par son adresse MAC : gauche et droite ne s'inversent jamais au redémarrage.

## Installation

1. Installez **Raspberry Pi OS Lite** avec Raspberry Pi Imager, SSH activé, Pi branché en Ethernet.
2. Branchez les dongles, copiez ce dossier `pi-gateway` sur le Pi, puis :
   ```bash
   cd pi-gateway
   sudo ./install.sh
   ```
   La première fois, le script crée `/etc/k7-gateway/gateway.conf` et affiche les dongles trouvés avec leur adresse MAC.
3. Éditez la configuration :
   ```bash
   sudo nano /etc/k7-gateway/gateway.conf
   ```
   Pour chaque rampe : l'adresse MAC du dongle, le nom du WiFi de la rampe (`K7_Pro…`) et son mot de passe s'il y en a un.
4. Relancez `sudo ./install.sh`. Il affiche les adresses à ouvrir.

Pour savoir quel dongle est lequel : débranchez-en un, lancez `sudo k7-gateway wifi`, puis rebranchez-le.

## Utilisation

| Commande | Effet |
|---|---|
| `sudo k7-gateway status` | État des contrôleurs et version disponible |
| `sudo k7-gateway update gauche` | Installe la dernière version sur une rampe |
| `sudo k7-gateway wifi` | Liste les dongles WiFi et leur adresse MAC |
| `sudo k7-gateway check` | Vérifie que le dongle de chaque rampe est branché |
| `journalctl -u 'k7-*' -f` | Journaux en direct |
| `sudo systemctl restart k7-lamp@gauche` | Reconnecte le WiFi d'une rampe |

Après une modification de `gateway.conf`, relancez `sudo ./install.sh`.

## Mises à jour automatiques

Avec `auto_update = true`, le Pi installe une nouvelle version dès qu'elle paraît sur la page de flash. Le fichier est vérifié avant l'envoi, et le contrôleur garde son ancien firmware si l'envoi échoue. Les contrôleurs doivent avoir été flashés une fois en USB avec une version qui gère les mises à jour par WiFi.

Avec `auto_update = false` (par défaut), la page d'état et `/status` indiquent qu'une mise à jour existe. Elle s'installe avec `sudo k7-gateway update <rampe>`, ou un `POST /update/<rampe>` sur le port 8080 (bouton Home Assistant).

## Dépannage

- **Rampe injoignable** : `journalctl -u k7-lamp@gauche` indique si le dongle est introuvable (MAC à vérifier) ou si le WiFi de la rampe ne répond pas (portée, nom, mot de passe).
- **Dongle introuvable après un redémarrage** : vérifiez l'alimentation USB, c'est la cause la plus fréquente sur un Pi 1.
- **Page d'un contrôleur vide** : vérifiez que l'ESP32 est configuré sur cette rampe et répond en `192.168.4.200` depuis le WiFi de la rampe.
