// =====================================================================
// MediFrío - nodo1: Control térmico
// Equipo 2 - Implementación del Internet de las Cosas - Etapa 4
// Placa: NodeMCU 1.0 (ESP-12E Module)
//
// Qué hace:
//   - Lee temperatura y humedad (DHT11) cada 5 s y manda datos cada minuto.
//   - Temperatura arriba de 8 °C: alarma CRITICA y prende el ventilador
//     (se apaga abajo de 7 °C). Abajo de 2 °C o humedad arriba de 80 %: ADVERTENCIA.
//   - Recibe comandos por MQTT en BASE/nodo1/comandos: ON, OFF o AUTO.
//   - [CAMBIO ETAPA 4] En AUTO el ventilador dura máximo 5 min prendido y
//     descansa 5 min (manda VENTILADOR_PAUSA).
//   - [CAMBIO ETAPA 4 - tablero] Avisa por nodo1/estado cada vez que el ventilador
//     prende, apaga o entra en descanso (antes solo al recibir un comando).
//
// Conexiones:
//   DHT11 DATA ......... D5   (VCC 3.3 V, GND)
//   Relevador IN ....... D1   (relevador y ventilador a 5 V)
//   Divisor de batería . A0   (VIN -> 10k -> 10k -> A0 -> 10k -> GND)  [CAMBIO ETAPA 4: antes 1k]
//
// Librerías (Arduino IDE > Library Manager): PubSubClient (Nick O'Leary), DHT sensor library (Adafruit)
//   y Adafruit Unified Sensor
// =====================================================================
#include <ESP8266WiFi.h>
#include <PubSubClient.h>
#include "DHT.h"

// [CAMBIO ETAPA 4] Antes: Tec-IoT (corta MQTT cada 1-2 min).
// Ahora los 5 nodos usan el mismo hotspot. En el celular se pone este nombre
// y esta contraseña, y así nadie tiene que cambiar el código.
#define WIFI_SSID "MediFrio"
#define WIFI_PASSWORD "TU_CONTRASENA_WIFI"

const char* MQTT_SERVER = "broker.hivemq.com";   // broker público que usamos en clase
const char* NODO = "nodo1";
const char* CLIENT_ID = "TC1004BEquipo2-nodo1";  // tiene que ser único en el broker

// Todos los tópicos empiezan con esta ruta. "TC1004BEquipo2" es el prefijo de
// nuestro equipo en el broker de clase (el mismo que usamos en las actividades).
const String BASE = "TC1004BEquipo2/cadenaFrio/";
const String TOPICO_DATOS   = BASE + NODO + "/datos";
const String TOPICO_EVENTOS = BASE + NODO + "/eventos";
const String TOPICO_ESTADO  = BASE + NODO + "/estado";
const String TOPICO_COMANDOS = BASE + NODO + "/comandos";

const unsigned long CADA_ENVIO = 60000;   // un mensaje de datos por minuto

// Este nodo recibe mensajes por MQTT (comandos del ventilador), así que su Wi-Fi va
// siempre prendido. No cambiar a true.
const bool AHORRO_WIFI = false;
#define PIN_DHT D5
#define PIN_RELE D1
DHT dht(PIN_DHT, DHT11);

const float TEMP_MAX = 8.0;      // arriba de esto: alarma y ventilador encendido
const float TEMP_APAGAR = 7.0;   // abajo de esto se apaga (así no prende y apaga a cada rato)
const float TEMP_MIN = 2.0;      // abajo de esto: alarma de temperatura baja
const float HUM_MAX = 80.0;      // arriba de esto: alarma de humedad

float temp = NAN;
float hum = NAN;
String modo = "AUTO";            // AUTO, ON u OFF (se cambia desde la API)
bool ventilador = false;

// [CAMBIO ETAPA 4] Límite del ventilador en AUTO: máximo 5 min prendido y
// luego 5 min de descanso (cuida el ventilador y gasta menos energía).
// Con ON u OFF manda el comando y no hay límite.
const unsigned long VENT_MAX_PRENDIDO = 300000;   // 5 min
const unsigned long VENT_DESCANSO = 300000;       // 5 min
unsigned long ventiladorDesde = 0;   // cuándo prendió por última vez
unsigned long descansoDesde = 0;
bool enDescanso = false;

bool alarmaAlta = false, alarmaBaja = false, alarmaHum = false;
unsigned long inicioAlta = 0, inicioBaja = 0, inicioHum = 0;

unsigned long ultimaLectura = 0;
unsigned long ultimoEnvio = 0;

// ===================== WI-FI, MQTT Y COLA (igual en los 5 nodos) =====================
WiFiClient espClient;
PubSubClient client(espClient);

// Cola de mensajes: todo mensaje (datos y eventos) se guarda aquí primero
// y luego se manda. Si no hay internet, se quedan guardados (máximo 60) y
// se mandan en orden cuando regresa la conexión (60 mensajes = unos 50 min sin señal).
const int TAM_COLA = 60;
String colaTopico[TAM_COLA];
String colaTexto[TAM_COLA];
unsigned long colaHora[TAM_COLA];   // millis() del momento en que se creó cada mensaje
int enCola = 0;                     // cuántos mensajes hay guardados
int seq = 0;                        // número de mensaje, sirve para seguirlo hasta la base

