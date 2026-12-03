// =====================================================================
// MediFrío - Backend (Etapa 4 / entrega final)
//
//   Nodos --MQTT--> broker.hivemq.com --> [este backend] --SQL--> MySQL
//   Usuario / Node-RED --HTTP--> [API] --MQTT--> nodo1 (ventilador)
//
// Es el ÚNICO que escribe en MySQL. Hace 3 cosas:
//   1. Escucha los mensajes de los nodos y los guarda en MySQL.
//   2. Cada 30 s revisa qué nodos dejaron de reportar y manda el color
//      del semáforo (verde / amarillo / rojo) al nodo5.
//   3. Tiene una API HTTP (con x-api-key) para consultar datos y mandar
//      comandos al ventilador. El tablero de Node-RED usa esta API.
//
// [CAMBIO ETAPA 4 - tablero] Rutas nuevas para Node-RED:
//   GET /api/ultimas, GET /api/historial, GET /api/indicadores
//   y filtro ?nivel= en GET /api/eventos. Las rutas de antes no cambian.
// =====================================================================
const express = require('express');
const mqtt = require('mqtt');
const mysql = require('mysql2/promise');
const cfg = require('./config');

// Todos los tópicos empiezan así (el prefijo del equipo evita mezclarnos con otros)
const BASE = `${cfg.prefijoEquipo}/cadenaFrio`;

// Variables que pueden venir en un mensaje de datos
const VARIABLES = ['temp', 'hum', 'acc_z', 'dist', 'luz', 'pres', 'bat_v'];

// dateStrings: fechas como texto 'AAAA-MM-DD hh:mm:ss' (hora de la laptop)
// decimalNumbers: [CAMBIO ETAPA 4] que SUM() y ROUND() regresen números y no texto
const db = mysql.createPool({ ...cfg.db, dateStrings: true, decimalNumbers: true });

function log(texto) {
  console.log(`[${new Date().toLocaleString('es-MX')}] ${texto}`);
}

// ---------------------------------------------------------------------
// 1. Mensajes de los nodos -> MySQL
// ---------------------------------------------------------------------

// La hora la pone el backend. Si el mensaje esperó en la cola del nodo
// (sin internet), el nodo manda "espera" en segundos y se la restamos.
function horaDeMedicion(msg) {
  const espera = Number(msg.espera) || 0;
  return new Date(Date.now() - espera * 1000);
}

async function marcarEnLinea(nodo) {
  await db.query(
    `UPDATE nodos SET en_linea = 1, ultimo_mensaje = NOW(),
       estado = IF(estado = 'SIN_CONEXION', 'EN_LINEA', estado)
     WHERE id_nodo = ?`, [nodo]);
}

// {"nodo":"nodo1","seq":15,"temp":5.2,"hum":71,"bat_v":4.95,"espera":0}
async function guardarDatos(msg) {
  const fecha = horaDeMedicion(msg);
  const diferido = Number(msg.espera) > 60;   // llegó más de 1 min tarde
  for (const variable of VARIABLES) {
    if (msg[variable] === undefined) continue;
    const valor = Number(msg[variable]);

    // ¿Qué sensor de este nodo mide esta variable? (y su rango físico)
    const [sensores] = await db.query(
      `SELECT s.id_sensor, v.rango_min, v.rango_max
       FROM sensores s JOIN variables v ON v.id_variable = s.id_variable
       WHERE s.id_nodo = ? AND s.id_variable = ?`, [msg.nodo, variable]);
    if (sensores.length === 0) {
      log(`   ${variable}: ${msg.nodo} no tiene ese sensor registrado, no se guardó`);
      continue;
    }
    const s = sensores[0];
    // Fuera del rango del sensor se guarda igual, pero con valida = 0
    const valida = valor >= s.rango_min && valor <= s.rango_max;

    const [r] = await db.query(
      `INSERT INTO mediciones (id_sensor, seq, valor, fecha_medicion, diferido, valida)
       VALUES (?, ?, ?, ?, ?, ?)`, [s.id_sensor, msg.seq, valor, fecha, diferido, valida]);
    log(`   MySQL: ${msg.nodo} seq ${msg.seq}: ${s.id_sensor} = ${valor} guardado (id ${r.insertId})` +
        (valida ? '' : ' FUERA DE RANGO') + (diferido ? ' DIFERIDO' : ''));
  }
  await marcarEnLinea(msg.nodo);
}

