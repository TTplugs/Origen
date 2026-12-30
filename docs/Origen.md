# Origen · R1 para S2400

Reducción de frecuencia de muestreo con reloj fraccionario e interpolación en el instante de captura.

[Compilación e instalación](../README.md) · [Mediciones R1](Origen-resultados.txt)

## Prueba de escucha

1. Desactiva SatOn, MovOn y ChoOn y pon Noise a cero. Prueba Rate con 44100, 32000 y 12000 Hz sobre una caja con platos o una voz con eses. La tasa indicada es la de captura interna. La salida sigue a la frecuencia de la tarjeta.
2. Con Rate a 12000, compara FMode en PRE (0), POST (1) y BOTH (2). PRE filtra antes de capturar. POST deja entrar los agudos y filtra tras la retención, por lo que oirás más frecuencias reflejadas. BOTH aplica los dos filtros.
3. Barre Rate alrededor de 32000. El cambio debe ser continuo. A tasas muy bajas se conserva la retención digital. El filtro de 64 coeficientes tiene una transición finita y no elimina todas las imágenes.
4. Vuelve a 44100 y activa ChoOn. Prueba ChoAmt a 0,5 y 1 con una nota sostenida. Compara ChoMod Slow (0) y Fast (1) en estéreo y en mono. Activa y desactiva ChoOn para escuchar la transición.

## Mandos

| Página | A | B | C | D |
|---|---|---|---|---|
| 1 | Rate | FMode | SatOn | SatAmt |
| 2 | SatMod | Tape | TapeOn | Noise |
| 3 | NPos | MovOn | MovAmt | MovMod |
| 4 | ChoOn | ChoAmt | ChoMod | — |

## Diseño y pruebas

Los 15 mandos, sus índices y los TTL se conservan. Un reloj fraccionario interpola la señal en el instante de captura y mantiene el valor hasta la muestra siguiente. Los dos filtros comparten coeficientes, con historiales independientes. Se preparan 257 respuestas Kaiser al crear la instancia y se interpolan durante los cambios de Rate. El chorus conserva su reloj y sus búferes con el efecto desactivado. El centro pasa a 8 ms con excursiones de 5 y 7 ms y transición suavizada.

Se obtuvieron dos binarios ARM64 idénticos. En QEMU a 48 kHz con PRE y entrada pseudoaleatoria se contaron los cambios de muestra en un segundo estabilizado. Coincidieron con 44, 12000, 31999, 32000, 32001 y 44100 Hz. Se comprobó también el cambio de 44100 a 12000 y el caso de 44100 con anfitrión a 44,1 kHz. El barrido completo produjo audio finito. A 48 kHz el procesado en el mismo búfer coincidió con el separado.

Para una senoide de 9 kHz de amplitud 0,1 con Rate a 12 kHz, la componente reflejada de 3 kHz midió −114,33 dBFS en PRE, −26,88 en POST y −120,35 en BOTH. Es una medición de esa componente concreta.

En Fast a máxima mezcla se compararon dos copias instrumentadas con cuatro tonos y ventanas de 20 ms. A 48 kHz las peores pérdidas de potencia mono respecto a la media estéreo fueron 3,34 dB en cuadratura y 4,36 dB con modulación opuesta. A 44,1 kHz fueron 3,36 y 4,37 dB. Se eligió cuadratura por el mejor mínimo. En ambas variantes se registraron cero lecturas en los límites y una variación máxima del retardo izquierdo de 0,03623 muestras por muestra. También se verificaron fallo de reserva, liberación y reintento.

Los registros de [el registro de medidas](Origen-resultados.txt) incluyen las mediciones del plugin y las comprobaciones instrumentadas aparte. Falta validar en la tarjeta la escucha, el panel y el consumo de CPU. No se ha calibrado el chorus con un Juno físico.

Código base [TTplugs/Origen](https://github.com/TTplugs/Origen/tree/a71d8f2e25efbde2ac1380a846750981cec63e81).
