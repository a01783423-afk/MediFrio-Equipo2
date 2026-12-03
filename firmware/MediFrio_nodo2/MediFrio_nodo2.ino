// =====================================================================
// MediFrío - nodo2: Golpes y orientación
// Equipo 2 - Implementación del Internet de las Cosas - Etapa 4
// Placa: NodeMCU 1.0 (ESP-12E Module)
//
// Qué hace:
//   - Lee el eje Z del acelerómetro 100 veces por segundo para detectar golpes.
//   - Cada segundo lee X, Y y Z; si Z baja de 0.7 g por 10 s, la caja está
//     mal orientada (CRITICA).
//   - LED rojo: 3 s después de un golpe o fijo mientras está mal orientada.
//
// Conexiones:
//   HW-013 (ADXL335): VCC 3.3 V, GND, X -> 1Y0, Y -> 1Y1, Z -> 1Y2 del 74HC4052
//   74HC4052: VCC (pin 16) 3.3 V; GND (8), VEE (7) y E (6) a GND;
//             S0 (10) -> D3, S1 (9) -> D4, común 1Z (13) -> A0
//   LED rojo + 330 ohm (beige) ... D2
//
// Librerías (Arduino IDE > Library Manager): PubSubClient (Nick O'Leary)
// =====================================================================
#include <ESP8266WiFi.h>
#include <PubSubClient.h>

// [CAMBIO ETAPA 4] Antes: Tec-IoT (corta MQTT cada 1-2 min).
// Ahora los 5 nodos usan el mismo hotspot. En el celular se pone este nombre
// y esta contraseña, y así nadie tiene que cambiar el código.
#define WIFI_SSID "MediFrio"
#define WIFI_PASSWORD "TU_CONTRASENA_WIFI"

const char* MQTT_SERVER = "broker.hivemq.com";   // broker público que usamos en clase
const char* NODO = "nodo2";
const char* CLIENT_ID = "TC1004BEquipo2-nodo2";  // tiene que ser único en el broker

// Todos los tópicos empiezan con esta ruta. "TC1004BEquipo2" es el prefijo de
// nuestro equipo en el broker de clase (el mismo que usamos en las actividades).
const String BASE = "TC1004BEquipo2/cadenaFrio/";
const String TOPICO_DATOS   = BASE + NODO + "/datos";
const String TOPICO_EVENTOS = BASE + NODO + "/eventos";
const String TOPICO_ESTADO  = BASE + NODO + "/estado";

const unsigned long CADA_ENVIO = 60000;   // un mensaje de datos por minuto

// Ahorro de energía: true = el Wi-Fi se apaga y se prende cada 5 min para
// mandar lo guardado (los eventos CRITICA salen al momento).
// [CAMBIO ETAPA 4] Antes: false. Ahora: true para que las pilas duren más.
// Junto con esto, en Workbench:
//   UPDATE nodos SET intervalo_envio_s = 300 WHERE id_nodo IN ('nodo2','nodo3','nodo4');
// Para las pruebas P07 y P10 (ver cada mensaje al momento) se puede poner en false.
const bool AHORRO_WIFI = true;
#define PIN_S0 D3    // selección del multiplexor 74HC4052
#define PIN_S1 D4
#define PIN_LED D2   // LED rojo

// Canales del multiplexor: 0 = X, 1 = Y, 2 = Z (todos salen por A0)
// Calibración (prueba P01): poner cada eje hacia arriba y hacia abajo y anotar A0
//   CERO = (arriba + abajo) / 2        CUENTAS_POR_G = (arriba - abajo) / 2
// [CAMBIO ETAPA 4] Valores medidos por Juan Pablo el 27/11 (antes: 512, 512, 512 y 102)
//   X: arriba 634, abajo 423      Y: arriba 637, abajo 430      Z: arriba 585.78, abajo 393.31
//   CUENTAS_POR_G = promedio de los 3 ejes (105.5, 103.5 y 96.24)
const float CERO_X = 528.5;
const float CERO_Y = 533.5;
const float CERO_Z = 489.5;
const float CUENTAS_POR_G = 101.75;

const float GOLPE = 1.0;          // cambio de más de 1 g = golpe (ADVERTENCIA)
const float GOLPE_FUERTE = 2.0;   // más de 2 g = golpe fuerte (CRITICA)
const float Z_INCLINADA = 0.7;    // Z menor a 0.7 g = inclinada más de ~45°
const unsigned long TIEMPO_INCLINADA = 10000;   // 10 s inclinada = mala orientación

float x = 0, y = 0, z = 1;
float zPromedio = 1;     // promedio de Z del último segundo (la posición "en reposo")
float sumaZ = 0;
int muestras = 0;

unsigned long ultimaMuestra = 0;
unsigned long ultimoSegundo = 0;
unsigned long ultimoEnvio = 0;
unsigned long ultimoGolpe = 0;     // para no contar el mismo golpe varias veces
unsigned long ledGolpeHasta = 0;   // el LED se queda prendido 3 s después de un golpe
unsigned long inclinadaDesde = 0;  // 0 = no está inclinada
bool malOrientada = false;
unsigned long inicioOrientacion = 0;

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
    mandarEstado("EN_LINEA");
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
// ===================== PARTE DEL NODO 2 =====================

void callback(char* topic, byte* payload, unsigned int length) {
  // este nodo no recibe mensajes
}

// Lee un eje del acelerómetro (en g) eligiendo el canal del multiplexor
float leerEje(int canal, float cero) {
  digitalWrite(PIN_S0, (canal == 1 || canal == 3) ? HIGH : LOW);
  digitalWrite(PIN_S1, (canal == 2 || canal == 3) ? HIGH : LOW);
  delayMicroseconds(200);   // tiempo para que se estabilice la lectura
  return (analogRead(A0) - cero) / CUENTAS_POR_G;
}

// Cada 10 ms: lee Z y revisa si hubo un golpe (un cambio brusco contra el reposo)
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

// Cada segundo: promedio de Z, lectura de X y Y, y revisión de la orientación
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

  // Leer Z cada 10 ms (100 veces por segundo) para no perder los golpes
  if (millis() - ultimaMuestra >= 10) {
    ultimaMuestra = millis();
    revisarGolpe();
  }

  // Cada segundo revisar la orientación
  if (millis() - ultimoSegundo >= 1000 && muestras > 0) {
    ultimoSegundo = millis();
    revisarOrientacion();
  }

  // Mandar datos cada minuto
  if (millis() - ultimoEnvio >= CADA_ENVIO) {
    ultimoEnvio = millis();
    mandarDatos("\"acc_z\":" + String(zPromedio, 2));
  }

  // LED rojo: 3 s después de un golpe, o fijo mientras está mal orientada
  if (malOrientada || millis() < ledGolpeHasta) {
    digitalWrite(PIN_LED, HIGH);
  } else {
    digitalWrite(PIN_LED, LOW);
  }
}
