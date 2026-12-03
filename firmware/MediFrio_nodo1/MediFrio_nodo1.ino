// MediFrío - nodo1 (control térmico)
// DHT11 dentro de la hielera y relevador con el ventilador. Si pasa de 8 °C prende el ventilador
// (en AUTO máximo 5 min y luego descansa 5 min). También recibe ON/OFF/AUTO por MQTT.
// Pines: DHT11 en D5, relevador en D1, divisor de batería en A0 (3 de 10k)
// Librerías: PubSubClient, DHT sensor library y Adafruit Unified Sensor
#include <ESP8266WiFi.h>
#include <PubSubClient.h>
#include "DHT.h"

// Hotspot del celular (con Tec-IoT se caía MQTT cada 1-2 min)
#define WIFI_SSID "MediFrio"
#define WIFI_PASSWORD "TU_CONTRASENA_WIFI"

const char* MQTT_SERVER = "broker.hivemq.com";
const char* NODO = "nodo1";
const char* CLIENT_ID = "TC1004BEquipo2-nodo1";  // tiene que ser único en el broker

const String BASE = "TC1004BEquipo2/cadenaFrio/";
const String TOPICO_DATOS   = BASE + NODO + "/datos";
const String TOPICO_EVENTOS = BASE + NODO + "/eventos";
const String TOPICO_ESTADO  = BASE + NODO + "/estado";
const String TOPICO_COMANDOS = BASE + NODO + "/comandos";

const unsigned long CADA_ENVIO = 60000;

// este nodo recibe comandos, por eso no usa el modo ahorro
const bool AHORRO_WIFI = false;
#define PIN_DHT D5
#define PIN_RELE D1
DHT dht(PIN_DHT, DHT11);

const float TEMP_MAX = 8.0;      // arriba de esto: alarma y ventilador encendido
const float TEMP_APAGAR = 7.0;   // abajo de esto se apaga (para que no prenda y apague a cada rato)
const float TEMP_MIN = 2.0;      // abajo de esto: alarma de temperatura baja
const float HUM_MAX = 80.0;      // arriba de esto: alarma de humedad

float temp = NAN;
float hum = NAN;
String modo = "AUTO";
bool ventilador = false;

// en AUTO: máximo 5 min prendido y 5 min de descanso
const unsigned long VENT_MAX_PRENDIDO = 300000;   // 5 min
const unsigned long VENT_DESCANSO = 300000;       // 5 min
unsigned long ventiladorDesde = 0;
unsigned long descansoDesde = 0;
bool enDescanso = false;

bool alarmaAlta = false, alarmaBaja = false, alarmaHum = false;
unsigned long inicioAlta = 0, inicioBaja = 0, inicioHum = 0;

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
    client.subscribe(TOPICO_COMANDOS.c_str());
    mandarEstado("EN_LINEA");
    // para que el tablero sepa cómo quedó el ventilador
    mandarEstado(estadoVentilador());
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
// Con AHORRO_WIFI = true el Wi-Fi se apaga y cada minuto (o con un evento CRITICA)
// se prende para mandar lo guardado. No es deep sleep, la placa no se reinicia.
const unsigned long CADA_CONEXION = 60000;   // 1 min (antes eran 5)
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
// Divisor de 3 resistencias de 10k. El factor queda en 3.06 y no en 3 porque el NodeMCU
// trae su propio divisor en A0 (320k) que queda en paralelo con la de abajo.
const float FACTOR_DIVISOR = 3.06;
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
// ---- Parte del nodo 1 ----

// comandos: ON, OFF o AUTO
void callback(char* topic, byte* payload, unsigned int length) {
  String mensaje = "";
  for (unsigned int i = 0; i < length; i++) {
    mensaje += (char)payload[i];
  }
  Serial.println("[CMD] llegó: " + mensaje);
  if (mensaje == "ON" || mensaje == "OFF" || mensaje == "AUTO") {
    modo = mensaje;
    enDescanso = false;   // un comando nuevo cancela el descanso
    bool antes = ventilador;
    controlarVentilador();
    // si no cambió, igual se manda el estado para confirmar
    if (ventilador == antes) {
      mandarEstado(estadoVentilador());
    }
  }
}

