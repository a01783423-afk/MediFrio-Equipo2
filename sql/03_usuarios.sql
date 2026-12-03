-- =====================================================================
-- MediFrío - Avance 3
-- 03_usuarios.sql : usuarios de MySQL
--   medifrio_api      -> lo usa el backend (único que escribe)
--   medifrio_lectura  -> solo lectura (Node-RED / dashboard, Etapa 4)
-- CAMBIEN las contraseñas y pongan las mismas en backend/config.js
-- =====================================================================

CREATE USER IF NOT EXISTS 'medifrio_api'@'localhost' IDENTIFIED BY 'CAMBIAR_CONTRASENA_API';
-- ALTER USER: si el usuario ya existía (por ejemplo, se corrió antes con otra
-- contraseña), esto le pone la contraseña de arriba. Tiene que ser igual a config.js
ALTER USER 'medifrio_api'@'localhost' IDENTIFIED BY 'CAMBIAR_CONTRASENA_API';
GRANT SELECT, INSERT, UPDATE ON medifrio.* TO 'medifrio_api'@'localhost';

CREATE USER IF NOT EXISTS 'medifrio_lectura'@'%' IDENTIFIED BY 'CAMBIAR_CONTRASENA_LECTURA';
ALTER USER 'medifrio_lectura'@'%' IDENTIFIED BY 'CAMBIAR_CONTRASENA_LECTURA';
GRANT SELECT ON medifrio.* TO 'medifrio_lectura'@'%';

FLUSH PRIVILEGES;
