// MediFrío - configuración del backend
// 1) Copiar este archivo como config.js   2) Poner la contraseña real de MySQL
// config.js no se sube a GitHub porque lleva las contraseñas reales
module.exports = {
  puertoHttp: 3000,
  apiKey: 'PONER_UNA_LLAVE',         // la misma llave que se manda en x-api-key y que va en Node-RED (nodo Configuración)

  db: {                             // usuario creado en sql/03_usuarios.sql
    host: 'localhost',
    port: 3306,                     // el mismo "Port" que muestra Workbench en su conexión (a veces 3307)
    user: 'medifrio_api',
    password: 'CAMBIAR_CONTRASENA_API',
    database: 'medifrio'
  },

  mqttUrl: 'mqtt://broker.hivemq.com:1883',   // broker público de clase
  prefijoEquipo: 'TC1004BEquipo2'              // igual que BASE en los 5 sketches
};
