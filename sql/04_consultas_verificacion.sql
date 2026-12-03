-- =====================================================================
-- MediFrío - Avance 3
-- 04_consultas_verificacion.sql : consultas para sacar evidencias
-- Correr una por una en Workbench y tomar captura del resultado.
-- =====================================================================
USE medifrio;

-- V-A. Últimos 10 registros guardados (comparar contra el monitor serie)
SELECT m.id_medicion, s.id_nodo, s.id_variable, m.seq, m.valor, v.unidad,
       m.fecha_medicion, m.fecha_recepcion, m.diferido, m.valida
FROM mediciones m
JOIN sensores  s ON s.id_sensor   = m.id_sensor
JOIN variables v ON v.id_variable = s.id_variable
ORDER BY m.id_medicion DESC
LIMIT 10;

-- V-B. Buscar un registro por nodo y seq (el seq se copia del monitor serie)
SELECT s.id_nodo, s.id_variable, m.seq, m.valor, v.unidad, m.fecha_medicion
FROM mediciones m
JOIN sensores  s ON s.id_sensor   = m.id_sensor
JOIN variables v ON v.id_variable = s.id_variable
WHERE s.id_nodo = 'nodo1' AND m.seq = 15        -- <- cambiar nodo y seq
ORDER BY m.id_medicion DESC;

-- V-C. Cuántos registros tiene cada nodo y cuándo llegó el último
SELECT s.id_nodo, COUNT(*) AS filas, MAX(m.fecha_recepcion) AS ultimo
FROM mediciones m
JOIN sensores s ON s.id_sensor = m.id_sensor
GROUP BY s.id_nodo
ORDER BY s.id_nodo;

-- V-D. Últimos eventos (alarmas, aperturas, golpes, pérdidas de conexión)
SELECT id_evento, id_nodo, seq, tipo, fase, nivel, valor,
       inicio, fin, duracion_s, diferido
FROM eventos
ORDER BY id_evento DESC
LIMIT 20;

-- V-E. Estado de conexión de los nodos
SELECT id_nodo, estado, en_linea, ultimo_mensaje, pendientes,
       TIMESTAMPDIFF(SECOND, ultimo_mensaje, NOW()) AS seg_sin_reportar
FROM nodos
ORDER BY id_nodo;

-- V-F. Prueba sin internet: registros que llegaron tarde (diferido = 1)
SELECT s.id_nodo, s.id_variable, m.seq, m.valor,
       m.fecha_medicion, m.fecha_recepcion,
       TIMESTAMPDIFF(SECOND, m.fecha_medicion, m.fecha_recepcion) AS retraso_s
FROM mediciones m
JOIN sensores s ON s.id_sensor = m.id_sensor
WHERE m.diferido = 1
ORDER BY m.id_medicion DESC
LIMIT 30;

-- V-H. Lecturas fuera del rango del sensor (valida = 0)
SELECT s.id_nodo, s.id_variable, m.seq, m.valor, m.fecha_medicion
FROM mediciones m
JOIN sensores s ON s.id_sensor = m.id_sensor
WHERE m.valida = 0
ORDER BY m.id_medicion DESC
LIMIT 20;

-- =====================================================================
-- Consultas de los indicadores (Etapa 2). Para el Avance 3 basta con
-- mostrar que regresan datos reales; el dashboard se arma en la Etapa 4.
-- =====================================================================

-- C1. Última medición de cada sensor
SELECT s.id_nodo, s.id_variable, m.valor, v.unidad, m.fecha_medicion
FROM mediciones m
JOIN sensores  s ON s.id_sensor   = m.id_sensor
JOIN variables v ON v.id_variable = s.id_variable
WHERE m.id_medicion = (SELECT MAX(m2.id_medicion)
                       FROM mediciones m2
                       WHERE m2.id_sensor = m.id_sensor)
ORDER BY s.id_nodo, s.id_variable;

-- C4. Minutos fuera de 2-8 °C por nodo (indicador 1) - hoy
--     Cada fila de temperatura vale un minuto (un mensaje por minuto)
SELECT s.id_nodo,
       SUM(m.valor > v.lim_max) AS min_arriba,
       SUM(m.valor < v.lim_min) AS min_abajo
FROM mediciones m
JOIN sensores  s ON s.id_sensor   = m.id_sensor
JOIN variables v ON v.id_variable = s.id_variable
JOIN nodos     n ON n.id_nodo     = s.id_nodo
WHERE s.id_variable = 'temp' AND n.ubicacion = 'dentro' AND m.valida = 1
  AND m.fecha_medicion >= CURDATE()
GROUP BY s.id_nodo;

-- C7. Resumen de aperturas, golpes y orientación (indicadores 2, 3 y 4) - hoy
SELECT tipo, nivel, COUNT(*) AS cantidad, COALESCE(SUM(duracion_s), 0) AS segundos
FROM eventos
WHERE tipo IN ('apertura', 'impacto', 'orientacion')
  AND fase IN ('fin', 'puntual')
  AND inicio >= CURDATE()
GROUP BY tipo, nivel
ORDER BY tipo, nivel;

-- C8. Nodos con batería baja (indicador 5)
SELECT s.id_nodo, m.valor AS volts, m.fecha_medicion
FROM mediciones m
JOIN sensores  s ON s.id_sensor   = m.id_sensor
JOIN variables v ON v.id_variable = s.id_variable
WHERE s.id_variable = 'bat_v'
  AND m.id_medicion = (SELECT MAX(m2.id_medicion)
                       FROM mediciones m2
                       WHERE m2.id_sensor = m.id_sensor)
  AND m.valor < v.lim_min;
