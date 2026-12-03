-- [CAMBIO ETAPA 4] Correr en Workbench cuando los nodos 2, 3 y 4 tengan AHORRO_WIFI = true.
-- El backend marca un nodo sin conexión si no manda nada en (2 x intervalo_envio_s + 60) s.
-- Con 300 s el límite queda en 11 min para esos 3 nodos; los nodos 1 y 5 siguen en 3 min.
USE medifrio;
UPDATE nodos SET intervalo_envio_s = 300 WHERE id_nodo IN ('nodo2', 'nodo3', 'nodo4');
SELECT id_nodo, intervalo_envio_s FROM nodos;

-- Para regresar (por ejemplo, para las pruebas P07 y P10 con AHORRO_WIFI = false):
-- UPDATE nodos SET intervalo_envio_s = 60;