// {"nodo":"nodo3","seq":16,"tipo":"apertura","fase":"fin","nivel":"ADVERTENCIA","v":38.5,"dur":74,"espera":0}
async function guardarEvento(msg) {
  const fecha = horaDeMedicion(msg);
  let inicio = fecha;
  let fin = null;
  let duracion = null;
  if (msg.fase === 'fin') {          // en los de fin, el inicio = fin - duración
    duracion = Number(msg.dur) || 0;
    fin = fecha;
    inicio = new Date(fecha.getTime() - duracion * 1000);
  }
  const [r] = await db.query(
    `INSERT INTO eventos (id_nodo, seq, tipo, fase, nivel, valor, inicio, fin, duracion_s, diferido)
     VALUES (?, ?, ?, ?, ?, ?, ?, ?, ?, ?)`,
    [msg.nodo, msg.seq, msg.tipo, msg.fase, msg.nivel, msg.v, inicio, fin, duracion, Number(msg.espera) > 60]);
  log(`   MySQL: ${msg.nodo} seq ${msg.seq}: evento ${msg.tipo} ${msg.fase} ${msg.nivel} guardado (id ${r.insertId})`);
  await marcarEnLinea(msg.nodo);
}

// {"nodo":"nodo1","est":"EN_LINEA","pend":3}
async function guardarEstado(msg) {
  await db.query('UPDATE nodos SET estado = ?, pendientes = ? WHERE id_nodo = ?',
    [msg.est, Number(msg.pend) || 0, msg.nodo]);
  log(`   MySQL: ${msg.nodo} estado = ${msg.est}, pendientes = ${msg.pend}`);
  await marcarEnLinea(msg.nodo);
}

// [CAMBIO ETAPA 4 - tablero] Lo que el tablero necesita saber y que no está en MySQL:
// el modo del ventilador (último comando) y el último color del semáforo.
const sistema = {
  modoVentilador: 'AUTO',     // se actualiza con el mensaje retenido de nodo1/comandos
  semaforo: null,             // verde / amarillo / rojo (lo calcula revisarRed)
  ultimaRevision: null
};

const cliente = mqtt.connect(cfg.mqttUrl, { clientId: `${cfg.prefijoEquipo}-backend` });

cliente.on('connect', () => {
  log(`Conectado al broker ${cfg.mqttUrl}`);
  cliente.subscribe([`${BASE}/+/datos`, `${BASE}/+/eventos`, `${BASE}/+/estado`,
    `${BASE}/nodo1/comandos`]);   // [CAMBIO ETAPA 4] para saber el modo del ventilador
});
cliente.on('error', (e) => log(`Error MQTT: ${e.message}`));

cliente.on('message', async (topico, payload) => {
  const texto = payload.toString();
  log(`MQTT <- ${topico} ${texto}`);

  // [CAMBIO ETAPA 4] Los comandos son texto simple (ON/OFF/AUTO), no JSON.
  // Como el comando va con retain, al arrancar el backend recibe el último.
  if (topico === `${BASE}/nodo1/comandos`) {
    if (['ON', 'OFF', 'AUTO'].includes(texto)) sistema.modoVentilador = texto;
    return;
  }

  // El tópico termina en .../nodoX/tipo
  const partes = topico.split('/');
  const nodoDelTopico = partes[partes.length - 2];
  const tipo = partes[partes.length - 1];

  let msg;
  try {
    msg = JSON.parse(texto);
  } catch (e) {
    log('   RECHAZADO: no es JSON');
    return;
  }
  if (msg.nodo !== nodoDelTopico) {
    log('   RECHAZADO: el "nodo" del mensaje no es el del tópico');
    return;
  }

  try {
    if (tipo === 'datos') await guardarDatos(msg);
    if (tipo === 'eventos') await guardarEvento(msg);
    if (tipo === 'estado') await guardarEstado(msg);
  } catch (e) {
    log(`   ERROR al guardar: ${e.message}`);
  }
});

