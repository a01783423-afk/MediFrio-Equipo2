// MediFrío - nodo4 (presencia y ambiente de afuera)
// PIR HC-SR501 en D6 (alimentado de VIN), DHT11 afuera en D5, LED verde en D2
// y divisor de batería en A0 (3 de 1k).
// Librerías: PubSubClient, DHT sensor library y Adafruit Unified Sensor
#include <ESP8266WiFi.h>
#include <PubSubClient.h>
#include "DHT.h"

// Hotspot del celular (con Tec-IoT se caía MQTT cada 1-2 min)
#define WIFI_SSID "MediFrio"
#define WIFI_PASSWORD "TU_CONTRASENA_WIFI"

const char* MQTT_SERVER = "broker.hivemq.com";
const char* NODO = "nodo4";
const char* CLIENT_ID = "TC1004BEquipo2-nodo4";  // tiene que ser único en el broker

const String BASE = "TC1004BEquipo2/cadenaFrio/";
const String TOPICO_DATOS   = BASE + NODO + "/datos";
const String TOPICO_EVENTOS = BASE + NODO + "/eventos";
const String TOPICO_ESTADO  = BASE + NODO + "/estado";

const unsigned long CADA_ENVIO = 60000;

// true = modo ahorro (el Wi-Fi se prende cada 5 min). Para P07 y P10 se puede poner false.
// Con true hay que correr sql/05_etapa4_ahorro.sql
const bool AHORRO_WIFI = true;
#define PIN_DHT D5
#define PIN_PIR D6
#define PIN_LED D2
DHT dht(PIN_DHT, DHT11);

float temp = NAN;
float hum = NAN;
bool presencia = false;
bool huboPresencia = false;
unsigned long inicioPresencia = 0;
unsigned long ultimaDeteccion = 0;

// el PIR manda pulsos muy cortos, así que la presencia dura 3 s más
const unsigned long PRESENCIA_MIN = 3000;

unsigned long ultimaLectura = 0;
unsigned long ultimoEnvio = 0;

// ---- Wi-Fi, MQTT y cola (igual en los 5 nodos) ----
WiFiClient espClient;
PubSubClient client(espClient);

// Cola: si no hay internet se guardan hasta 60 mensajes y se mandan al reconectar
const int TAM_COLA = 60;
String colaTopico[TAM_COLA];
String colaTexto[TAM_COLA];
unsigned long colaHora[TAM_COLA];
int enCola = 0;
int seq = 0;                        // para seguir el mensaje hasta la base

unsigned long ultimoIntentoMqtt = 0;
bool wifiPrendido = true;
unsigned long inicioConexion = 0;
unsigned long ultimaConexion = 0;
bool hayUrgente = false;
bool estabaConectado = false;
unsigned long inicioSinConexion = 0;

void setup_wifi() {
  Serial.print("macAddress: ");
  Serial.println(WiFi.macAddress());
  Serial.print("Conectando WiFi --> ");
  Serial.println(WIFI_SSID);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  // espera máximo 10 s, si no conecta sigue midiendo sin internet
  int intentos = 0;
  while (WiFi.status() != WL_CONNECTED && intentos < 20) {
    delay(500);
    Serial.print(".");
    intentos++;
  }
  Serial.println();
  if (WiFi.status() == WL_CONNECTED) {
    Serial.print("WiFi conectado! IP: ");
    Serial.println(WiFi.localIP());
  } else {
    Serial.println("Sin WiFi por ahora, el nodo sigue midiendo");
  }
}

// se guarda sin la } del final porque al mandarlo se le agrega "espera"
void guardarEnCola(String topico, String texto) {
  if (enCola >= TAM_COLA) {
    Serial.println("[COLA] llena, este mensaje se pierde");
    return;
  }
  colaTopico[enCola] = topico;
  colaTexto[enCola] = texto;
  colaHora[enCola] = millis();
  enCola++;
  if (!client.connected()) {
    Serial.print("[COLA] sin conexión, mensajes guardados: ");
    Serial.println(enCola);
  }
}

void mandarCola() {
  int enviados = 0;
  while (enviados < enCola && client.connected()) {
    unsigned long espera = (millis() - colaHora[enviados]) / 1000;
    String mensaje = colaTexto[enviados] + ",\"espera\":" + String(espera) + "}";
    if (!client.publish(colaTopico[enviados].c_str(), mensaje.c_str())) {
      break;  // si falla, se intenta en la siguiente vuelta
    }
    Serial.println("[MQTT] -> " + colaTopico[enviados] + " " + mensaje);
    enviados++;
    delay(20);
  }
  for (int i = enviados; i < enCola; i++) {
    colaTopico[i - enviados] = colaTopico[i];
    colaTexto[i - enviados] = colaTexto[i];
    colaHora[i - enviados] = colaHora[i];
  }
  enCola = enCola - enviados;
}

