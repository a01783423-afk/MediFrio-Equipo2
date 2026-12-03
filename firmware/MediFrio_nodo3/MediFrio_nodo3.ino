// MediFrío - nodo3 (apertura de la tapa y luz)
// HC-SR04 (TRIG en D6, ECHO en D7 con divisor), fotorresistencia en A0 y LED amarillo en D2.
// Al prender mide la tapa cerrada, así que hay que encenderlo con la tapa cerrada.
// Librería: PubSubClient
#include <ESP8266WiFi.h>
#include <PubSubClient.h>

// Hotspot del celular (con Tec-IoT se caía MQTT cada 1-2 min)
#define WIFI_SSID "MediFrio"
#define WIFI_PASSWORD "TU_CONTRASENA_WIFI"

const char* MQTT_SERVER = "broker.hivemq.com";
const char* NODO = "nodo3";
const char* CLIENT_ID = "TC1004BEquipo2-nodo3";  // tiene que ser único en el broker

const String BASE = "TC1004BEquipo2/cadenaFrio/";
const String TOPICO_DATOS   = BASE + NODO + "/datos";
const String TOPICO_EVENTOS = BASE + NODO + "/eventos";
const String TOPICO_ESTADO  = BASE + NODO + "/estado";

const unsigned long CADA_ENVIO = 60000;

// true = modo ahorro (el Wi-Fi se prende cada 5 min). Para P07 y P10 se puede poner false.
// Con true hay que correr sql/05_etapa4_ahorro.sql
const bool AHORRO_WIFI = true;
#define PIN_TRIG D6
#define PIN_ECHO D7   // con divisor porque el HC-SR04 saca 5 V
#define PIN_LED D2

const float MARGEN_CM = 3.0;      // si la distancia cambia más de 3 cm, la tapa está abierta
const int MARGEN_LUZ = 30;        // si A0 sube más de 30 sobre la oscuridad, hay luz
// un cambio cuenta solo si se repite 3 lecturas seguidas (antes daba falsas alarmas)
const int LECTURAS_SEGUIDAS = 3;
const unsigned long ABIERTA_MUCHO = 60;   // más de 60 s abierta = ADVERTENCIA

float distCerrada = 0;   // encender con la tapa cerrada y a oscuras
int luzOscuridad = 0;

float dist = 0;
int luz = 0;
int lecturasAbierta = 0;
int lecturasCerrada = 0;
int lecturasLuz = 0;
int lecturasOscuro = 0;
bool abierta = false;
unsigned long inicioApertura = 0;
bool hayLuz = false;
unsigned long inicioLuz = 0;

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
// ---- Parte del nodo 3 ----

void callback(char* topic, byte* payload, unsigned int length) {
}

float medirDistancia() {
  digitalWrite(PIN_TRIG, LOW);
  delayMicroseconds(2);
  digitalWrite(PIN_TRIG, HIGH);
  delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);
  long duracion = pulseIn(PIN_ECHO, HIGH, 30000);
  return duracion / 58.0;   // microsegundos a cm
}

void calibrar() {
  delay(500);
  distCerrada = medirDistancia();
  luzOscuridad = analogRead(A0);
  Serial.print("[CALIBRACION] distancia con tapa cerrada = ");
  Serial.print(distCerrada, 1);
  Serial.print(" cm   luz en oscuridad = ");
  Serial.println(luzOscuridad);
}

void revisarTapa() {
  dist = medirDistancia();
  if (dist == 0) {
    Serial.println("[SENSOR] el HC-SR04 no recibió eco");
    return;
  }
  if (distCerrada == 0) {   // si no se pudo calibrar al arrancar
    distCerrada = dist;
  }

  if (abs(dist - distCerrada) > MARGEN_CM) {
    lecturasAbierta++;
    lecturasCerrada = 0;
  } else {
    lecturasCerrada++;
    lecturasAbierta = 0;
  }

  // se abrió
  if (!abierta && lecturasAbierta >= LECTURAS_SEGUIDAS) {
    abierta = true;
    inicioApertura = millis();
    mandarEvento("apertura", "inicio", "INFORMATIVA", dist, 0);
  }
  // se cerró
  if (abierta && lecturasCerrada >= LECTURAS_SEGUIDAS) {
    abierta = false;
    unsigned long duracion = (millis() - inicioApertura) / 1000;
    String nivel = "INFORMATIVA";
    if (duracion > ABIERTA_MUCHO) {
      nivel = "ADVERTENCIA";
    }
    mandarEvento("apertura", "fin", nivel, dist, duracion);
  }
}

void revisarLuz() {
  luz = analogRead(A0);
  if (luz > luzOscuridad + MARGEN_LUZ) {
    lecturasLuz++;
    lecturasOscuro = 0;
  } else if (luz < luzOscuridad + MARGEN_LUZ / 2) {
    lecturasOscuro++;
    lecturasLuz = 0;
  } else {
    lecturasLuz = 0;
    lecturasOscuro = 0;
  }
  bool conLuz = hayLuz;
  if (lecturasLuz >= LECTURAS_SEGUIDAS) conLuz = true;
  if (lecturasOscuro >= LECTURAS_SEGUIDAS) conLuz = false;
  if (!hayLuz && conLuz) {
    hayLuz = true;
    inicioLuz = millis();
    mandarEvento("luz", "inicio", "INFORMATIVA", luz, 0);
  }
  if (hayLuz && !conLuz) {
    hayLuz = false;
    mandarEvento("luz", "fin", "INFORMATIVA", luz, (millis() - inicioLuz) / 1000);
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_TRIG, OUTPUT);
  pinMode(PIN_ECHO, INPUT);
  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, LOW);
  calibrar();
  iniciarConexion();
}

void loop() {
  revisarConexion();

  if (millis() - ultimaLectura >= 1000) {
    ultimaLectura = millis();
    revisarTapa();
    revisarLuz();
    Serial.print("[SENSOR] dist = ");
    Serial.print(dist, 1);
    Serial.print(" cm   luz = ");
    Serial.print(luz);
    Serial.println(abierta ? "   TAPA ABIERTA" : "   tapa cerrada");
  }

  if (millis() - ultimoEnvio >= CADA_ENVIO) {
    ultimoEnvio = millis();
    mandarDatos("\"dist\":" + String(dist, 1) + ",\"luz\":" + String(luz));
  }

  digitalWrite(PIN_LED, abierta ? HIGH : LOW);
}
