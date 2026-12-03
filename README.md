# MediFrío · Monitoreo IoT de la cadena de frío

Proyecto del Equipo 2 para **TC1004B Implementación del Internet de las Cosas** (Tecnológico de Monterrey).

MediFrío es una red de **5 nodos NodeMCU ESP8266** que va con un contenedor de medicamentos (en el prototipo, una hielera con geles fríos) y registra lo que le pasa en el camino:
temperatura, humedad, golpes, orientación, aperturas de la tapa, luz, presencia de personas y batería.
Cada nodo reacciona en el momento (ventilador, LEDs, semáforo) y manda todo por MQTT a un backend que lo guarda en MySQL.
Un tablero en Node-RED muestra los datos y los indicadores, y permite controlar el ventilador.

Equipo: Rubén Rodríguez Ruiz · Patricio Alberto Ferrara Valenzuela · Diego Gerardo Zavala Sánchez · Juan Pablo Ricaño Domínguez · Alonso Flores Montes de Oca

---

## 1. Cómo funciona

```
Sensores → NodeMCU → Wi-Fi → MQTT (broker.hivemq.com) → backend Node.js → MySQL
                                                              ↑    │
                                       Node-RED (tablero) ── HTTP API (x-api-key)
Botón ON/OFF/AUTO → POST /api/comando → backend → MQTT → nodo1 → relevador → ventilador
```

- **Nodos:** cada uno lee sus sensores, decide sus alarmas y mueve su actuador aunque no haya internet. Si se cae la red, guarda hasta 60 mensajes y los manda al reconectar.
- **Broker MQTT:** `broker.hivemq.com:1883`. Todos los tópicos empiezan con `TC1004BEquipo2/cadenaFrio/`.
- **Backend (`backend/index.js`):** es lo único que toca MySQL. Recibe los mensajes, los revisa y los guarda. Cada 30 s revisa qué nodos dejaron de reportar y publica el color del semáforo. Además ofrece la API HTTP.
- **MySQL (`medifrio`):** 5 tablas: `nodos`, `variables`, `sensores` (catálogos), `mediciones` y `eventos` (historial).
- **Node-RED:** el tablero. **No se conecta a MySQL**: todo se lo pide a la API.

### Los 5 nodos

| Nodo | Responsable | Función | Sensores | Actuador | Fuente | Wi-Fi |
|---|---|---|---|---|---|---|
| nodo1 | Alonso | Control térmico | DHT11 dentro (D5), batería (A0) | Relevador (D1) + ventilador | 4 pilas AA | Siempre encendido |
| nodo2 | Juan Pablo | Golpes y orientación | ADXL335 por 74HC4052 (A0, D3, D4) | LED rojo (D2) | 4 pilas AA | Modo ahorro |
| nodo3 | Patricio | Apertura y luz | HC-SR04 (D6/D7), fotorresistencia (A0) | LED amarillo (D2) | Power bank | Modo ahorro |
| nodo4 | Rubén | Presencia y ambiente exterior | PIR (D6), DHT11 fuera (D5), batería (A0) | LED verde (D2) | 4 pilas AA | Modo ahorro |
| nodo5 | Diego | 2.º punto de temperatura y semáforo | DHT11 dentro (D5), batería (A0) | LED RGB (D1, D2, D6) | 4 pilas AA | Siempre encendido |

**Modo ahorro:** el Wi-Fi se apaga y se prende cada 5 min para mandar lo guardado. Los eventos CRÍTICOS (golpe fuerte, mala orientación) salen al momento. Los nodos 1 y 5 no lo usan porque tienen que recibir mensajes (comandos y semáforo).

### Tópicos MQTT (BASE = `TC1004BEquipo2/cadenaFrio`)