// Datos cada minuto: {"nodo":"nodoX","seq":15, <variables> ,"espera":0}
void mandarDatos(String variables) {
  seq++;
  String texto = "{\"nodo\":\"" + String(NODO) + "\",\"seq\":" + String(seq) + "," + variables;
  guardarEnCola(TOPICO_DATOS, texto);
}

// Evento: {"nodo":"nodoX","seq":16,"tipo":"apertura","fase":"fin","nivel":"ADVERTENCIA","v":38.5,"dur":74,"espera":0}
void mandarEvento(String tipo, String fase, String nivel, float valor, unsigned long duracion) {
  seq++;
  String texto = "{\"nodo\":\"" + String(NODO) + "\",\"seq\":" + String(seq) +
                 ",\"tipo\":\"" + tipo + "\",\"fase\":\"" + fase + "\",\"nivel\":\"" + nivel +
                 "\",\"v\":" + String(valor, 2);
  if (fase == "fin") {
    texto += ",\"dur\":" + String(duracion);
  }
  Serial.println("[EVENTO] " + tipo + " " + fase + " " + nivel);
  guardarEnCola(TOPICO_EVENTOS, texto);
  if (nivel == "CRITICA") {
    hayUrgente = true;   // los eventos CRITICA no esperan al modo ahorro
  }
}

// el estado se manda directo, sin pasar por la cola
void mandarEstado(String estado) {
  String texto = "{\"nodo\":\"" + String(NODO) + "\",\"est\":\"" + estado + "\",\"pend\":" + String(enCola) + "}";
  client.publish(TOPICO_ESTADO.c_str(), texto.c_str());
  Serial.println("[MQTT] -> " + TOPICO_ESTADO + " " + texto);
}

// reconecta sin bloquear (el ejemplo de clase se quedaba en un while)
void reconnect() {
  if (millis() - ultimoIntentoMqtt < 5000) return;
  ultimoIntentoMqtt = millis();
  if (WiFi.status() != WL_CONNECTED) return;
  Serial.print("Intentando conexión MQTT ...");
  if (client.connect(CLIENT_ID)) {
    Serial.println(" conectado al broker!");
    mandarEstado("EN_LINEA");
  } else {
    Serial.print(" error, rc=");
    Serial.println(client.state());
  }
}

void revisarConexion() {
  revisarAhorro();
  if (!wifiPrendido) {
    return;
  }
  if (!client.connected()) {
    reconnect();
  }
  bool conectado = client.connected();
  // se perdió la conexión
  if (estabaConectado && !conectado) {
    inicioSinConexion = millis();
    Serial.println("[MQTT] se perdió la conexión, los mensajes se guardan en la cola");
    mandarEvento("sin_conexion", "inicio", "INFORMATIVA", 0, 0);
  }
  // regresó la conexión
  if (!estabaConectado && conectado && inicioSinConexion > 0) {
    unsigned long duracion = (millis() - inicioSinConexion) / 1000;
    mandarEvento("sin_conexion", "fin", "INFORMATIVA", 0, duracion);
    inicioSinConexion = 0;
  }
  estabaConectado = conectado;
  if (conectado) {
    client.loop();
    mandarCola();
  }
}

// ---- Modo ahorro ----
// Con AHORRO_WIFI = true el Wi-Fi se apaga y cada 5 min (o con un evento CRITICA)
// se prende para mandar lo guardado. No es deep sleep, la placa no se reinicia.
const unsigned long CADA_CONEXION = 300000;
const unsigned long TIEMPO_MAX_CONEXION = 20000;  // si en 20 s no manda, lo deja para la siguiente

void prenderWifi() {
  Serial.println("[AHORRO] prendiendo Wi-Fi, mensajes guardados: " + String(enCola));
  WiFi.forceSleepWake();
  delay(1);
  WiFi.mode(WIFI_STA);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  wifiPrendido = true;
  inicioConexion = millis();
}

void apagarWifi() {
  delay(100);
  client.disconnect();
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  WiFi.forceSleepBegin();
  delay(1);
  wifiPrendido = false;
  estabaConectado = false;
  ultimaConexion = millis();
  Serial.println("[AHORRO] Wi-Fi apagado");
}

