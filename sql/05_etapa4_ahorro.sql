-- Etapa 4: el modo ahorro de los nodos 2 y 4 prende el Wi-Fi cada minuto, así que el intervalo se queda en 60 s.
-- El backend marca un nodo sin conexión si no manda nada en (2 x intervalo_envio_s + 60) s, o sea 3 min.
-- Si antes se corrió con 300 s, esto lo regresa a 60.
USE medifrio;
UPDATE nodos SET intervalo_envio_s = 60 WHERE id_nodo IN ('nodo1', 'nodo2', 'nodo3', 'nodo4', 'nodo5');
SELECT id_nodo, intervalo_envio_s FROM nodos;