| Tópico | Publica | Recibe | Contenido | Retain |
|---|---|---|---|---|
| `BASE/nodoX/datos` | nodoX | backend | JSON con el último valor de cada variable, cada 60 s | No |
| `BASE/nodoX/eventos` | nodoX | backend | JSON de alarma o evento (inicio, fin o puntual) | No |
| `BASE/nodoX/estado` | nodoX | backend | JSON con estado y mensajes en cola | No |
| `BASE/nodo1/comandos` | backend | nodo1 y backend | `ON`, `OFF` o `AUTO` | Sí |
| `BASE/estadoGeneral` | backend | nodo5 | `verde`, `amarillo` o `rojo` | Sí |

Ejemplo de datos: `{"nodo":"nodo1","seq":15,"temp":5.2,"hum":71,"bat_v":5.95,"espera":0}`

### API del backend (puerto 3000, todas piden el encabezado `x-api-key`)

| Ruta | Para qué |
|---|---|
| `GET /api/ultimas` | Última lectura de cada sensor con OK / ALTO / BAJO |
| `GET /api/historial?variable=temp&horas=6` | Serie de tiempo para las gráficas |
| `GET /api/indicadores?horas=24` | Los 5 indicadores, el semáforo y el estado del ventilador |
| `GET /api/mediciones?nodo=nodo1&limit=10` | Últimas mediciones guardadas |
| `GET /api/eventos?limit=20&nivel=CRITICA` | Últimos eventos (filtro de nivel opcional) |
| `GET /api/nodos` | Conexión de los 5 nodos |
| `POST /api/comando` | `{"nodo":"nodo1","comando":"ON"}` → manda el comando al ventilador |

Respuestas: 200 bien, 400 datos inválidos (solo en el comando), 401 sin llave, 500 error de MySQL.

---

## 2. Carpetas

```
firmware/     Código de los 5 nodos (Arduino IDE), uno por carpeta
backend/      index.js, package.json, config.example.js
sql/          01_esquema, 02_catalogos, 03_usuarios, 04_consultas_verificacion, 05_etapa4_ahorro
nodered/      medifrio_tablero_flows.json (tablero) y LEEME_TABLERO.md (cómo instalarlo)
fritzing/     Diagramas de conexiones de cada nodo (.fzz)
CAMBIOS_ETAPA4.txt   Qué cambió en la última etapa y por qué
```

---

## 3. Cómo ponerlo a funcionar

Orden: **base de datos → backend → nodos → tablero**.

### 3.1 Base de datos (laptop servidor)

1. Abrir MySQL Workbench y correr, en orden: `01_esquema.sql`, `02_catalogos.sql`, `03_usuarios.sql` y `05_etapa4_ahorro.sql`.
2. Antes de correr `03_usuarios.sql`, cambiar las contraseñas de ejemplo. Las mismas van en `backend/config.js`.
3. `04_consultas_verificacion.sql` trae las consultas para revisar que todo se guarda (se corren una por una).

### 3.2 Backend

```
cd backend
copy config.example.js config.js      (en Mac/Linux: cp)
npm install
npm start
```

En `config.js` poner la contraseña del usuario `medifrio_api`, una llave para la API (`apiKey`) y el puerto de MySQL que muestra Workbench (en la laptop del equipo es 3307).
`config.js` no se sube a GitHub.

Si funciona, sale `Conectado al broker…` y `API escuchando en el puerto 3000`, y cada 30 s `Revisión: semáforo en …`.

Prueba rápida (en **cmd**, no en PowerShell):

```
curl -H "x-api-key: TU_LLAVE" http://localhost:3000/api/nodos
```

### 3.3 Nodos

