/*
 * CuveGuard - Firmware ESP32 (Wokwi)
 * Master 1 IA - Projet IoT
 *
 * Rôle du firmware :
 *  - Lire le niveau d'eau (HC-SR04) et la température/humidité (DHT22)
 *  - Publier la télémétrie vers ThingsBoard (MQTT)
 *  - Exécuter les RPC reçues depuis ThingsBoard : setPump, setManualMode
 *  - Gérer une alerte locale (buzzer + LED rouge) si niveau < 15 %
 *  - Éviter les changements d'état trop rapprochés de la pompe (anti-rafale)
 *
 * NB : la décision automatique (seuils 30% / 90%) est prise par l'agent
 * Python (voir section 4 de l'énoncé). Le firmware exécute les ordres
 * qu'il reçoit et publie son état ; il ne décide pas tout seul.
 */

#include <WiFi.h>
#include <PubSubClient.h>
#include <DHT.h>
#include <ArduinoJson.h>

// ----------------------------------------------------------------------
// CONFIGURATION - à adapter
// ----------------------------------------------------------------------

// Wi-Fi (réseau simulé Wokwi)
const char* WIFI_SSID     = "Wokwi-GUEST";
const char* WIFI_PASSWORD = "";

// ThingsBoard
const char* TB_SERVER   = "eu.thingsboard.cloud";
const int   TB_PORT     = 1883;
// Jeton d'accès du device ESP32 (Access Token ThingsBoard)
// NE PAS mettre le vrai token dans le rendu -> utilisez un fichier de config
// exemple avec un token masqué, cf. config.example.h / README.
const char* TB_TOKEN     = "AMDfse1VDjkt90gapsbQ";

// Broches (câblage Wokwi)
const int PIN_TRIG    = 5;   // HC-SR04 Trig
const int PIN_ECHO    = 18;  // HC-SR04 Echo
const int PIN_DHT     = 15;  // DHT22 data
const int PIN_RELAY   = 4;   // Relais -> pompe (simulée)
const int PIN_LED_PUMP= 2;   // LED verte : pompe en marche
const int PIN_LED_RED = 16;  // LED rouge : alerte niveau bas
const int PIN_BUZZER  = 17;  // Buzzer : alerte critique

#define DHTTYPE DHT22

// Calibration du réservoir : distance (cm) mesurée par le HC-SR04
// quand la cuve est VIDE et quand elle est PLEINE.
// A ajuster selon le montage Wokwi (hauteur du capteur au-dessus de l'eau).
const float DIST_CUVE_VIDE_CM  = 20.0;  // capteur -> fond (cuve vide)
const float DIST_CUVE_PLEINE_CM = 2.0;  // capteur -> surface (cuve pleine)

// Intervalles
const unsigned long TELEMETRY_INTERVAL_MS = 2000;   // lecture + publication capteurs
const unsigned long MIN_PUMP_TOGGLE_INTERVAL_MS = 3000; // anti-rafale pompe

// ----------------------------------------------------------------------
// ÉTAT GLOBAL
// ----------------------------------------------------------------------

WiFiClient   espClient;
PubSubClient mqttClient(espClient);
DHT          dht(PIN_DHT, DHTTYPE);

bool pumpOn            = false;
bool manualMode         = false;
int  alertLevel         = 0;      // 0 normal, 1 attention, 2 critique
unsigned long lastTelemetryMillis = 0;
unsigned long lastPumpToggleMillis = 0;

// ----------------------------------------------------------------------
// CAPTEURS
// ----------------------------------------------------------------------

// Mesure la distance HC-SR04 en cm (moyenne de quelques échantillons)
float mesurerDistanceCm() {
  const int NB_MESURES = 3;
  float somme = 0;
  int   valides = 0;

  for (int i = 0; i < NB_MESURES; i++) {
    digitalWrite(PIN_TRIG, LOW);
    delayMicroseconds(2);
    digitalWrite(PIN_TRIG, HIGH);
    delayMicroseconds(10);
    digitalWrite(PIN_TRIG, LOW);

    long duree = pulseIn(PIN_ECHO, HIGH, 30000UL); // timeout 30ms
    if (duree > 0) {
      float distance = duree * 0.0343 / 2.0; // vitesse du son
      somme += distance;
      valides++;
    }
    delay(20);
  }

  if (valides == 0) return -1.0; // échec de mesure
  return somme / valides;
}

