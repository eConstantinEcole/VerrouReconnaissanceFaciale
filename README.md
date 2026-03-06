# VerrouReconnaissanceFaciale


DOCUMENTATION DU PROJET : CONTRÔLE D'ACCÈS PAR RECONNAISSANCE FACIALE
=

1. LISTE DES FICHIERS SOURCES CRÉÉS (Du plus complexe au moins complexe)
--------------------------------------------------------------------
Les fichiers suivants constituent la logique originale de l'application. 
(Les librairies externes et fichiers de configuration matérielle ont été exclus de cette liste).

- FaceDoorEntryESP32Cam.ino 
  Emplacement : /FaceDoorEntryESP32Cam/FaceDoorEntryESP32Cam.ino
  Description : Cœur du système (C++). Gère la caméra, l'algorithme d'intelligence artificielle, le serveur web embarqué, la communication WebSocket, la mémoire non volatile (Preferences) et la logique inversée du relais matériel.

- script.js
  Emplacement : /FaceDoorEntryESP32Cam/data/script.js
  Description : Logique front-end (JavaScript). Gère la communication WebSocket en temps réel avec l'ESP32, la mise à jour dynamique de l'interface, le journal d'audit (historique) et l'envoi des nouveaux paramètres système.

- index.html
  Emplacement : /FaceDoorEntryESP32Cam/data/index.html
  Description : Structure de l'interface web (HTML5). Contient le tableau de bord, la gestion des visages, l'historique et le menu des paramètres dynamiques.

- style.css
  Emplacement : /FaceDoorEntryESP32Cam/data/style.css
  Description : Charte graphique et mise en page (CSS3). Rend l'interface web adaptative (responsive) pour ordinateurs et mobiles.


2. INSTRUCTIONS DE DÉMARRAGE DE L'APPLICATION
--------------------------------------------------------------------
Pour que le système fonctionne correctement, des prérequis matériels et logiciels sont nécessaires.

PRÉREQUIS MATÉRIELS :
- Une carte ESP32-CAM (modèle Wrover).
- Un module relais 5V (logique "Active High").
- Un verrou électromagnétique 12V de type "Fail Safe".
- Une source d'alimentation 12V pour le verrou.

DÉMARRAGE RÉSEAU (TRÈS IMPORTANT) :
L'ESP32-CAM agit comme un serveur local. Pour que l'ordinateur puisse communiquer avec lui, ils doivent être sur le MÊME réseau.
-> Ne PAS utiliser le réseau Wi-Fi public/sécurisé de l'école.
-> Utiliser un partage de connexion mobile (Hotspot) ou un routeur local dédié.
-> Modifier les variables "ssid" et "password" au début du fichier .ino pour correspondre au réseau utilisé.

PROCÉDURE DE TÉLÉVERSEMENT ET DE DÉMARRAGE :
1. Ouvrir FaceDoorEntryESP32Cam.ino avec l'IDE Arduino.
2. Sélectionner la carte "ESP32 Wrover Module" (Flash: Huge APP, Partition: Minimal SPIFFS ou standard selon la configuration).
3. Connecter la carte en USB et téléverser le code principal (Bouton "Téléverser").
4. IMPORTANT : Fermer le Moniteur Série, aller dans le menu "Outils" et cliquer sur "ESP32 Sketch Data Upload" pour flasher les fichiers de l'interface web (dossier /data) dans la mémoire SPIFFS de la carte.
5. Une fois terminé, ouvrir le Moniteur Série (115200 baud) et appuyer sur le bouton "RESET" de la carte physique.
6. Le Moniteur Série affichera : "IP Interface : http://[ADRESSE_IP]".
7. Copier cette adresse IP dans un navigateur web sur un appareil connecté au même réseau. Le système est maintenant démarré et l'interface est accessible.
