# MediFrío – Tablero en Node-RED (Dashboard 2.0)

El tablero **no se conecta a MySQL**: le pide todo a la API del backend con el encabezado `x-api-key`.
Así se respeta la regla del proyecto: solo el backend toca la base.

```
Node-RED --HTTP (x-api-key)--> backend (Node.js) --SQL--> MySQL
Botones ON/OFF/AUTO --POST /api/comando--> backend --MQTT--> nodo1
```

Probado con Node-RED 5.0 y @flowfuse/node-red-dashboard 1.37 (sirve desde Node-RED 3).

---

## 1. Actualizar el backend (laptop de Diego)

1. Reemplazar `backend/index.js` por el de esta carpeta. **No tocar `config.js`**: ahí siguen la llave y el puerto 3307.
2. Parar el backend (Ctrl+C) y volver a correr `npm start`.
3. Probar en **cmd** (no en PowerShell), cambiando `LLAVE` por la de `config.js`:

```
curl -H "x-api-key: LLAVE" "http://localhost:3000/api/indicadores?horas=24"
curl -H "x-api-key: LLAVE" "http://localhost:3000/api/ultimas"
curl -H "x-api-key: LLAVE" "http://localhost:3000/api/historial?variable=temp&horas=1"
```

Las tres tienen que regresar JSON. Sin la llave tienen que regresar 401.

## 2. Instalar Node-RED y el Dashboard 2.0 (si no lo tienen)

```
npm install -g --unsafe-perm node-red
node-red
```

Abrir `http://localhost:1880`, ir a **Menú (☰) → Manage palette → Install**, buscar
`@flowfuse/node-red-dashboard` e instalarlo. Si ya tienen el dashboard viejo (`node-red-dashboard`),
se puede quedar instalado: el viejo usa `/ui` y el nuevo usa `/dashboard`.

## 3. Importar el flujo

1. **Menú → Import → select a file to import** → `medifrio_tablero_flows.json` → **Import**.
2. Doble clic en el nodo amarillo **Configuración** (arriba a la izquierda):
   - `apiUrl` = `http://localhost:3000` (si Node-RED corre en la misma laptop que el backend)
   - `apiKey` = la llave de `backend/config.js`
3. **Deploy**.
4. Abrir `http://localhost:1880/dashboard`. Hay 3 páginas en el menú de la izquierda.

## 4. Subir el nodo1 nuevo (Alonso)

`firmware/MediFrio_nodo1` cambió: ahora avisa por `nodo1/estado` cada vez que el ventilador
prende, apaga o entra en descanso. Sin este cambio, en modo AUTO el tablero no se entera de que
el ventilador prendió. Hay que compilarlo y subirlo en Arduino IDE (no se pudo compilar fuera del IDE).

---

## 5. Qué muestra cada página (sirve para la sección 6 del reporte)

| Página | Componente | Origen del dato | Actualización |
|---|---|---|---|
| Monitoreo | Semáforo, nodos en línea, tapa y orientación | `GET /api/indicadores?horas=1` (semáforo calculado por el backend) | cada 10 s (el backend recalcula el semáforo cada 30 s) |
| Monitoreo | 3 medidores de temperatura (nodo1, nodo5 adentro; nodo4 afuera) | `GET /api/ultimas` | cada 10 s |
| Monitoreo | Tabla de última lectura de cada sensor, con estado OK/ALTO/BAJO | `GET /api/ultimas` | cada 10 s |
| Monitoreo | Tabla de conectividad de los 5 nodos (en línea, último estado, tiempo sin reportar, mensajes en cola) | `GET /api/nodos` | cada 10 s |
| Monitoreo | Botones ON / OFF / AUTO y estado del ventilador | `POST /api/comando` / `GET /api/indicadores` | al presionar / cada 10 s |
| Monitoreo | Aviso emergente de alarma CRÍTICA nueva | `GET /api/eventos?nivel=CRITICA` | cada 10 s |
| Indicadores | I1 tiempo en 2–8 °C, I2 aperturas, I3 impactos, I4 orientación, I5 red y energía, extra luz y presencia | `GET /api/indicadores?horas=N` | cada 30 s o al cambiar el periodo |
| Indicadores | Tabla de I1 por nodo (minutos en rango, arriba, abajo, mín, máx, promedio) | `GET /api/indicadores?horas=N` | cada 30 s |
| Historial | 5 gráficas: temperatura, humedad, aceleración Z, distancia, luz | `GET /api/historial?variable=…&horas=N` | cada 60 s o al cambiar el periodo |
| Historial | Tabla de los últimos 30 eventos | `GET /api/eventos?limit=30` | cada 10 s |