String estadoVentilador() {
  if (enDescanso) return "VENTILADOR_PAUSA";
  return ventilador ? "VENTILADOR_ON" : "VENTILADOR_OFF";
}

void controlarVentilador() {
  bool encender = false;
  if (modo == "ON") {
    encender = true;
  } else if (modo == "OFF") {
    encender = false;
  } else {
    encender = alarmaAlta;   // AUTO: solo con temperatura alta

    if (enDescanso) {
      if (millis() - descansoDesde >= VENT_DESCANSO) {
        enDescanso = false;
        Serial.println("[ACTUADOR] terminó el descanso del ventilador");
        mandarEstado("VENTILADOR_LISTO");
      } else {
        encender = false;
      }
    }
    if (encender && ventilador && millis() - ventiladorDesde >= VENT_MAX_PRENDIDO) {
      encender = false;
      enDescanso = true;
      descansoDesde = millis();
      Serial.println("[ACTUADOR] 5 min prendido: descanso de 5 min");
    }
  }
  if (encender != ventilador) {
    ventilador = encender;
    if (ventilador) ventiladorDesde = millis();
    // nuestro relevador se activa con LOW (LOW = ventilador prendido)
    digitalWrite(PIN_RELE, ventilador ? LOW : HIGH);
    Serial.println(ventilador ? "[ACTUADOR] ventilador ENCENDIDO" : "[ACTUADOR] ventilador APAGADO");
    mandarEstado(estadoVentilador());
  }
}

void revisarAlarmas() {
  // Temperatura alta (CRITICA)
  if (!alarmaAlta && temp > TEMP_MAX) {
    alarmaAlta = true;
    inicioAlta = millis();
    mandarEvento("temp_alta", "inicio", "CRITICA", temp, 0);
  }
  if (alarmaAlta && temp < TEMP_APAGAR) {
    alarmaAlta = false;
    mandarEvento("temp_alta", "fin", "CRITICA", temp, (millis() - inicioAlta) / 1000);
  }
  // Temperatura baja (ADVERTENCIA)
  if (!alarmaBaja && temp < TEMP_MIN) {
    alarmaBaja = true;
    inicioBaja = millis();
    mandarEvento("temp_baja", "inicio", "ADVERTENCIA", temp, 0);
  }
  if (alarmaBaja && temp > TEMP_MIN + 0.5) {
    alarmaBaja = false;
    mandarEvento("temp_baja", "fin", "ADVERTENCIA", temp, (millis() - inicioBaja) / 1000);
  }
  // Humedad alta (ADVERTENCIA)
  if (!alarmaHum && hum > HUM_MAX) {
    alarmaHum = true;
    inicioHum = millis();
    mandarEvento("hum_alta", "inicio", "ADVERTENCIA", hum, 0);
  }
  if (alarmaHum && hum < HUM_MAX - 5) {
    alarmaHum = false;
    mandarEvento("hum_alta", "fin", "ADVERTENCIA", hum, (millis() - inicioHum) / 1000);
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
  Serial.print("[SENSOR] temp = ");
  Serial.print(temp, 1);
  Serial.print(" °C   hum = ");
  Serial.print(hum, 0);
  Serial.print(" %   ventilador: ");
  Serial.println(ventilador ? "ON" : "OFF");
  revisarAlarmas();
  controlarVentilador();
}

void setup() {
  Serial.begin(115200);
  digitalWrite(PIN_RELE, HIGH);  // HIGH = apagado (relevador activo con LOW)
  pinMode(PIN_RELE, OUTPUT);     // HIGH antes de OUTPUT para que no haga clic al arrancar
  dht.begin();
  iniciarConexion();
}

void loop() {
  revisarConexion();

  // Leer el DHT11 cada 5 s
  if (millis() - ultimaLectura >= 5000) {
    ultimaLectura = millis();
    leerSensor();
  }

  if (millis() - ultimoEnvio >= CADA_ENVIO) {
    ultimoEnvio = millis();
    if (!isnan(temp)) {
      float bateria = leerBateria();
      mandarDatos("\"temp\":" + String(temp, 1) + ",\"hum\":" + String(hum, 0) +
                  textoBateria(bateria));
      revisarBateria(bateria);
    }
  }
}
