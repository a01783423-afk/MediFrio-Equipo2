-- =====================================================================
-- MediFrío - Avance 3
-- 01_esquema.sql : crea la base medifrio y sus 5 tablas
-- Ejecutar en MySQL Workbench (o: mysql -u root -p < 01_esquema.sql)
-- OJO: si ya habían corrido una versión anterior de este script, primero
-- ejecuten  DROP DATABASE medifrio;  (borra todo) y luego este archivo.
-- =====================================================================

CREATE DATABASE IF NOT EXISTS medifrio
  CHARACTER SET utf8mb4 COLLATE utf8mb4_general_ci;
USE medifrio;

-- Catálogo: un renglón por nodo (su estado actual se va sobrescribiendo)
CREATE TABLE IF NOT EXISTS nodos (
  id_nodo            VARCHAR(10) PRIMARY KEY,
  funcion            VARCHAR(40) NOT NULL,
  ubicacion          ENUM('dentro','fuera') NOT NULL,
  intervalo_envio_s  SMALLINT NOT NULL,
  estado             VARCHAR(20) DEFAULT 'INICIALIZACION',
  en_linea           BOOLEAN DEFAULT FALSE,
  ultimo_mensaje     DATETIME NULL,
  pendientes         INT DEFAULT 0
);

-- Catálogo: variables que se miden, su unidad, rango físico y límites
CREATE TABLE IF NOT EXISTS variables (
  id_variable  VARCHAR(10) PRIMARY KEY,
  nombre       VARCHAR(40) NOT NULL,
  unidad       VARCHAR(10) NOT NULL,
  rango_min    FLOAT NOT NULL,      -- fuera del rango del sensor la lectura es inválida
  rango_max    FLOAT NOT NULL,
  lim_min      FLOAT NULL,          -- fuera de los límites hay alarma
  lim_max      FLOAT NULL
);

-- Catálogo: qué sensor está en qué nodo y qué variable mide
CREATE TABLE IF NOT EXISTS sensores (
  id_sensor    VARCHAR(12) PRIMARY KEY,
  id_nodo      VARCHAR(10) NOT NULL,
  id_variable  VARCHAR(10) NOT NULL,
  modelo       VARCHAR(30) NOT NULL,
  interfaz     VARCHAR(20) NOT NULL,
  pin          VARCHAR(10),
  FOREIGN KEY (id_nodo) REFERENCES nodos(id_nodo),
  FOREIGN KEY (id_variable) REFERENCES variables(id_variable)
);

-- Historial: una fila por variable cada vez que un nodo manda datos
CREATE TABLE IF NOT EXISTS mediciones (
  id_medicion      BIGINT AUTO_INCREMENT PRIMARY KEY,
  id_sensor        VARCHAR(12) NOT NULL,
  seq              INT NOT NULL,              -- número de mensaje del nodo
  valor            FLOAT NOT NULL,
  fecha_medicion   DATETIME NOT NULL,
  fecha_recepcion  DATETIME NOT NULL DEFAULT CURRENT_TIMESTAMP,
  diferido         BOOLEAN NOT NULL DEFAULT FALSE,   -- llegó tarde (esperó en la cola del nodo)
  valida           BOOLEAN NOT NULL DEFAULT TRUE,    -- dentro del rango del sensor
  FOREIGN KEY (id_sensor) REFERENCES sensores(id_sensor)
);

-- Historial: alarmas, aperturas, golpes, presencia, pérdidas de conexión
CREATE TABLE IF NOT EXISTS eventos (
  id_evento        BIGINT AUTO_INCREMENT PRIMARY KEY,
  id_nodo          VARCHAR(10) NOT NULL,
  seq              INT NULL,
  tipo             VARCHAR(20) NOT NULL,
  fase             ENUM('inicio','fin','puntual') NOT NULL,
  nivel            ENUM('INFORMATIVA','ADVERTENCIA','CRITICA') NOT NULL,
  valor            FLOAT NULL,
  inicio           DATETIME NOT NULL,
  fin              DATETIME NULL,
  duracion_s       INT NULL,
  fecha_recepcion  DATETIME NOT NULL DEFAULT CURRENT_TIMESTAMP,
  diferido         BOOLEAN NOT NULL DEFAULT FALSE,
  FOREIGN KEY (id_nodo) REFERENCES nodos(id_nodo)
);