### Los 5 indicadores

| # | Indicador | Cómo se calcula | Para qué sirve en la cadena de frío |
|---|---|---|---|
| I1 | % del tiempo dentro de 2–8 °C | Mediciones `temp` válidas de los nodos de adentro (1 y 5); cada una vale 1 min. Cuenta las que están en rango, arriba de 8 y abajo de 2 | Es la evidencia principal de que el medicamento no salió de su rango |
| I2 | Aperturas de la tapa | Eventos `apertura` de fin: cantidad, segundos abierta, la más larga y cuántas pasaron de 60 s | Cada apertura deja entrar calor; si fue larga, la temperatura puede subir |
| I3 | Impactos | Eventos `impacto`: leves (1–2 g), fuertes (> 2 g) y el más fuerte | Golpes fuertes pueden dañar frascos o el empaque |
| I4 | Orientación incorrecta | Eventos `orientacion` de fin: cantidad y segundos; si sigue mal orientada ahora | Algunos medicamentos no se deben voltear |
| I5 | Red y energía | Nodos en línea, cortes de red (`sin_conexion`) y su duración, último voltaje de batería de cada nodo con pilas | Un nodo sin red o sin batería deja de registrar evidencia |

Extra: exposiciones a luz (nodo3) y detecciones de presencia del PIR (nodo4, sensor adicional).

---

## 6. Rutas nuevas de la API (para la sección 4 del reporte)

Todas piden `x-api-key`. Sin la llave: **401**. Si MySQL está apagado: **500**. Las rutas de antes no cambiaron.

| Ruta | Parámetros | Regresa | La usa |
|---|---|---|---|
| `GET /api/ultimas` | — | Arreglo: última lectura válida de cada sensor con `id_nodo`, `id_variable`, `nombre`, `valor`, `unidad`, `lim_min`, `lim_max`, `ubicacion`, `fecha_medicion`, `seg_desde`, `estado` (OK/ALTO/BAJO) | Página Monitoreo |
| `GET /api/historial` | `variable` (temp, hum, acc_z, dist, luz, pres, bat_v; por defecto temp), `horas` (por defecto 6, máximo 48) | Arreglo de `{nodo, fecha, valor}` ordenado por fecha | Gráficas |
| `GET /api/indicadores` | `horas` (por defecto 24, máximo 168) | Objeto con `sistema` (semáforo, modo y estado del ventilador), `temperatura` (I1), `aperturas` (I2), `impactos` (I3), `orientacion` (I4), `energia_red` (I5), `luz`, `presencia` | Indicadores y Monitoreo |
| `GET /api/eventos` (cambio) | nuevo `nivel` opcional, por ejemplo `nivel=ADVERTENCIA,CRITICA` | Igual que antes, pero filtrado por nivel | Aviso de alarma |

---

## 7. Problemas comunes

| Síntoma | Causa | Qué hacer |
|---|---|---|
| Los nodos `¿Respuesta 200?` en rojo con "Error 401" | La llave del nodo Configuración no es la de `config.js` | Corregir la llave y hacer Deploy |
| Error `ECONNREFUSED` en el debug | El backend no está corriendo | `npm start` en la carpeta backend |
| Error 404 en `/api/indicadores` | Sigue corriendo el `index.js` viejo | Reemplazar `index.js` y reiniciar el backend |
| Las gráficas salen vacías | No hay datos en ese periodo | Elegir un periodo más largo o dejar los nodos mandando un rato |
| En AUTO el ventilador prende pero el tablero dice "apagado" | El nodo1 tiene el código viejo | Subir el nodo1 nuevo |
| El semáforo tarda en cambiar | El backend lo recalcula cada 30 s | Normal |

## 8. Antes de subir a GitHub

El nodo Configuración guarda la llave dentro del flujo. Antes de exportar el flujo para el repositorio,
cambiar `apiKey` por `PONER_AQUI_LA_LLAVE_DE_config.js`. La rúbrica pide no publicar llaves ni contraseñas.

## 9. Capturas para el reporte

La rúbrica no acepta un tablero con datos simulados. Las capturas se toman con los 5 nodos reales
mandando datos durante varias horas. Conviene capturar:
1. Monitoreo en verde.
2. Monitoreo en rojo (DHT11 fuera de la hielera), con el ventilador encendido.
3. El aviso de alarma.
4. Indicadores con 6 o 24 h.
5. Historial con una subida de temperatura y su regreso.
6. El flujo en el editor de Node-RED.