void revisarAhorro() {
  if (!AHORRO_WIFI) return;
  if (!wifiPrendido) {
    if (millis() - ultimaConexion >= CADA_CONEXION || hayUrgente) {
      hayUrgente = false;
      prenderWifi();
    }
    return;
  }
  bool listo = client.connected() && enCola == 0 && millis() - inicioConexion > 2000;
  bool tardo = millis() - inicioConexion > TIEMPO_MAX_CONEXION;
  if (listo || tardo) {
    if (!listo) {
      Serial.println("[AHORRO] no se pudo mandar todo, se intenta en la siguiente vuelta");
    }
    apagarWifi();
  }
}

void iniciarConexion() {
  WiFi.persistent(false);
  setup_wifi();
  inicioConexion = millis();
  client.setServer(MQTT_SERVER, 1883);
  client.setCallback(callback);
  client.setSocketTimeout(3);
  espClient.setTimeout(3000);
}

// ---- Batería ----
// Divisor de 3 resistencias de 1k, el voltaje real es A0 x 3
const float FACTOR_DIVISOR = 3.0;
// poner true solo cuando el nodo esté con las pilas (con USB marca un voltaje falso)
const bool CON_PILAS = false;
const float BATERIA_BAJA = 4.8;    // volts
bool avisoBateria = false;

float leerBateria() {
  int lectura = analogRead(A0);
  return lectura * 3.3 / 1023.0 * FACTOR_DIVISOR;
}

// con USB la lectura sale mal, entonces no se manda
String textoBateria(float voltaje) {
  if (!CON_PILAS) return "";
  return ",\"bat_v\":" + String(voltaje, 2);
}

void revisarBateria(float voltaje) {
  if (CON_PILAS && voltaje < BATERIA_BAJA && !avisoBateria) {
    avisoBateria = true;
    mandarEvento("bateria_baja", "inicio", "ADVERTENCIA", voltaje, 0);
  }
}
// ---- Parte del nodo 4 ----

void callback(char* topic, byte* payload, unsigned int length) {
}

void revisarPir() {
  if (millis() < 30000) return;   // el PIR tarda unos 30 s en estabilizarse al encender
  bool hayAlguien = digitalRead(PIN_PIR) == HIGH;
  if (hayAlguien) ultimaDeteccion = millis();
  hayAlguien = hayAlguien || (presencia && millis() - ultimaDeteccion < PRESENCIA_MIN);
  if (hayAlguien && !presencia) {
    presencia = true;
    huboPresencia = true;
    inicioPresencia = millis();
    Serial.println("[SENSOR] presencia detectada");
    mandarEvento("presencia", "inicio", "INFORMATIVA", 1, 0);
  }
  if (!hayAlguien && presencia) {
    presencia = false;
    Serial.println("[SENSOR] ya no hay presencia");
    mandarEvento("presencia", "fin", "INFORMATIVA", 0, (millis() - inicioPresencia) / 1000);
  }
}

void leerSensor() {
  float t = dht.readTemperature();
  float h = dht.readHumidity();
  if (isnan(t) || isnan(h)) {
    Serial.println("[SENSOR] error al leer el DHT11");
    return;
  }
  temp = t;
  hum = h;
  Serial.print("[SENSOR] temp exterior = ");
  Serial.print(temp, 1);
  Serial.print(" °C   hum exterior = ");
  Serial.print(hum, 0);
  Serial.println(presencia ? " %   HAY PRESENCIA" : " %");
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_PIR, INPUT);
  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, LOW);
  dht.begin();
  iniciarConexion();
}

void loop() {
  revisarConexion();
  revisarPir();

  // Leer el DHT11 cada 5 s
  if (millis() - ultimaLectura >= 5000) {
    ultimaLectura = millis();
    leerSensor();
  }

  if (millis() - ultimoEnvio >= CADA_ENVIO) {
    ultimoEnvio = millis();
    if (!isnan(temp)) {
      int pres = (huboPresencia || presencia) ? 1 : 0;
      float bateria = leerBateria();
      mandarDatos("\"temp\":" + String(temp, 1) + ",\"hum\":" + String(hum, 0) +
                  ",\"pres\":" + String(pres) + textoBateria(bateria));
      revisarBateria(bateria);
      huboPresencia = false;
    }
  }

  digitalWrite(PIN_LED, presencia ? HIGH : LOW);
}