// ---------------------------------------------------------------------
// 2. Revisión cada 30 s: nodos sin reportar y color del semáforo
// ---------------------------------------------------------------------
async function revisarRed() {
  // Un nodo que no manda nada en 2 intervalos + 60 s se marca sin conexión
  // (intervalo 60 s -> 3 min; con el modo ahorro, intervalo 300 s -> 11 min)
  const [r] = await db.query(
    `UPDATE nodos SET en_linea = 0, estado = 'SIN_CONEXION'
     WHERE en_linea = 1
       AND ultimo_mensaje < NOW() - INTERVAL (2 * intervalo_envio_s + 60) SECOND`);
  if (r.affectedRows > 0) log(`Revisión: ${r.affectedRows} nodo(s) dejaron de reportar`);

  // Alarmas que siguen abiertas: su último evento de ese tipo es un "inicio"
  const [abiertas] = await db.query(
    `SELECT e.id_nodo, e.tipo, e.nivel FROM eventos e
     WHERE e.fase = 'inicio' AND e.nivel IN ('CRITICA', 'ADVERTENCIA')
       AND e.inicio > NOW() - INTERVAL 1 DAY
       AND e.id_evento = (SELECT MAX(x.id_evento) FROM eventos x
                          WHERE x.id_nodo = e.id_nodo AND x.tipo = e.tipo)`);
  // Golpes de los últimos 10 minutos
  const [golpes] = await db.query(
    `SELECT id_nodo, tipo, nivel FROM eventos
     WHERE fase = 'puntual' AND inicio > NOW() - INTERVAL 10 MINUTE`);
  const [sinConexion] = await db.query(
    'SELECT id_nodo FROM nodos WHERE en_linea = 0 AND ultimo_mensaje IS NOT NULL');

  const alarmas = abiertas.concat(golpes);
  let color = 'verde';
  if (alarmas.some((a) => a.nivel === 'CRITICA')) {
    color = 'rojo';
  } else if (alarmas.length > 0 || sinConexion.length > 0) {
    color = 'amarillo';
  }
  // retain: el nodo5 recibe el último color aunque se conecte después
  cliente.publish(`${BASE}/estadoGeneral`, color, { retain: true });
  sistema.semaforo = color;                       // [CAMBIO ETAPA 4] para el tablero
  sistema.ultimaRevision = new Date().toLocaleString('es-MX');
  log(`Revisión: semáforo en ${color}`);
}

setInterval(() => {
  revisarRed().catch((e) => log(`ERROR en la revisión: ${e.message}`));
}, 30000);

// ---------------------------------------------------------------------
// 3. API HTTP
// ---------------------------------------------------------------------
const app = express();
app.use(express.json());

// Todas las rutas piden la llave en el encabezado x-api-key
app.use('/api', (req, res, next) => {
  if (req.get('x-api-key') === cfg.apiKey) return next();
  log(`HTTP ${req.method} ${req.originalUrl} RECHAZADO: falta x-api-key`);
  res.status(401).json({ error: 'x-api-key inválida o ausente' });
});

