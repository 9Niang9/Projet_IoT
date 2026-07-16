"""
CuveGuard - Agent Python
Master 1 IA - Projet IoT

Rôle de l'agent :
  - Lire waterLevelPct, manualMode et pumpOn depuis ThingsBoard (device ESP32)
  - Appliquer les seuils métier (30 % / 90 %) en mode automatique
  - Envoyer la RPC setPump à l'ESP32 quand nécessaire (API REST ThingsBoard)
  - Publier sa propre télémétrie agent en MQTT (agentDecision, observedLevelPct,
    pumpCommandSent, autoMode)
  - Tourner en boucle sans intervention

Important : en mode manuel (manualMode = true côté ESP32), l'agent NE force
JAMAIS la pompe. Il se contente d'observer et de publier decision = HOLD.
"""

import time
import json
import logging
import requests
import paho.mqtt.client as mqtt

import config  # voir config.example.py pour le modèle

logging.basicConfig(
    level=logging.INFO,
    format="%(asctime)s [%(levelname)s] %(message)s",
)
log = logging.getLogger("cuveguard-agent")


class ThingsBoardRestClient:
    """Petit client REST ThingsBoard : login, lecture télémétrie, envoi RPC."""

    def __init__(self, host, username, password):
        self.base_url = f"https://{host}"
        self.username = username
        self.password = password
        self.jwt_token = None

    def login(self):
        url = f"{self.base_url}/api/auth/login"
        resp = requests.post(
            url,
            json={"username": self.username, "password": self.password},
            timeout=10,
        )
        resp.raise_for_status()
        self.jwt_token = resp.json()["token"]
        log.info("Authentification ThingsBoard réussie")

    def _headers(self):
        return {
            "Content-Type": "application/json",
            "X-Authorization": f"Bearer {self.jwt_token}",
        }

    def _ensure_auth(self):
        if self.jwt_token is None:
            self.login()

    def get_latest_telemetry(self, device_id, keys):
        """Retourne un dict {cle: valeur} avec les dernières valeurs de télémétrie."""
        self._ensure_auth()
        url = (
            f"{self.base_url}/api/plugins/telemetry/DEVICE/{device_id}"
            f"/values/timeseries?keys={','.join(keys)}"
        )
        resp = requests.get(url, headers=self._headers(), timeout=10)

        if resp.status_code == 401:
            # token expiré : on se reconnecte une fois
            self.login()
            resp = requests.get(url, headers=self._headers(), timeout=10)

        resp.raise_for_status()
        data = resp.json()

        result = {}
        for key, entries in data.items():
            if entries:
                result[key] = entries[0]["value"]
        return result

    def send_rpc_oneway(self, device_id, method, params):
        """Envoie une RPC one-way (fire and forget) au device ESP32."""
        self._ensure_auth()
        url = f"{self.base_url}/api/plugins/rpc/oneway/{device_id}"
        body = {"method": method, "params": params}
        resp = requests.post(url, headers=self._headers(), json=body, timeout=10)

        if resp.status_code == 401:
            self.login()
            resp = requests.post(url, headers=self._headers(), json=body, timeout=10)

        resp.raise_for_status()
        log.info("RPC envoyée : %s(%s)", method, params)


def to_bool(value, default=False):
    """Convertit une valeur de télémétrie ThingsBoard (souvent une string) en bool."""
    if isinstance(value, bool):
        return value
    if isinstance(value, str):
        return value.strip().lower() in ("true", "1")
    return default


def to_float(value, default=0.0):
    try:
        return float(value)
    except (TypeError, ValueError):
        return default


class AgentMqttPublisher:
    """Publie la télémétrie de l'agent lui-même sur ThingsBoard (device agent)."""

    def __init__(self, host, token):
        self.client = mqtt.Client()
        self.client.username_pw_set(token)
        self.host = host
        self.connected = False

    def connect(self):
        self.client.connect(self.host, 1883, keepalive=60)
        self.client.loop_start()
        self.connected = True
        log.info("Connecté au broker MQTT ThingsBoard (agent)")

    def publish_telemetry(self, decision, observed_level_pct,
                           command_sent, auto_mode):
        payload = {
            "agentDecision": decision,
            "observedLevelPct": observed_level_pct,
            "pumpCommandSent": command_sent,
            "autoMode": auto_mode,
        }
        self.client.publish("v1/devices/me/telemetry", json.dumps(payload))
        log.info("[Agent] Telemetrie publiee: %s", payload)


def decider_action(water_level_pct, pump_on):
    """
    Applique les seuils métier et renvoie (decision, nouvelle_valeur_pompe_ou_None).
    decision in {"START", "STOP", "HOLD"}.
    """
    if water_level_pct < config.SEUIL_BAS_PCT and not pump_on:
        return "START", True
    if water_level_pct > config.SEUIL_HAUT_PCT and pump_on:
        return "STOP", False
    return "HOLD", None


def boucle_principale():
    tb_rest = ThingsBoardRestClient(
        config.TB_HOST, config.TB_USERNAME, config.TB_PASSWORD
    )
    tb_rest.login()

    agent_mqtt = AgentMqttPublisher(config.TB_HOST, config.AGENT_DEVICE_TOKEN)
    agent_mqtt.connect()

    log.info("Agent CuveGuard démarré. Boucle toutes les %ss.",
              config.INTERVALLE_BOUCLE_S)

    while True:
        try:
            telemetry = tb_rest.get_latest_telemetry(
                config.ESP32_DEVICE_ID,
                keys=["waterLevelPct", "manualMode", "pumpOn"],
            )

            water_level_pct = to_float(telemetry.get("waterLevelPct"), 0.0)
            manual_mode = to_bool(telemetry.get("manualMode"), False)
            pump_on = to_bool(telemetry.get("pumpOn"), False)

            auto_mode = not manual_mode
            command_sent = False

            if manual_mode:
                # En mode manuel : on n'intervient jamais sur la pompe.
                decision = "HOLD"
            else:
                decision, nouvelle_valeur = decider_action(water_level_pct, pump_on)
                if decision != "HOLD":
                    tb_rest.send_rpc_oneway(
                        config.ESP32_DEVICE_ID,
                        "setPump",
                        {"value": nouvelle_valeur},
                    )
                    command_sent = True

            agent_mqtt.publish_telemetry(
                decision=decision,
                observed_level_pct=water_level_pct,
                command_sent=command_sent,
                auto_mode=auto_mode,
            )

        except requests.RequestException as e:
            log.error("Erreur réseau/API ThingsBoard : %s", e)
        except Exception as e:
            log.exception("Erreur inattendue dans la boucle : %s", e)

        time.sleep(config.INTERVALLE_BOUCLE_S)


if __name__ == "__main__":
    boucle_principale()
