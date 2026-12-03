-- =====================================================================
-- MediFrío - Avance 3
-- 02_catalogos.sql : carga nodos, variables y sensores
-- Se puede correr varias veces (actualiza en lugar de duplicar).
-- =====================================================================
USE medifrio;

INSERT INTO nodos (id_nodo, funcion, ubicacion, intervalo_envio_s) VALUES
 ('nodo1', 'Control térmico',                         'dentro', 60),
 ('nodo2', 'Golpes y orientación',                    'dentro', 60),
 ('nodo3', 'Apertura y luz',                          'dentro', 60),
 ('nodo4', 'Presencia y ambiente exterior',           'fuera',  60),
 ('nodo5', 'Segundo punto de temperatura y semáforo', 'dentro', 60)
ON DUPLICATE KEY UPDATE funcion = VALUES(funcion), ubicacion = VALUES(ubicacion),
  intervalo_envio_s = VALUES(intervalo_envio_s);

-- Si activan AHORRO_WIFI = true en los nodos 2, 3 y 4, corran esta línea para que
-- el backend espere 11 min (y no 3) antes de marcarlos sin conexión:
-- UPDATE nodos SET intervalo_envio_s = 300 WHERE id_nodo IN ('nodo2','nodo3','nodo4');
-- Para regresar:  UPDATE nodos SET intervalo_envio_s = 60;

-- rango_min / rango_max = rango físico del sensor (fuera de él la lectura es inválida)
-- lim_min / lim_max     = límites de la aplicación (fuera de ellos hay alarma)
INSERT INTO variables (id_variable, nombre, unidad, rango_min, rango_max, lim_min, lim_max) VALUES
 ('temp',  'Temperatura',          '°C',  0,    50,   2,    8),
 ('hum',   'Humedad relativa',     '%',   5,    95,   NULL, 80),
 ('acc_z', 'Aceleración eje Z',    'g',  -3,    3,    0.7,  NULL),
 ('dist',  'Distancia a la tapa',  'cm',  2,    400,  NULL, NULL),
 ('luz',   'Nivel de luz',         'adc', 0,    1023, NULL, NULL),
 ('pres',  'Presencia',            '0/1', 0,    1,    NULL, NULL),
 ('bat_v', 'Voltaje de batería',   'V',   0,    8.5,  4.8,  NULL)
ON DUPLICATE KEY UPDATE nombre = VALUES(nombre), unidad = VALUES(unidad),
  rango_min = VALUES(rango_min), rango_max = VALUES(rango_max),
  lim_min = VALUES(lim_min), lim_max = VALUES(lim_max);

INSERT INTO sensores (id_sensor, id_nodo, id_variable, modelo, interfaz, pin) VALUES
 ('N1_temp', 'nodo1', 'temp',  'DHT11',            '1 cable', 'D5'),
 ('N1_hum',  'nodo1', 'hum',   'DHT11',            '1 cable', 'D5'),
 ('N1_batv', 'nodo1', 'bat_v', 'Divisor 20k/10k',  'ADC',     'A0'),   -- [CAMBIO ETAPA 4] 3 de 10 kOhm
 ('N2_accz', 'nodo2', 'acc_z', 'ADXL335 (HW-013)', 'ADC',     'A0'),
 ('N3_dist', 'nodo3', 'dist',  'HC-SR04',          'Pulsos',  'D6/D7'),
 ('N3_luz',  'nodo3', 'luz',   'Fotorresistencia', 'ADC',     'A0'),
 ('N4_temp', 'nodo4', 'temp',  'DHT11',            '1 cable', 'D5'),
 ('N4_hum',  'nodo4', 'hum',   'DHT11',            '1 cable', 'D5'),
 ('N4_pres', 'nodo4', 'pres',  'PIR HC-SR501',     'GPIO',    'D6'),
 ('N4_batv', 'nodo4', 'bat_v', 'Divisor 2k/1k',    'ADC',     'A0'),
 ('N5_temp', 'nodo5', 'temp',  'DHT11',            '1 cable', 'D5'),
 ('N5_hum',  'nodo5', 'hum',   'DHT11',            '1 cable', 'D5'),
 ('N5_batv', 'nodo5', 'bat_v', 'Divisor 2k/1k',    'ADC',     'A0')
ON DUPLICATE KEY UPDATE modelo = VALUES(modelo), interfaz = VALUES(interfaz), pin = VALUES(pin);