// Convertit une distance en pourcentage de remplissage (0-100)
float distanceVersPourcentage(float distanceCm) {
  float pct = (DIST_CUVE_VIDE_CM - distanceCm) /
              (DIST_CUVE_VIDE_CM - DIST_CUVE_PLEINE_CM) * 100.0;
  if (pct < 0)   pct = 0;
  if (pct > 100) pct = 100;
  return pct;
}

// Met à jour le niveau d'alerte local et les actionneurs associés
void mettreAJourAlerte(float waterLevelPct) {
  if (waterLevelPct < 15.0) {
    alertLevel = 2; // critique
  } else if (waterLevelPct < 30.0) {
    alertLevel = 1; // attention
  } else {
    alertLevel = 0; // normal
  }

  // LED rouge allumée dès l'attention, buzzer seulement en critique
  digitalWrite(PIN_LED_RED, alertLevel >= 1 ? HIGH : LOW);
  digitalWrite(PIN_BUZZER,  alertLevel == 2 ? HIGH : LOW);
}

// ----------------------------------------------------------------------
// ACTIONNEUR POMPE (avec anti-rafale)
// ----------------------------------------------------------------------

// Tente de changer l'état de la pompe ; renvoie true si le changement est appliqué
bool definirPompe(bool valeur) {
  unsigned long maintenant = millis();

  if (valeur == pumpOn) {
    return true; // rien à faire
  }

  if (maintenant - lastPumpToggleMillis < MIN_PUMP_TOGGLE_INTERVAL_MS) {
    Serial.println("[Pompe] Changement ignoré (anti-rafale)");
    return false;
  }

  pumpOn = valeur;
  digitalWrite(PIN_RELAY, pumpOn ? HIGH : LOW);
  digitalWrite(PIN_LED_PUMP, pumpOn ? HIGH : LOW);
  lastPumpToggleMillis = maintenant;

  Serial.print("[Pompe] Nouvel état : ");
  Serial.println(pumpOn ? "ON" : "OFF");
  return true;
}

// ----------------------------------------------------------------------
// MQTT / THINGSBOARD
// ----------------------------------------------------------------------

void connecterWifi() {
  Serial.print("Connexion Wi-Fi");
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  while (WiFi.status() != WL_CONNECTED) {
    delay(500);
    Serial.print(".");
  }
  Serial.println(" OK");
  Serial.println(WiFi.localIP());
}

// Callback appelé à chaque message reçu (RPC entrantes de ThingsBoard)
void mqttCallback(char* topic, byte* payload, unsigned int length) {
  String topicStr = String(topic);
  String message;
  for (unsigned int i = 0; i < length; i++) {
    message += (char)payload[i];
  }

  Serial.print("[RPC] Topic: ");
  Serial.print(topicStr);
  Serial.print(" Payload: ");
  Serial.println(message);

  // Topic attendu : v1/devices/me/rpc/request/{requestId}
  if (!topicStr.startsWith("v1/devices/me/rpc/request/")) {
    return;
  }
  String requestId = topicStr.substring(String("v1/devices/me/rpc/request/").length());

  StaticJsonDocument<256> doc;
  DeserializationError err = deserializeJson(doc, message);
  if (err) {
    Serial.println("[RPC] Erreur de parsing JSON");
    return;
  }

  const char* method = doc["method"];
  if (method == nullptr) return;

  if (strcmp(method, "setPump") == 0) {
    bool valeur = doc["params"]["value"] | false;
    // En mode manuel : on obéit toujours (c'est le but du mode manuel).
    // En mode auto : on obéit aussi, car c'est l'agent Python qui envoie
    // cette RPC selon les seuils (30% / 90%).
    definirPompe(valeur);
  }
  else if (strcmp(method, "setManualMode") == 0) {
    bool valeur = doc["params"]["value"] | false;
    manualMode = valeur;
    Serial.print("[RPC] manualMode = ");
    Serial.println(manualMode ? "true" : "false");
  }

  // Réponse RPC (accusé de réception, optionnel mais propre)
  String responseTopic = "v1/devices/me/rpc/response/" + requestId;
  StaticJsonDocument<64> respDoc;
  respDoc["success"] = true;
  char buffer[64];
  serializeJson(respDoc, buffer);
  mqttClient.publish(responseTopic.c_str(), buffer);
}

