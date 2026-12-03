// MediFrío - nodo2 (golpes y orientación)
// ADXL335 por el multiplexor 74HC4052 (S0 en D3, S1 en D4, salida a A0) y LED rojo en D2.
// Golpe = cambio de más de 1 g (más de 2 g es fuerte). Si Z baja de 0.7 g por 10 s está mal orientada.
// Librería: PubSubClient
#include <ESP8266WiFi.h>
#include <PubSubClient.h>

// Hotspot del celular (con Tec-IoT se caía MQTT cada 1-2 min)
#define WIFI_SSID "MediFrio"
#define WIFI_PASSWORD "TU_CONTRASENA_WIFI"

const char* MQTT_SERVER = "broker.hivemq.com";
const char* NODO = "nodo2";
const char* CLIENT_ID = "TC1004BEquipo2-nodo2";  // tiene que ser único en el broker

const String BASE = "TC1004BEquipo2/cadenaFrio/";
const String TOPICO_DATOS   = BASE + NODO + "/datos";
const String TOPICO_EVENTOS = BASE + NODO + "/eventos";
const String TOPICO_ESTADO  = BASE + NODO + "/estado";

const unsigned long CADA_ENVIO = 60000;

// true = modo ahorro (el Wi-Fi se prende cada 5 min). Para P07 y P10 se puede poner false.
// Con true hay que correr sql/05_etapa4_ahorro.sql
const bool AHORRO_WIFI = true;
#define PIN_S0 D3    // selección del multiplexor 74HC4052
#define PIN_S1 D4
#define PIN_LED D2

// Calibración (Juan Pablo, 27/11): cada eje hacia arriba y hacia abajo
// cero = (arriba + abajo) / 2, cuentas por g = (arriba - abajo) / 2 y se promedian los 3 ejes
const float CERO_X = 528.5;
const float CERO_Y = 533.5;
const float CERO_Z = 489.5;
const float CUENTAS_POR_G = 101.75;

const float GOLPE = 1.0;          // cambio de más de 1 g = golpe (ADVERTENCIA)
const float GOLPE_FUERTE = 2.0;   // más de 2 g = golpe fuerte (CRITICA)
const float Z_INCLINADA = 0.7;    // Z menor a 0.7 g = inclinada más de ~45°
const unsigned long TIEMPO_INCLINADA = 10000;   // 10 s inclinada = mala orientación

float x = 0, y = 0, z = 1;
float zPromedio = 1;     // Z en reposo
float sumaZ = 0;
int muestras = 0;

unsigned long ultimaMuestra = 0;
unsigned long ultimoSegundo = 0;
unsigned long ultimoEnvio = 0;
unsigned long ultimoGolpe = 0;     // para no contar el mismo golpe varias veces
unsigned long ledGolpeHasta = 0;   // el LED se queda prendido 3 s después de un golpe
unsigned long inclinadaDesde = 0;
bool malOrientada = false;
unsigned long inicioOrientacion = 0;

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
// ---- Parte del nodo 2 ----

void callback(char* topic, byte* payload, unsigned int length) {
}

float leerEje(int canal, float cero) {
  digitalWrite(PIN_S0, (canal == 1 || canal == 3) ? HIGH : LOW);
  digitalWrite(PIN_S1, (canal == 2 || canal == 3) ? HIGH : LOW);
  delayMicroseconds(200);
  return (analogRead(A0) - cero) / CUENTAS_POR_G;
}

// cada 10 ms: revisa si hubo golpe
void revisarGolpe() {
  z = leerEje(2, CERO_Z);
  sumaZ = sumaZ + z;
  muestras++;
  float cambio = abs(z - zPromedio);
  if (cambio > GOLPE && millis() - ultimoGolpe > 1000) {
    ultimoGolpe = millis();
    ledGolpeHasta = millis() + 3000;
    String nivel = "ADVERTENCIA";
    if (cambio > GOLPE_FUERTE) {
      nivel = "CRITICA";
    }
    Serial.print("[SENSOR] golpe de ");
    Serial.print(cambio, 2);
    Serial.println(" g");
    mandarEvento("impacto", "puntual", nivel, cambio, 0);
  }
}

// cada segundo: revisa la orientación
void revisarOrientacion() {
  zPromedio = sumaZ / muestras;
  sumaZ = 0;
  muestras = 0;
  x = leerEje(0, CERO_X);
  y = leerEje(1, CERO_Y);
  Serial.print("[SENSOR] X = ");
  Serial.print(x, 2);
  Serial.print(" g   Y = ");
  Serial.print(y, 2);
  Serial.print(" g   Z = ");
  Serial.print(zPromedio, 2);
  Serial.println(malOrientada ? " g   MAL ORIENTADA" : " g");

  if (zPromedio < Z_INCLINADA) {
    if (inclinadaDesde == 0) {
      inclinadaDesde = millis();
    }
    if (!malOrientada && millis() - inclinadaDesde >= TIEMPO_INCLINADA) {
      malOrientada = true;
      inicioOrientacion = inclinadaDesde;
      mandarEvento("orientacion", "inicio", "CRITICA", zPromedio, 0);
    }
  } else if (zPromedio > Z_INCLINADA + 0.1) {
    inclinadaDesde = 0;
    if (malOrientada) {
      malOrientada = false;
      mandarEvento("orientacion", "fin", "CRITICA", zPromedio, (millis() - inicioOrientacion) / 1000);
    }
  }
}

void setup() {
  Serial.begin(115200);
  pinMode(PIN_S0, OUTPUT);
  pinMode(PIN_S1, OUTPUT);
  pinMode(PIN_LED, OUTPUT);
  digitalWrite(PIN_LED, LOW);
  iniciarConexion();
}

void loop() {
  revisarConexion();

  if (millis() - ultimaMuestra >= 10) {
    ultimaMuestra = millis();
    revisarGolpe();
  }

  if (millis() - ultimoSegundo >= 1000 && muestras > 0) {
    ultimoSegundo = millis();
    revisarOrientacion();
  }

  if (millis() - ultimoEnvio >= CADA_ENVIO) {
    ultimoEnvio = millis();
    mandarDatos("\"acc_z\":" + String(zPromedio, 2));
  }

  if (malOrientada || millis() < ledGolpeHasta) {
    digitalWrite(PIN_LED, HIGH);
  } else {
    digitalWrite(PIN_LED, LOW);
  }
}