unsigned long ultimoIntentoMqtt = 0;
bool wifiPrendido = true;           // false = apagado a propósito por el modo ahorro
unsigned long inicioConexion = 0;   // cuándo se prendió el Wi-Fi
unsigned long ultimaConexion = 0;   // cuándo se apagó por última vez
bool hayUrgente = false;            // hay un evento CRITICA esperando
bool estabaConectado = false;
unsigned long inicioSinConexion = 0;

void setup_wifi() {
  Serial.print("macAddress: ");
  Serial.println(WiFi.macAddress());
  Serial.print("Conectando WiFi --> ");
  Serial.println(WIFI_SSID);
  WiFi.begin(WIFI_SSID, WIFI_PASSWORD);
  // Esperamos máximo 10 s. Si no conecta, el nodo sigue midiendo sin internet
  // y el ESP8266 sigue intentando conectarse solo.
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

// Guarda un mensaje en la cola. El texto va SIN la llave final "}" porque
// al mandarlo le agregamos cuántos segundos esperó ("espera").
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

// Manda los mensajes guardados, del más viejo al más nuevo
void mandarCola() {
  int enviados = 0;
  while (enviados < enCola && client.connected()) {
    unsigned long espera = (millis() - colaHora[enviados]) / 1000;  // segundos en la cola
    String mensaje = colaTexto[enviados] + ",\"espera\":" + String(espera) + "}";
    if (!client.publish(colaTopico[enviados].c_str(), mensaje.c_str())) {
      break;  // si falla, se vuelve a intentar en la siguiente vuelta del loop
    }
    Serial.println("[MQTT] -> " + colaTopico[enviados] + " " + mensaje);
    enviados++;
    delay(20);  // pausa corta para no saturar al broker
  }
  // Los que no se mandaron se recorren al inicio de la cola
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
// fase = inicio, fin o puntual. "dur" (segundos que duró) solo va en los de fin.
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
    hayUrgente = true;   // con el modo ahorro, un evento CRITICA no espera los 5 min
  }
}

// Estado: se manda directo (no pasa por la cola). "pend" = mensajes en la cola
void mandarEstado(String estado) {
  String texto = "{\"nodo\":\"" + String(NODO) + "\",\"est\":\"" + estado + "\",\"pend\":" + String(enCola) + "}";
  client.publish(TOPICO_ESTADO.c_str(), texto.c_str());
  Serial.println("[MQTT] -> " + TOPICO_ESTADO + " " + texto);
}

// Reconexión SIN bloquear: intenta una vez cada 5 s y mientras tanto el
// nodo sigue midiendo y actuando (a diferencia del ejemplo de clase, que
// se queda esperando en un while).
void reconnect() {
  if (millis() - ultimoIntentoMqtt < 5000) return;
  ultimoIntentoMqtt = millis();
  if (WiFi.status() != WL_CONNECTED) return;
  Serial.print("Intentando conexión MQTT ...");
  if (client.connect(CLIENT_ID)) {
    Serial.println(" conectado al broker!");
    client.subscribe(TOPICO_COMANDOS.c_str());
    mandarEstado("EN_LINEA");
    // [CAMBIO ETAPA 4 - tablero] Solo en el nodo1: después de EN_LINEA manda cómo está
    // el ventilador, para que el tablero no se quede con "EN_LINEA" como último estado.
    mandarEstado(estadoVentilador());
  } else {
    Serial.print(" error, rc=");
    Serial.println(client.state());
  }
}

// Se llama en cada vuelta del loop
void revisarConexion() {
  revisarAhorro();         // solo hace algo si AHORRO_WIFI = true
  if (!wifiPrendido) {
    return;                // Wi-Fi apagado a propósito: no hay nada que revisar
  }
  if (!client.connected()) {
    reconnect();
  }
  bool conectado = client.connected();
  // Se perdió la conexión: se anota el evento (se manda cuando regrese)
  if (estabaConectado && !conectado) {
    inicioSinConexion = millis();
    Serial.println("[MQTT] se perdió la conexión, los mensajes se guardan en la cola");
    mandarEvento("sin_conexion", "inicio", "INFORMATIVA", 0, 0);
  }
  // Regresó la conexión: evento de fin con los segundos que estuvo sin red
  if (!estabaConectado && conectado && inicioSinConexion > 0) {
    unsigned long duracion = (millis() - inicioSinConexion) / 1000;
    mandarEvento("sin_conexion", "fin", "INFORMATIVA", 0, duracion);
    inicioSinConexion = 0;
  }
  estabaConectado = conectado;
  if (conectado) {
    client.loop();   // revisa si llegó algún mensaje
    mandarCola();
  }
}

