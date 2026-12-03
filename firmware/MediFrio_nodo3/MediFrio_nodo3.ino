// =====================================================================
// MediFrío - nodo3: Apertura de la tapa y luz
// Equipo 2 - Implementación del Internet de las Cosas - Etapa 4
// Placa: NodeMCU 1.0 (ESP-12E Module)
//
// Qué hace:
//   - Al arrancar mide la distancia a la tapa cerrada y la luz a oscuras
//     (encender con la tapa CERRADA).
//   - Cada segundo mide; si la distancia cambia más de 3 cm, la tapa se abrió.
//     Si estuvo abierta más de 60 s, el cierre se marca como ADVERTENCIA.
//   - La fotorresistencia en A0 mide la luz. LED amarillo = tapa abierta.
//
// Conexiones:
//   HC-SR04 TRIG ....... D6   (VCC 5 V)
//   HC-SR04 ECHO ....... D7   (ECHO -> 1k -> D7 -> 1k -> 1k -> GND, azules)
//   Fotorresistencia ... A0   (3V3 -> fotorresistencia -> A0 -> 1k azul -> GND)
//   LED amarillo + 330 ohm (beige) D2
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
const char* NODO = "nodo3";
const char* CLIENT_ID = "TC1004BEquipo2-nodo3";  // tiene que ser único en el broker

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
#define PIN_TRIG D6
#define PIN_ECHO D7   // con divisor 1k / 2k, porque el HC-SR04 saca 5 V
#define PIN_LED D2    // LED amarillo
// La fotorresistencia en A0 mide la luz: con más luz, A0 marca un número más alto

const float MARGEN_CM = 3.0;      // si la distancia cambia más de 3 cm, la tapa está abierta
const int MARGEN_LUZ = 30;        // si A0 sube más de 30 sobre la oscuridad, hay luz
// [CAMBIO ETAPA 4] Los sensores eran muy sensibles: con una o dos lecturas raras
// mandaban apertura o luz y al segundo siguiente el fin. Ahora un cambio cuenta
// solo si se repite en 3 lecturas seguidas (3 s), tanto para abrir como para cerrar.
// La luz se apaga hasta que baja a la mitad del margen (así no rebota en el límite).
const int LECTURAS_SEGUIDAS = 3;
const unsigned long ABIERTA_MUCHO = 60;   // más de 60 s abierta = ADVERTENCIA

float distCerrada = 0;   // se miden al arrancar: encender con la tapa CERRADA y a oscuras
int luzOscuridad = 0;

float dist = 0;
int luz = 0;
int lecturasAbierta = 0;   // lecturas seguidas con la tapa abierta (evita falsas alarmas)
int lecturasCerrada = 0;   // [CAMBIO ETAPA 4] lecturas seguidas con la tapa cerrada
int lecturasLuz = 0;       // [CAMBIO ETAPA 4] lecturas seguidas con luz
int lecturasOscuro = 0;    // [CAMBIO ETAPA 4] lecturas seguidas sin luz
bool abierta = false;
unsigned long inicioApertura = 0;
bool hayLuz = false;
unsigned long inicioLuz = 0;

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
// ===================== PARTE DEL NODO 3 =====================

void callback(char* topic, byte* payload, unsigned int length) {
  // este nodo no recibe mensajes
}

float medirDistancia() {
  digitalWrite(PIN_TRIG, LOW);
  delayMicroseconds(2);
  digitalWrite(PIN_TRIG, HIGH);
  delayMicroseconds(10);
  digitalWrite(PIN_TRIG, LOW);
  long duracion = pulseIn(PIN_ECHO, HIGH, 30000);   // espera el eco máximo 30 ms
  return duracion / 58.0;   // microsegundos a centímetros (0 si no hubo eco)
}

// Al arrancar se mide cómo se ve la caja cerrada y a oscuras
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

  // Se abrió (3 lecturas seguidas para no confundir ruido con apertura)
  if (!abierta && lecturasAbierta >= LECTURAS_SEGUIDAS) {
    abierta = true;
    inicioApertura = millis();
    mandarEvento("apertura", "inicio", "INFORMATIVA", dist, 0);
  }
  // Se cerró (también 3 lecturas seguidas)  [CAMBIO ETAPA 4]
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
  // [CAMBIO ETAPA 4] prende arriba del margen, apaga abajo de la mitad del margen,
  // y en los dos casos tiene que repetirse 3 lecturas seguidas
  if (luz > luzOscuridad + MARGEN_LUZ) {
    lecturasLuz++;
    lecturasOscuro = 0;
  } else if (luz < luzOscuridad + MARGEN_LUZ / 2) {
    lecturasOscuro++;
    lecturasLuz = 0;
  } else {
    lecturasLuz = 0;      // en medio: no cambia nada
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

  // Medir cada segundo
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

  // Mandar datos cada minuto
  if (millis() - ultimoEnvio >= CADA_ENVIO) {
    ultimoEnvio = millis();
    mandarDatos("\"dist\":" + String(dist, 1) + ",\"luz\":" + String(luz));
  }

  // LED amarillo prendido mientras la tapa está abierta
  digitalWrite(PIN_LED, abierta ? HIGH : LOW);
}