// Últimas mediciones: /api/mediciones?nodo=nodo1&limit=10
app.get('/api/mediciones', async (req, res) => {
  const nodo = req.query.nodo || '%';
  const limite = Number(req.query.limit) || 20;
  const [filas] = await db.query(
    `SELECT m.id_medicion, s.id_nodo, s.id_variable, m.seq, m.valor, v.unidad,
            m.fecha_medicion, m.fecha_recepcion, m.diferido, m.valida
     FROM mediciones m
     JOIN sensores s ON s.id_sensor = m.id_sensor
     JOIN variables v ON v.id_variable = s.id_variable
     WHERE s.id_nodo LIKE ?
     ORDER BY m.id_medicion DESC LIMIT ?`, [nodo, limite]);
  log(`HTTP GET ${req.originalUrl} -> ${filas.length} registros`);
  res.json(filas);
});

// Últimos eventos: /api/eventos?nodo=nodo3&limit=10
// [CAMBIO ETAPA 4] Filtro opcional por nivel: /api/eventos?nivel=ADVERTENCIA,CRITICA
app.get('/api/eventos', async (req, res) => {
  const nodo = req.query.nodo || '%';
  const limite = Number(req.query.limit) || 20;
  const niveles = req.query.nivel
    ? String(req.query.nivel).split(',')
    : ['INFORMATIVA', 'ADVERTENCIA', 'CRITICA'];
  const [filas] = await db.query(
    `SELECT * FROM eventos WHERE id_nodo LIKE ? AND nivel IN (?)
     ORDER BY id_evento DESC LIMIT ?`, [nodo, niveles, limite]);
  log(`HTTP GET ${req.originalUrl} -> ${filas.length} eventos`);
  res.json(filas);
});

// [CAMBIO ETAPA 4 - tablero] Último valor de cada sensor (consulta C1) con su límite
// y si está dentro o fuera. /api/ultimas
app.get('/api/ultimas', async (req, res) => {
  const [filas] = await db.query(
    `SELECT s.id_nodo, s.id_variable, v.nombre, m.valor, v.unidad,
            v.lim_min, v.lim_max, n.ubicacion, m.fecha_medicion,
            TIMESTAMPDIFF(SECOND, m.fecha_medicion, NOW()) AS seg_desde
     FROM mediciones m
     JOIN sensores  s ON s.id_sensor   = m.id_sensor
     JOIN variables v ON v.id_variable = s.id_variable
     JOIN nodos     n ON n.id_nodo     = s.id_nodo
     WHERE m.id_medicion = (SELECT MAX(m2.id_medicion) FROM mediciones m2
                            WHERE m2.id_sensor = m.id_sensor AND m2.valida = 1)
     ORDER BY s.id_nodo, s.id_variable`);
  for (const f of filas) {
    // Los límites solo aplican dentro de la hielera (el nodo4 mide el ambiente de afuera)
    let estado = 'OK';
    if (f.ubicacion === 'dentro' && f.lim_max !== null && f.valor > f.lim_max) estado = 'ALTO';
    if (f.ubicacion === 'dentro' && f.lim_min !== null && f.valor < f.lim_min) estado = 'BAJO';
    f.estado = estado;
  }
  log(`HTTP GET /api/ultimas -> ${filas.length} sensores`);
  res.json(filas);
});

// [CAMBIO ETAPA 4 - tablero] Serie de tiempo de una variable para las gráficas.
// /api/historial?variable=temp&horas=6   (máximo 48 h; solo lecturas válidas)
app.get('/api/historial', async (req, res) => {
  const variable = req.query.variable || 'temp';
  const horas = Math.min(Number(req.query.horas) || 6, 48);
  const [filas] = await db.query(
    `SELECT s.id_nodo AS nodo, m.fecha_medicion AS fecha, m.valor
     FROM mediciones m
     JOIN sensores s ON s.id_sensor = m.id_sensor
     WHERE s.id_variable = ? AND m.valida = 1
       AND m.fecha_medicion >= NOW() - INTERVAL ? HOUR
     ORDER BY m.fecha_medicion`, [variable, horas]);
  log(`HTTP GET ${req.originalUrl} -> ${filas.length} puntos`);
  res.json(filas);
});