// ===================== MODO AHORRO (AHORRO_WIFI) =====================
// Con AHORRO_WIFI = true el Wi-Fi se apaga y el nodo sigue midiendo y
// guardando en la cola. Cada 5 min (o si hay un evento CRITICA) prende el
// Wi-Fi, manda todo lo guardado y lo vuelve a apagar. La placa NO se
// reinicia (no es deep sleep), así que no se pierde nada.
const unsigned long CADA_CONEXION = 300000;       // 5 min con el Wi-Fi apagado
const unsigned long TIEMPO_MAX_CONEXION = 20000;  // si en 20 s no logra mandar, se rinde hasta la siguiente vuelta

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
  delay(100);              // tiempo para que salga lo último que se publicó
  client.disconnect();
  WiFi.disconnect(true);
  WiFi.mode(WIFI_OFF);
  WiFi.forceSleepBegin();
  delay(1);
  wifiPrendido = false;
  estabaConectado = false; // la desconexión fue a propósito: no es evento sin_conexion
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
  // Wi-Fi prendido: se apaga cuando ya mandó todo, o si tardó demasiado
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
  WiFi.persistent(false);  // no reescribir la red en la flash cada vez que se conecta
  setup_wifi();
  inicioConexion = millis();
  client.setServer(MQTT_SERVER, 1883);
  client.setCallback(callback);
  client.setSocketTimeout(3);  // si el broker no contesta, no se queda trabado mucho tiempo
  espClient.setTimeout(3000);
}
// ===================== FIN DE LA PARTE COMÚN =====================

// ===================== BATERÍA =====================
// [CAMBIO ETAPA 4] Divisor en A0 con 3 resistencias de 10 kOhm (antes 1 kOhm):
//   VIN - 10k - 10k - A0 - 10k - GND
// En teoría A0 recibe 1/3 del voltaje de las pilas (factor 3). Pero el NodeMCU trae
// en A0 su propio divisor interno de 220k + 100k = 320k, que queda en paralelo con
// la resistencia de abajo: 10k || 320k = 9.7k. Factor real = (20k + 9.7k) / 9.7k = 3.06.
// Con 1k ese efecto era tan chico que 3.0 estaba bien; con 10k ya se nota (~2 %).
const float FACTOR_DIVISOR = 3.06;
// [ETAPA 4] Se deja en false a propósito: con USB o power bank marca un voltaje
// falso y puede mandar bateria_baja. Cambiar a true SOLO en el nodo que ya
// esté conectado a las 4 pilas AA (nodos 1, 4 y 5 miden batería; el nodo3 va con power bank).
const bool CON_PILAS = false;
const float BATERIA_BAJA = 4.8;    // volts
bool avisoBateria = false;

float leerBateria() {
  int lectura = analogRead(A0);
  return lectura * 3.3 / 1023.0 * FACTOR_DIVISOR;
}

// Solo se manda bat_v si el nodo está con pilas. Con USB, A0 no tiene el divisor
// conectado y la lectura es basura (por ejemplo 7.18 V), así que mejor no mandarla.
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
// ===================== PARTE DEL NODO 1 =====================

// Llega un comando por MQTT. Es texto simple: ON, OFF o AUTO
void callback(char* topic, byte* payload, unsigned int length) {
  String mensaje = "";
  for (unsigned int i = 0; i < length; i++) {
    mensaje += (char)payload[i];
  }
  Serial.println("[CMD] llegó: " + mensaje);
  if (mensaje == "ON" || mensaje == "OFF" || mensaje == "AUTO") {
    modo = mensaje;
    enDescanso = false;   // [CAMBIO ETAPA 4] un comando nuevo cancela el descanso
    bool antes = ventilador;
    controlarVentilador();
    // [CAMBIO ETAPA 4 - tablero] Si el ventilador cambió, controlarVentilador() ya
    // mandó el estado. Si no cambió, se manda aquí como confirmación del comando.
    if (ventilador == antes) {
      mandarEstado(estadoVentilador());
    }
  }
}

// [CAMBIO ETAPA 4 - tablero] Texto del estado del ventilador para nodo1/estado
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

    // [CAMBIO ETAPA 4] Límite de 5 min prendido / 5 min de descanso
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
      // VENTILADOR_PAUSA se manda abajo, al apagarse (enDescanso ya es true)
    }
  }
  if (encender != ventilador) {
    ventilador = encender;
    if (ventilador) ventiladorDesde = millis();   // [CAMBIO ETAPA 4]
    // Nuestro relevador se activa con LOW (prueba del clic: hizo clic con IN en GND).
    // LOW = relevador cerrado = ventilador prendido; HIGH = apagado.
    digitalWrite(PIN_RELE, ventilador ? LOW : HIGH);
    Serial.println(ventilador ? "[ACTUADOR] ventilador ENCENDIDO" : "[ACTUADOR] ventilador APAGADO");
    // [CAMBIO ETAPA 4 - tablero] Antes solo se avisaba con un comando; en AUTO el
    // ventilador prendía sin avisar y el tablero no lo veía. Ahora avisa en cada cambio.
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
  pinMode(PIN_RELE, OUTPUT);     // se pone HIGH antes para que no haga clic al arrancar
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

  // Mandar datos cada minuto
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
