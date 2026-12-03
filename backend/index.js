// MediFrío - backend
// Recibe lo que mandan los nodos por MQTT y lo guarda en MySQL (es lo único que escribe en la base).
// Cada 30 s revisa qué nodos no han reportado y manda el color del semáforo al nodo5.
// También tiene la API que usa Node-RED (todas las rutas piden x-api-key).
const express = require('express');
const mqtt = require('mqtt');
const mysql = require('mysql2/promise');
const cfg = require('./config');

const BASE = `${cfg.prefijoEquipo}/cadenaFrio`;

const VARIABLES = ['temp', 'hum', 'acc_z', 'dist', 'luz', 'pres', 'bat_v'];

// dateStrings para que las fechas salgan como texto y decimalNumbers para que SUM() regrese número
const db = mysql.createPool({ ...cfg.db, dateStrings: true, decimalNumbers: true });

function log(texto) {
  console.log(`[${new Date().toLocaleString('es-MX')}] ${texto}`);
}

// ---- 1. Mensajes de los nodos -> MySQL ----

// si el mensaje esperó en la cola del nodo, se le resta "espera" a la hora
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
  const diferido = Number(msg.espera) > 60;
  for (const variable of VARIABLES) {
    if (msg[variable] === undefined) continue;
    const valor = Number(msg[variable]);

    const [sensores] = await db.query(
      `SELECT s.id_sensor, v.rango_min, v.rango_max
       FROM sensores s JOIN variables v ON v.id_variable = s.id_variable
       WHERE s.id_nodo = ? AND s.id_variable = ?`, [msg.nodo, variable]);
    if (sensores.length === 0) {
      log(`   ${variable}: ${msg.nodo} no tiene ese sensor registrado, no se guardó`);
      continue;
    }
    const s = sensores[0];
    // fuera del rango del sensor se guarda con valida = 0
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
  if (msg.fase === 'fin') {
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

// esto no está en MySQL, se guarda aquí para el tablero
const sistema = {
  modoVentilador: 'AUTO',
  semaforo: null,
  ultimaRevision: null
};

const cliente = mqtt.connect(cfg.mqttUrl, { clientId: `${cfg.prefijoEquipo}-backend` });

cliente.on('connect', () => {
  log(`Conectado al broker ${cfg.mqttUrl}`);
  cliente.subscribe([`${BASE}/+/datos`, `${BASE}/+/eventos`, `${BASE}/+/estado`,
    `${BASE}/nodo1/comandos`]);
});
cliente.on('error', (e) => log(`Error MQTT: ${e.message}`));

cliente.on('message', async (topico, payload) => {
  const texto = payload.toString();
  log(`MQTT <- ${topico} ${texto}`);

  // los comandos llegan como texto (ON/OFF/AUTO) y con retain
  if (topico === `${BASE}/nodo1/comandos`) {
    if (['ON', 'OFF', 'AUTO'].includes(texto)) sistema.modoVentilador = texto;
    return;
  }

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

// ---- 2. Revisión cada 30 s ----
async function revisarRed() {
  // sin conexión = no mandó nada en 2 intervalos + 60 s (3 min, o 11 min con modo ahorro)
  const [r] = await db.query(
    `UPDATE nodos SET en_linea = 0, estado = 'SIN_CONEXION'
     WHERE en_linea = 1
       AND ultimo_mensaje < NOW() - INTERVAL (2 * intervalo_envio_s + 60) SECOND`);
  if (r.affectedRows > 0) log(`Revisión: ${r.affectedRows} nodo(s) dejaron de reportar`);

  const [abiertas] = await db.query(
    `SELECT e.id_nodo, e.tipo, e.nivel FROM eventos e
     WHERE e.fase = 'inicio' AND e.nivel IN ('CRITICA', 'ADVERTENCIA')
       AND e.inicio > NOW() - INTERVAL 1 DAY
       AND e.id_evento = (SELECT MAX(x.id_evento) FROM eventos x
                          WHERE x.id_nodo = e.id_nodo AND x.tipo = e.tipo)`);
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
  cliente.publish(`${BASE}/estadoGeneral`, color, { retain: true });
  sistema.semaforo = color;
  sistema.ultimaRevision = new Date().toLocaleString('es-MX');
  log(`Revisión: semáforo en ${color}`);
}

setInterval(() => {
  revisarRed().catch((e) => log(`ERROR en la revisión: ${e.message}`));
}, 30000);

// ---- 3. API HTTP ----
const app = express();
app.use(express.json());

app.use('/api', (req, res, next) => {
  if (req.get('x-api-key') === cfg.apiKey) return next();
  log(`HTTP ${req.method} ${req.originalUrl} RECHAZADO: falta x-api-key`);
  res.status(401).json({ error: 'x-api-key inválida o ausente' });
});

// GET /api/mediciones?nodo=nodo1&limit=10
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

// GET /api/eventos?nodo=nodo3&limit=10 (opcional: &nivel=CRITICA)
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

// GET /api/ultimas: último valor de cada sensor y si está OK, ALTO o BAJO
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
    // el nodo4 está afuera, ahí no aplican los límites
    let estado = 'OK';
    if (f.ubicacion === 'dentro' && f.lim_max !== null && f.valor > f.lim_max) estado = 'ALTO';
    if (f.ubicacion === 'dentro' && f.lim_min !== null && f.valor < f.lim_min) estado = 'BAJO';
    f.estado = estado;
  }
  log(`HTTP GET /api/ultimas -> ${filas.length} sensores`);
  res.json(filas);
});

// GET /api/historial?variable=temp&horas=6 (para las gráficas)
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

// GET /api/indicadores?horas=24: los 5 indicadores
app.get('/api/indicadores', async (req, res) => {
  const horas = Math.min(Number(req.query.horas) || 24, 168);
  const desde = `NOW() - INTERVAL ${horas} HOUR`;

  // I1: cada medición de temperatura cuenta como 1 min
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

  async function resumenEvento(tipo) {
    const [[r]] = await db.query(
      `SELECT COUNT(*) AS cantidad,
              COALESCE(SUM(duracion_s), 0) AS segundos_total,
              COALESCE(MAX(duracion_s), 0) AS mas_largo_s,
              COALESCE(SUM(nivel = 'ADVERTENCIA'), 0) AS advertencias,
              COALESCE(SUM(nivel = 'CRITICA'), 0) AS criticas
       FROM eventos
       WHERE tipo = ? AND fase IN ('fin', 'puntual') AND inicio >= ${desde}`, [tipo]);
    const [[ultimo]] = await db.query(
      'SELECT fase, inicio FROM eventos WHERE tipo = ? ORDER BY id_evento DESC LIMIT 1', [tipo]);
    r.abierto_ahora = ultimo !== undefined && ultimo.fase === 'inicio';
    r.abierto_desde = r.abierto_ahora ? ultimo.inicio : null;
    return r;
  }

  // I3: golpes leves (1-2 g) y fuertes (más de 2 g)
  const [[impactos]] = await db.query(
    `SELECT COUNT(*) AS cantidad,
            COALESCE(SUM(nivel = 'ADVERTENCIA'), 0) AS leves,
            COALESCE(SUM(nivel = 'CRITICA'), 0) AS fuertes,
            ROUND(COALESCE(MAX(valor), 0), 2) AS max_g
     FROM eventos
     WHERE tipo = 'impacto' AND inicio >= ${desde}`);

  // I5: nodos en línea, cortes de red y batería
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

// GET /api/nodos
app.get('/api/nodos', async (req, res) => {
  const [filas] = await db.query(
    `SELECT id_nodo, funcion, estado, en_linea, ultimo_mensaje, pendientes,
            TIMESTAMPDIFF(SECOND, ultimo_mensaje, NOW()) AS seg_sin_reportar
     FROM nodos ORDER BY id_nodo`);
  log(`HTTP GET /api/nodos -> ${filas.length} nodos`);
  res.json(filas);
});

// POST /api/comando {"nodo":"nodo1","comando":"ON"}
app.post('/api/comando', (req, res) => {
  const nodo = req.body.nodo;
  const comando = req.body.comando;
  if (nodo !== 'nodo1' || !['ON', 'OFF', 'AUTO'].includes(comando)) {
    log('HTTP POST /api/comando RECHAZADO: datos inválidos');
    return res.status(400).json({ error: 'usar {"nodo":"nodo1","comando":"ON" | "OFF" | "AUTO"}' });
  }
  const topico = `${BASE}/${nodo}/comandos`;
  cliente.publish(topico, comando, { retain: true });
  log(`HTTP POST /api/comando -> MQTT ${topico} ${comando}`);
  res.json({ ok: true, topico, comando });
});

// si falla MySQL regresa 500 y el programa sigue
app.use((err, req, res, next) => {
  log(`ERROR en ${req.originalUrl}: ${err.message}`);
  res.status(500).json({ error: err.message });
});

app.listen(cfg.puertoHttp, () => log(`API escuchando en el puerto ${cfg.puertoHttp}`));