// [CAMBIO ETAPA 4 - tablero] Los indicadores del caso de aplicación en un periodo.
// /api/indicadores?horas=24
// Regresa un objeto con: sistema (semáforo y ventilador), temperatura (I1), aperturas (I2),
// impactos (I3), orientacion (I4), energia_red (I5), luz y presencia (extra).
app.get('/api/indicadores', async (req, res) => {
  const horas = Math.min(Number(req.query.horas) || 24, 168);
  const desde = `NOW() - INTERVAL ${horas} HOUR`;   // horas ya es un número

  // I1. Tiempo en rango 2-8 °C por nodo de adentro. Cada medición = 1 min
  //     (los nodos 1 y 5 mandan una por minuto).
  const [temperatura] = await db.query(
    `SELECT s.id_nodo AS nodo,
            COUNT(*) AS minutos_medidos,
            SUM(m.valor BETWEEN v.lim_min AND v.lim_max) AS minutos_en_rango,
            SUM(m.valor > v.lim_max) AS minutos_arriba,
            SUM(m.valor < v.lim_min) AS minutos_abajo,
            ROUND(100 * SUM(m.valor BETWEEN v.lim_min AND v.lim_max) / COUNT(*), 1) AS porcentaje_en_rango,
            ROUND(MIN(m.valor), 1) AS minima, ROUND(MAX(m.valor), 1) AS maxima,
            ROUND(AVG(m.valor), 1) AS promedio
     FROM mediciones m
     JOIN sensores  s ON s.id_sensor   = m.id_sensor
     JOIN variables v ON v.id_variable = s.id_variable
     JOIN nodos     n ON n.id_nodo     = s.id_nodo
     WHERE s.id_variable = 'temp' AND n.ubicacion = 'dentro' AND m.valida = 1
       AND m.fecha_medicion >= ${desde}
     GROUP BY s.id_nodo ORDER BY s.id_nodo`);

  // Eventos de un tipo en el periodo: cuántos, cuánto duraron y si sigue abierto
  async function resumenEvento(tipo) {
    const [[r]] = await db.query(
      `SELECT COUNT(*) AS cantidad,
              COALESCE(SUM(duracion_s), 0) AS segundos_total,
              COALESCE(MAX(duracion_s), 0) AS mas_largo_s,
              COALESCE(SUM(nivel = 'ADVERTENCIA'), 0) AS advertencias,
              COALESCE(SUM(nivel = 'CRITICA'), 0) AS criticas
       FROM eventos
       WHERE tipo = ? AND fase IN ('fin', 'puntual') AND inicio >= ${desde}`, [tipo]);
    // Abierto ahora = el último evento de ese tipo es un "inicio"
    const [[ultimo]] = await db.query(
      'SELECT fase, inicio FROM eventos WHERE tipo = ? ORDER BY id_evento DESC LIMIT 1', [tipo]);
    r.abierto_ahora = ultimo !== undefined && ultimo.fase === 'inicio';
    r.abierto_desde = r.abierto_ahora ? ultimo.inicio : null;
    return r;
  }

  // I3. Impactos: leves (1-2 g, ADVERTENCIA), fuertes (> 2 g, CRITICA) y el más fuerte
  const [[impactos]] = await db.query(
    `SELECT COUNT(*) AS cantidad,
            COALESCE(SUM(nivel = 'ADVERTENCIA'), 0) AS leves,
            COALESCE(SUM(nivel = 'CRITICA'), 0) AS fuertes,
            ROUND(COALESCE(MAX(valor), 0), 2) AS max_g
     FROM eventos
     WHERE tipo = 'impacto' AND inicio >= ${desde}`);

  // I5. Energía y red: nodos en línea, cortes de conexión y último voltaje de batería
  const [nodos] = await db.query('SELECT id_nodo, en_linea FROM nodos ORDER BY id_nodo');
  const [baterias] = await db.query(
    `SELECT s.id_nodo AS nodo, m.valor AS volts, m.fecha_medicion AS fecha,
            m.valor < v.lim_min AS baja
     FROM mediciones m
     JOIN sensores  s ON s.id_sensor   = m.id_sensor
     JOIN variables v ON v.id_variable = s.id_variable
     WHERE s.id_variable = 'bat_v'
       AND m.id_medicion = (SELECT MAX(m2.id_medicion) FROM mediciones m2
                            WHERE m2.id_sensor = m.id_sensor)
     ORDER BY s.id_nodo`);
  const cortes = await resumenEvento('sin_conexion');

  const [[presencia]] = await db.query(
    `SELECT COUNT(*) AS cantidad FROM eventos
     WHERE tipo = 'presencia' AND fase = 'inicio' AND inicio >= ${desde}`);

  const [[estadoNodo1]] = await db.query("SELECT estado FROM nodos WHERE id_nodo = 'nodo1'");

  const respuesta = {
    periodo_horas: horas,
    sistema: {
      semaforo: sistema.semaforo,
      ultima_revision: sistema.ultimaRevision,
      modo_ventilador: sistema.modoVentilador,
      estado_nodo1: estadoNodo1 ? estadoNodo1.estado : null
    },
    temperatura,                                   // I1
    aperturas: await resumenEvento('apertura'),    // I2
    impactos,                                      // I3
    orientacion: await resumenEvento('orientacion'), // I4
    energia_red: {                                 // I5
      nodos_total: nodos.length,
      nodos_en_linea: nodos.filter((n) => n.en_linea).length,
      nodos_sin_conexion: nodos.filter((n) => !n.en_linea).map((n) => n.id_nodo),
      cortes_conexion: cortes.cantidad,
      segundos_sin_conexion: cortes.segundos_total,
      baterias
    },
    luz: await resumenEvento('luz'),               // extra
    presencia                                      // extra (sensor adicional)
  };
  log(`HTTP GET ${req.originalUrl} -> indicadores de ${horas} h`);
  res.json(respuesta);
});