void connecterMQTT() {
  mqttClient.setServer(TB_SERVER, TB_PORT);
  mqttClient.setCallback(mqttCallback);

  while (!mqttClient.connected()) {
    Serial.print("Connexion à ThingsBoard...");
    // Pour ThingsBoard : username = access token, password = vide
    if (mqttClient.connect("ESP32_CuveGuard", TB_TOKEN, NULL)) {
      Serial.println(" OK");
      mqttClient.subscribe("v1/devices/me/rpc/request/+");
    } else {
      Serial.print(" échec, code=");
      Serial.print(mqttClient.state());
      Serial.println(" -> nouvelle tentative dans 2s");
      delay(2000);
    }
  }
}

// Publie la télémétrie ESP32 (clés imposées par l'énoncé)
void publierTelemetrie(float distanceCm, float waterLevelPct,
                        float temperature, float humidity) {
  StaticJsonDocument<256> doc;
  doc["distanceCm"]    = distanceCm;
  doc["waterLevelPct"] = waterLevelPct;
  doc["temperature"]   = temperature;
  doc["humidity"]      = humidity;
  doc["pumpOn"]        = pumpOn;
  doc["manualMode"]    = manualMode;
  doc["alertLevel"]    = alertLevel;

  char buffer[256];
  serializeJson(doc, buffer);
  mqttClient.publish("v1/devices/me/telemetry", buffer);

  Serial.print("[Telemetrie] ");
  Serial.println(buffer);
}

// ----------------------------------------------------------------------
// SETUP / LOOP
// ----------------------------------------------------------------------

void setup() {
  Serial.begin(115200);

  pinMode(PIN_TRIG, OUTPUT);
  pinMode(PIN_ECHO, INPUT);
  pinMode(PIN_RELAY, OUTPUT);
  pinMode(PIN_LED_PUMP, OUTPUT);
  pinMode(PIN_LED_RED, OUTPUT);
  pinMode(PIN_BUZZER, OUTPUT);

  digitalWrite(PIN_RELAY, LOW);
  digitalWrite(PIN_LED_PUMP, LOW);
  digitalWrite(PIN_LED_RED, LOW);
  digitalWrite(PIN_BUZZER, LOW);

  dht.begin();

  connecterWifi();
  connecterMQTT();
}

void loop() {
  if (!mqttClient.connected()) {
    connecterMQTT();
  }
  mqttClient.loop();

  unsigned long maintenant = millis();
  if (maintenant - lastTelemetryMillis >= TELEMETRY_INTERVAL_MS) {
    lastTelemetryMillis = maintenant;

    float distanceCm = mesurerDistanceCm();
    float waterLevelPct = 0;
    if (distanceCm >= 0) {
      waterLevelPct = distanceVersPourcentage(distanceCm);
      mettreAJourAlerte(waterLevelPct);
    } else {
      Serial.println("[HC-SR04] Erreur de mesure");
    }

    float temperature = dht.readTemperature();
    float humidity     = dht.readHumidity();
    if (isnan(temperature) || isnan(humidity)) {
      Serial.println("[DHT22] Erreur de lecture");
      temperature = 0;
      humidity = 0;
    }

    publierTelemetrie(distanceCm, waterLevelPct, temperature, humidity);
  }
}
