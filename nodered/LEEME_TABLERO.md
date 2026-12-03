# Tablero en Node-RED

El tablero no se conecta a MySQL, le pide los datos a la API del backend (con el encabezado x-api-key).
Lo probamos con Node-RED 5.0 y Dashboard 2.0 (@flowfuse/node-red-dashboard 1.37).

## Instalar

```
npm install -g --unsafe-perm node-red
node-red
```

Abrir http://localhost:1880, ir a Menú > Manage palette > Install y poner @flowfuse/node-red-dashboard.

## Importar el flujo

1. Menú > Import > medifrio_tablero_flows.json > Import.
2. Abrir el nodo "Configuración" y poner apiUrl (http://localhost:3000 si el backend está en la misma compu) y apiKey (la misma de backend/config.js).
3. Deploy y abrir http://localhost:1880/dashboard

El backend tiene que estar corriendo antes (npm start en la carpeta backend).

## Páginas

- Monitoreo: semáforo, nodos en línea, temperaturas, última lectura de cada sensor, conexión de los nodos, botones ON/OFF/AUTO del ventilador y aviso cuando sale una alarma crítica. Se actualiza cada 10 s.
- Indicadores: los 5 indicadores (tiempo en 2-8 °C, aperturas, impactos, orientación, red y batería) más luz y presencia. Se puede elegir el periodo.
- Historial: gráficas de temperatura, humedad, aceleración Z, distancia y luz, y tabla de los últimos eventos.

## Si algo falla

- Error 401: la apiKey del nodo Configuración no es la de config.js.
- ECONNREFUSED: el backend no está prendido.
- Gráficas vacías: no hay datos en ese periodo, elegir uno más largo.
- En AUTO el ventilador prende pero el tablero dice apagado: el nodo1 tiene el código viejo.