1. Arduino IDE con la placa **NodeMCU 1.0 (ESP-12E Module)** (paquete esp8266).
2. Librerías (Library Manager): **PubSubClient** (Nick O'Leary), **DHT sensor library** y **Adafruit Unified Sensor** (Adafruit).
3. En cada sketch poner el nombre y la contraseña del hotspot en `WIFI_SSID` y `WIFI_PASSWORD`.
4. En los nodos 1, 4 y 5: `CON_PILAS = true` solo cuando estén conectados a las pilas. Con USB se queda en `false`, porque si no manda un voltaje falso.
5. Subir el sketch y abrir el monitor serie a 115200. Tienen que salir líneas `[SENSOR]` y `[MQTT] -> …/datos`.
6. Para subir código con pilas: primero desconectar el cable rojo del portapilas y luego conectar el USB.

Wi-Fi: usar el hotspot de un celular en 2.4 GHz. Tec-IoT corta la conexión MQTT cada 1 a 2 min.

### 3.4 Tablero (Node-RED)

Pasos completos en `nodered/LEEME_TABLERO.md`. Resumen:

```
npm install -g --unsafe-perm node-red
node-red
```

En `http://localhost:1880`: Menú → Manage palette → Install → `@flowfuse/node-red-dashboard`.
Menú → Import → `nodered/medifrio_tablero_flows.json`. En el nodo **Configuración** poner la URL del backend y la misma llave de `config.js`. Deploy.
El tablero queda en `http://localhost:1880/dashboard`.

---

## 4. Qué hace cada nodo

| Nodo | Alarma | Cuándo | Qué hace |
|---|---|---|---|
| nodo1 | temp_alta (CRÍTICA) | > 8 °C (termina < 7 °C) | En AUTO prende el ventilador (máx. 5 min y 5 min de descanso) |
| nodo1, nodo5 | temp_baja / hum_alta (ADVERTENCIA) | < 2 °C / > 80 % | Evento; nodo5 en amarillo |
| nodo2 | impacto | Cambio > 1 g (leve) o > 2 g (fuerte, CRÍTICA) | LED rojo 3 s |
| nodo2 | orientacion (CRÍTICA) | Z < 0.7 g por 10 s | LED rojo fijo |
| nodo3 | apertura | La tapa se separa > 3 cm por 3 s | LED amarillo; ADVERTENCIA si duró > 60 s |
| nodo3 | luz | Luz sobre la oscuridad por 3 s | Evento |
| nodo4 | presencia | El PIR detecta movimiento | LED verde |
| nodos 1, 4, 5 | bateria_baja (ADVERTENCIA) | < 4.8 V con pilas | Evento |
| todos | sin_conexion | Se pierde el broker | Guarda en la cola; nodo5 en azul |

Semáforo del nodo5: rojo con temperatura alta en el nodo5; amarillo con temperatura baja o humedad alta en el nodo5; azul sin conexión. Si todo está bien en el nodo5, muestra el color del backend: rojo con una alarma CRÍTICA abierta o un golpe fuerte en los últimos 10 min; amarillo con una ADVERTENCIA, un golpe leve o un nodo sin reportar; verde si no hay nada.

---

## 5. Problemas comunes

| Síntoma | Qué hacer |
|---|---|
| El nodo no se conecta al broker (rc=-4) | Usar el hotspot, no Tec-IoT |
| Dos placas se desconectan una a la otra | Cada placa debe tener su propio `CLIENT_ID` |
| `Access denied for user medifrio_api` | Revisar contraseña y puerto (3307) en `config.js` |
| La API responde 401 | Falta el encabezado `x-api-key` o la llave no es la de `config.js` |
| curl con JSON responde "Expected property name" | Correrlo en cmd, no en PowerShell |
| El ventilador se prende solo cada vez que el nodo1 se reconecta | Quedó un `ON` retenido: mandar `AUTO` al terminar las pruebas |
| bat_v marca ~7 V con USB | `CON_PILAS = false` mientras esté con USB |
| Los nodos 2, 3 o 4 salen SIN_CONEXION | Correr `05_etapa4_ahorro.sql` (intervalo de 300 s) |
| Semáforo siempre en rojo | Los DHT11 de los nodos 1 y 5 tienen que estar dentro de la hielera fría |

---

## 6. Seguridad

Este repositorio **no trae contraseñas ni llaves reales**. La contraseña del Wi-Fi, la llave de la API y las contraseñas de MySQL se ponen solo en las copias locales.
El broker público no tiene usuario ni contraseña: cualquiera que conozca el prefijo puede leer los mensajes. Para un uso real habría que usar un broker con usuario, contraseña y TLS.