// Estado de los 5 nodos
app.get('/api/nodos', async (req, res) => {
  const [filas] = await db.query(
    `SELECT id_nodo, funcion, estado, en_linea, ultimo_mensaje, pendientes,
            TIMESTAMPDIFF(SECOND, ultimo_mensaje, NOW()) AS seg_sin_reportar
     FROM nodos ORDER BY id_nodo`);
  log(`HTTP GET /api/nodos -> ${filas.length} nodos`);
  res.json(filas);
});

// Comando al ventilador: POST /api/comando con {"nodo":"nodo1","comando":"ON"}
app.post('/api/comando', (req, res) => {
  const nodo = req.body.nodo;
  const comando = req.body.comando;
  if (nodo !== 'nodo1' || !['ON', 'OFF', 'AUTO'].includes(comando)) {
    log('HTTP POST /api/comando RECHAZADO: datos inválidos');
    return res.status(400).json({ error: 'usar {"nodo":"nodo1","comando":"ON" | "OFF" | "AUTO"}' });
  }
  const topico = `${BASE}/${nodo}/comandos`;
  // retain: si el nodo1 se reconecta, vuelve a recibir el último comando
  cliente.publish(topico, comando, { retain: true });
  log(`HTTP POST /api/comando -> MQTT ${topico} ${comando}`);
  res.json({ ok: true, topico, comando });
});

// Si una consulta falla (por ejemplo, MySQL apagado), responde 500 en lugar de tumbar el programa
app.use((err, req, res, next) => {
  log(`ERROR en ${req.originalUrl}: ${err.message}`);
  res.status(500).json({ error: err.message });
});

app.listen(cfg.puertoHttp, () => log(`API escuchando en el puerto ${cfg.puertoHttp}`));
