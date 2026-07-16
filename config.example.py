# config.example.py
# Copiez ce fichier en "config.py" et remplissez vos vraies valeurs.
# NE JAMAIS committer/rendre config.py avec de vrais tokens/mots de passe !

# --- ThingsBoard ---
TB_HOST = "eu.thingsboard.cloud"

# Compte utilisateur ThingsBoard (tenant ou customer) utilisé par l'agent
# pour lire la télémétrie de l'ESP32 et envoyer les RPC via l'API REST.
TB_USERNAME = "votre.email@exemple.com"
TB_PASSWORD = "********"

# ID du device ESP32 sur ThingsBoard (visible dans Devices > ESP32 > Details)
ESP32_DEVICE_ID = "xxxxxxxx-xxxx-xxxx-xxxx-xxxxxxxxxxxx"

# Token d'accès du device "agent Python" (créé sur ThingsBoard),
# utilisé pour publier sa propre télémétrie en MQTT.
AGENT_DEVICE_TOKEN = "AGENT_ACCESS_TOKEN_MASQUE"

# --- Paramètres de décision ---
SEUIL_BAS_PCT   = 30.0   # en dessous : démarrer la pompe
SEUIL_HAUT_PCT  = 90.0   # au-dessus : arrêter la pompe
INTERVALLE_BOUCLE_S = 5  # fréquence de la boucle de décision (secondes)
