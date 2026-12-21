# Control térmico del agua con ESP32 y ThingsBoard

**Sistemas Basados en Computador · Grado en Ingeniería de Computadores**

ETS de Ingeniería de Sistemas Informáticos · Universidad Politécnica de Madrid · Curso 2026-2027

**[Descargar el vídeo de la demostración](https://github.com/weiyinzhangupm-hue/sbc-control-termico-esp32/releases/download/defensa-cit41-09/Defensa-CIT41-09.mp4)** · Español · 3 min 19 s · MP4 · 1080p · 169 MB

[Memoria técnica](docs/memoria.pdf) · [Esquema eléctrico](docs/esquema-electrico.pdf) · [Guion](docs/guion.md) · [Subtítulos](docs/defensa.srt) · [Firmware](firmware/) · [Panel de ThingsBoard](thingsboard/) · [Registro del ensayo](docs/datos/registro-thingsboard.csv)

## 1. Grupo CIT41-09

**SBC · Convocatoria ordinaria · Diciembre de 2026**

- WeiYin Zhang
- KuangCheng Wu
- Felipe Álvarez Garrote
- Borja Yagüe Lozoya

El prototipo utiliza el firmware `0.8.1-gpio19`.

## 2. Objetivo del proyecto

Queríamos enfriar y calentar el agua de un mismo circuito sin cambiar las tuberías. Para pasar de un modo al otro invertimos la polaridad del módulo Peltier. El agua circula siempre en el mismo sentido.

Cuando se activa la alarma de temperatura del aire, recibimos un aviso por Telegram con un enlace al panel de ThingsBoard. Desde el móvil podemos consultar las medidas, elegir el modo y dar la orden de marcha. El ESP32 decide si puede arrancar, secuencia la bomba y el módulo y detiene el equipo si baja el nivel. La [memoria](docs/memoria.pdf) compara la respuesta del equipo ante una parada normal y una por falta de agua.

## 3. Prototipo final

![Banco con el ESP32 y los relés a la izquierda, bloque con ventilador en el centro y caja de ensayo a la derecha](docs/img/prototipo.jpg)

La bomba sumergible impulsa el agua desde el depósito hasta el bloque metálico. El tubo transparente la devuelve al depósito. Una cara del módulo está en contacto con el bloque y la otra intercambia calor con el aire mediante un disipador y un ventilador.

Para el ensayo colocamos el tubo y el SEN62 en la caja de la derecha, llena de agua hasta la mitad. La sonda sumergida mide la temperatura del agua. El SEN62 registra la temperatura y la humedad del aire por encima de la superficie.

## 4. Lista de componentes

| Componente | Referencia o tipo | Cantidad | Función |
|---|---|---:|---|
| Placa de desarrollo | Espressif ESP32, flash de 4 MB | 1 | Adquisición, control local y Wi-Fi |
| Sensor ambiental | [Sensirion SEN62](https://sensirion.com/products/catalog/SEN62) | 1 | Temperatura y humedad relativa del aire |
| Sonda sumergible | 1-Wire, compatible con [DS18B20](https://www.analog.com/en/products/ds18b20.html) | 1 | Temperatura del agua |
| Interruptor de flotador | Contacto con divisor resistivo | 1 | Detección de nivel bajo |
| Bomba sumergible | 5 V CC | 1 | Circulación de agua |
| Módulo termoeléctrico | Peltier, alimentación de 12 V CC | 1 | Transferencia reversible de calor |
| Bloque metálico, disipador y ventilador | Ventilador de 12 V CC | 1 conjunto | Intercambio térmico con el agua y el aire |
| Módulos de relé | Mando activo a nivel alto, alimentación de 5 V | 2 | Bomba y corte general del Peltier |
| Placa de inversión | [Pololu 2485](https://www.pololu.com/product/2485), dos relés SPDT de 5 V | 1 | Inversión de los dos polos del módulo |
| Banco de prácticas | K&H ETS-7000A | 1 | Alimentación y montaje |
| Depósito, tubos y caja de plástico | Circuito de retorno y recipiente de ensayo | 1 conjunto | Montaje hidráulico |
| Placas de pruebas, resistencias y cables | Divisor, polarización y conexiones | 1 conjunto | Adaptación de señales |

## 5. Arquitectura del sistema

### 5.1. Diagrama de definición de bloques

![Bloques del sistema de control térmico](docs/img/sysml-bdd.svg)

### 5.2. Diagrama de bloques internos

![Interfaces de entrada y salida del ESP32 y enlace con ThingsBoard](docs/img/sysml-ibd.svg)

### 5.3. Control del ciclo

![Secuencia desde el reposo hasta la parada normal y condición de nivel bajo](docs/img/estados.svg)

Elegir **Calefacción** o **Refrigeración** cambia la polaridad en reposo. Hace falta pulsar **Iniciar** para que arranque la bomba. Al pulsar **Detener** con el módulo activo, cortamos primero su alimentación y mantenemos el caudal 30 s. Si el nivel baja, la bomba también debe parar para evitar que trabaje en seco.

### 5.4. Parámetros del firmware

| Parámetro | Valor de la entrega | Código |
|---|---|---|
| Muestreo de nivel y tarea de protección | 50 ms | [Tarea local](firmware/main/cloud.c#L125-L149) |
| Confirmación de nivel bajo y recuperación | 0,5 s y 3 s | [Tratamiento del flotador](firmware/main/water_level.h) |
| Precirculación y circulación posterior | 5 s y 30 s | [Tiempos de control](firmware/main/rpc_control.h) |
| Tiempo máximo de marcha desde el arranque | 10 min | [Máquina de estados](firmware/main/rpc_control.c#L117-L164) |
| Corte en calefacción | Agua a 35 °C o más, lectura inválida o antigüedad de 15 s o más | [Protección térmica](firmware/main/rpc_control.c#L102-L116) |
| Liberación y asentamiento del cambio de modo | 500 ms por fase | [Control de dirección](firmware/main/rpc_control.h) |
| Intervalo mínimo de protección de las salidas | 250 ms | [Accionamiento de relés](firmware/main/relay_output.c) |
| Telemetría ambiental | Periodo configurado de 5 s, MQTT con TLS en el puerto 8883 | [Configuración](firmware/main/Kconfig.projbuild) |

## 6. Diseño electrónico y conexiones

El esquema muestra el equipo en reposo, con los relés sin excitar. En la parte superior se pueden seguir las señales desde los sensores hasta el ESP32 y desde sus salidas hasta los relés. En la parte inferior se ven los circuitos de 5 V de la bomba y de 12 V del Peltier y el ventilador. Las líneas en gris claro indican las ramas desconectadas del positivo.

[![Esquema eléctrico del prototipo con los sensores, el ESP32, los relés y las cargas](docs/img/esquema-electrico.png)](docs/esquema-electrico.pdf)

**Esquema completo · Rev. 1** · [PDF en A3](docs/esquema-electrico.pdf) · [SVG vectorial](docs/img/esquema-electrico.svg) · [PNG de alta resolución](docs/img/esquema-electrico.png)

### 6.1. Circuito de potencia

![Esquema de la bomba, el relé de corte, los dos contactos de inversión y el ventilador](docs/img/potencia.svg)

K1 controla la bomba y K2 corta el positivo de 12 V del Peltier. Para cambiar de modo, el controlador mantiene abierto el contacto COM–NO de K2 mientras conmuta los dos relés de K3. Ambos reciben la misma señal de GPIO19 en EN1 y EN2. El ventilador permanece alimentado mientras haya 12 V, incluso con el Peltier parado.

| Contacto | Conexión en el prototipo |
|---|---|
| K1, COM y NO | Entrada de 5 V y positivo de la bomba |
| K2, COM y NO | Entrada de 12 V y salida hacia NC1 y NO2 de K3 |
| K3, NO1 y NC2 | Retorno de 0 V de la fuente de 12 V |
| K3, COM1 y COM2 | Conductor negro y conductor rojo del Peltier, respectivamente |

Con K2 activado, GPIO19 a nivel bajo aplica +12 V al cable negro y 0 V al rojo. En nuestro montaje, esa polaridad enfría el agua. Con GPIO19 a nivel alto se invierte la polaridad y se calienta el agua.

### 6.2. Asignación de pines

| ESP32 | Dispositivo | Señal |
|---|---|---|
| GPIO21 y GPIO22 | SEN62 | SDA y SCL, I²C a 100 kHz, dirección `0x6B`. R1 y R2 de 4,7 kΩ a 3,3 V |
| GPIO33 | Sonda de agua | Datos 1-Wire. R4 de 4,7 kΩ a 3,3 V en el lado de la sonda y R5 de 470 Ω en serie con GPIO33 |
| GPIO32 | Flotador S1 | R6 de 940 Ω y R7 de 1410 Ω forman el divisor. Con agua suficiente, S1 se abre y la entrada queda a 0 V. Con nivel bajo, S1 se cierra y la entrada sube a unos 3 V |
| GPIO26 | K1 | Mando de la bomba, activo a nivel alto. R8 de 4,7 kΩ a masa |
| GPIO27 | K2 | Habilitación del Peltier, activa a nivel alto. R9 de 4,7 kΩ a masa |
| GPIO19 | K3 | Nivel bajo para refrigeración y alto para calefacción en este montaje |
| USB, 3V3 y GND | Placa y sensores | Alimentación de la placa por USB y referencia común del control |

En el prototipo, R3 de 470 Ω va en serie con la alimentación de la sonda. Si por R3 circulara 1 mA, la tensión en la sonda bajaría de 3,3 V a 2,83 V. Ese valor calculado queda por debajo de los 3,0 V que exige como mínimo la [ficha del DS18B20](https://www.analog.com/media/en/technical-documentation/data-sheets/ds18b20.pdf#page=2).

La placa se alimenta por USB y comparte masa con el banco. Los retornos de la bomba, el Peltier y el ventilador van directamente al banco. Antes de manipular el montaje hay que desconectar el USB y las fuentes de las cargas. La corriente de potencia debe circular por conductores y bornes adecuados. La entrada GPIO32 recibe la salida del divisor, nunca los 5 V directamente.

## 7. Casos de uso y demostración

Los primeros 56 segundos del [vídeo de defensa](https://github.com/weiyinzhangupm-hue/sbc-control-termico-esp32/releases/download/defensa-cit41-09/Defensa-CIT41-09.mp4) muestran el recorrido del agua, los sensores y los relés. Los tiempos de esta sección y del [guion](docs/guion.md) corresponden al vídeo de 3 min 19 s. El [CSV](docs/datos/registro-thingsboard.csv) cuenta el tiempo desde el inicio de la grabación original de ThingsBoard, que dura 3 min 30 s.

### Del aviso al panel del móvil

- **00:56–01:07 · Conexión.** En el banco usamos el punto de acceso de un móvil. Podemos configurar el ESP32 para otra red Wi-Fi de 2,4 GHz con acceso a Internet.
- **01:07–01:21 · Aviso.** Si el SEN62 mide más de 22 °C en el aire durante 30 s, ThingsBoard envía un aviso por Telegram. El mensaje del 18 de diciembre de 2026 a las 18:26 indicaba 22,36 °C. La alarma se desactiva cuando la temperatura baja a 21,9 °C o menos.
- **01:21–01:29 · Consulta.** Abrimos el enlace del mensaje e iniciamos sesión en ThingsBoard para consultar las medidas y las gráficas. En la captura del móvil, las últimas lecturas de temperatura corresponden al 19 de diciembre a las 00:06.
- **01:29–01:36 · Mando.** El aviso deja la decisión en manos del usuario. Con el equipo parado, elegimos el modo en el panel y pulsamos **Iniciar**. También podemos consultar el estado o detener el ciclo.

### Funcionamiento del circuito

| Caso | Acción | Respuesta observada | Vídeo |
|---|---|---|---|
| CU-01 | Seleccionar refrigeración e iniciar | La bomba arranca antes que el Peltier y el panel indica [refrigerando](docs/img/frio.jpg). | 01:36–01:53 |
| CU-02 | Pulsar Detener durante la refrigeración | El módulo se desconecta y se inicia la [circulación posterior](docs/img/parada.jpg). | 01:53–01:59 |
| CU-03 | Esperar al reposo, elegir calefacción y pulsar Iniciar | El panel indica [calentando](docs/img/calor.jpg) con el mismo sentido de circulación. | 01:59–02:14 |
| CU-04 | Comparar el agua y el ambiente | Se ven el montaje, las [tres gráficas](docs/img/panel.jpg) y la evolución de las lecturas a velocidad ×10. | 02:14–02:57 |
| CU-05 | Accionar el flotador en refrigeración | El nivel pasa a [bajo](docs/img/nivel.jpg) y el estado a detenido. Tras [recuperar el nivel](docs/img/recuperacion.jpg), el equipo espera otra orden. | 02:57–03:11 |

El cierre del vídeo (03:11–03:19) resume cómo se reparten las tareas entre el panel y el controlador.

## 8. Evidencias de los retos de la asignatura

| Función | Implementación | Evidencia |
|---|---|---|
| Sensores | Lectura I²C del SEN62, conversión y CRC de la sonda, filtrado del flotador | [SEN62](firmware/main/main.c) · [Sonda](firmware/main/probe_service.c) · [Nivel](firmware/main/water_level.c) |
| Actuadores | Secuencia de arranque, parada y cambio de polaridad | [Salidas](firmware/main/relay_output.c) · CU-01 a CU-03 |
| Plataforma IoT | Wi-Fi en modo estación, telemetría y órdenes RPC bidireccionales | [Cliente MQTT](firmware/main/cloud.c) · [Intérprete RPC](firmware/main/rpc_control.c) |
| Aviso de temperatura | Alarma del SEN62 en ThingsBoard y mensaje de Telegram con enlace al panel | [Regla de alarma y acceso móvil](thingsboard/README.md#aviso-por-telegram) · 01:07–01:29 |
| Panel e históricos | Seis tarjetas, cinco botones y tres gráficas | [Configuración del panel](thingsboard/dashboard.json) · CU-04 |
| Protección local | Nivel bajo, pérdida de conexión, antigüedad de muestras y límite de calefacción | [Tarea de protección](firmware/main/cloud.c) · CU-05 |
| Configuración de red | Credenciales locales mediante `menuconfig` y almacenamiento en NVS | [Configuración de la conexión](firmware/main/cloud.c#L362-L397) |
| Pruebas sin placa | 273 comprobaciones de lógica y 460 de salidas simuladas | [Ejecución de las pruebas](tests/) |

El procesador permanece despierto para atender el flotador y las órdenes del panel. La interfaz Wi-Fi usa el ahorro de energía del módem (`WIFI_PS_MIN_MODEM`). Actualizamos el firmware por USB.

### Resultados del ensayo

![Valores visibles en ThingsBoard y fases del controlador durante tres minutos y medio](docs/img/ensayo.svg)

El CSV recoge el estado inicial del panel y 92 actualizaciones. Para representar cada magnitud usamos una sola vez cada marca de tiempo de su tarjeta. El aire pasó de 23,11 a 22,70 °C y la humedad relativa osciló entre el 51,0 y el 51,1 %. Las 23 lecturas del agua mostraron 23,3 °C. Los huecos indican periodos sin una nueva marca de tiempo.

En la primera parada, el panel indicó circulación posterior a los 60,7 s y reposo a los 90,2 s. Al accionar el flotador a los 197,0 s, el panel pasó directamente de refrigeración a reposo. A los 203,1 s volvió a indicar nivel suficiente y el equipo siguió detenido.

## 9. Limitaciones y mejoras

- El flotador detecta nivel. Un tubo obstruido puede dejar el depósito lleno y el circuito sin caudal. Un caudalímetro permitiría comprobar la circulación antes de alimentar el Peltier.
- El flotador abierto corresponde a nivel suficiente. Un cable roto puede producir la misma entrada. Una línea supervisada permitiría distinguir ambos casos.
- La tarjeta del agua conserva el último valor válido. En calefacción se comprueba su antigüedad. Para medir el rendimiento térmico convendría registrar también la temperatura de entrada y salida del bloque, el caudal y la potencia eléctrica.
- La aplicación ocupa 1 030 656 bytes de una partición de 1 MiB. Quedan 17 920 bytes para ampliar el programa con la tabla de particiones actual.

## 10. Material y organización del trabajo

Con los componentes del apartado 4 montamos un único circuito para los dos modos de funcionamiento. Para probar la secuencia de los relés sin conectar las cargas, ejecutamos las [pruebas de control y salidas](tests/README.md) en un emulador. En el banco comprobamos el cambio de modo, la parada normal y la respuesta al accionar el flotador.

## 11. Entorno y reproducción

| Herramienta | Versión o referencia |
|---|---|
| ESP-IDF | 5.5.5 para `esp32`, con FreeRTOS, ESP-MQTT, NVS, mbedTLS y cJSON del SDK |
| Compilador | Xtensa ESP GCC 14.2.0 |
| Construcción | Python 3.11, CMake 3.30.2 y Ninja 1.12.1 |
| SEN62 | [Controlador de Sensirion](firmware/main/vendor/PROVENANCE.txt) incluido con su [licencia BSD de tres cláusulas](firmware/main/vendor/LICENSE) |
| Pruebas en emulación | Unicorn 2.1.4 y pyelftools 0.32 |

### Compilar y configurar

Para compilar, activamos el entorno de ESP-IDF y ejecutamos estos comandos desde la raíz del repositorio.

```sh
cd firmware
idf.py build
```

El proyecto fija el destino en `esp32`. Para conectarlo al panel, hay que crear el dispositivo en ThingsBoard, abrir `idf.py menuconfig` y entrar en **LiquidCooling - ThingsBoard**. Allí se introducen el SSID de la red de 2,4 GHz, la contraseña, el token del dispositivo y el servidor MQTT. Al guardar, se repite `idf.py build`.

Para cambiar de red, actualice el SSID y la contraseña en el mismo menú, conserve el token del dispositivo y el servidor MQTT, y vuelva a compilar y programar la placa. Si falta el SSID o el token en la compilación, el ESP32 reutiliza la configuración guardada en NVS, si la hay.

**La configuración de entrega permite activar cargas.** Para verificar las señales en banco hay que desconectar las cargas y seleccionar `LC_DIRECTION_BENCH_ONLY`. Esta opción mantiene bajas las salidas de la bomba y del relé general. La salida de dirección puede cambiar. La calibración `LC_WATER_SAFE_LEVEL=0` corresponde al divisor del apartado 6.

La programación por USB se hace desde `firmware` con `idf.py -p PUERTO flash monitor`, sustituyendo `PUERTO` por el puerto serie de la placa. Los datos de conexión quedan guardados en NVS. En una placa nueva sin credenciales se pueden observar los sensores por el puerto serie. La [guía del panel](thingsboard/README.md) explica cómo importar el JSON y asociarlo al dispositivo. Las [pruebas locales](tests/README.md) se ejecutan sin conectar la placa.
