# Guion de la demostración

**Control térmico del agua con ESP32 y ThingsBoard · Grupo CIT41-09**

WeiYin Zhang · KuangCheng Wu · Felipe Álvarez Garrote · Borja Yagüe Lozoya

[Descargar el vídeo en español](https://github.com/weiyinzhangupm-hue/sbc-control-termico-esp32/releases/download/defensa-cit41-09/Defensa-CIT41-09.mp4) · 3 min 19 s · [Subtítulos](defensa.srt) · [Memoria](memoria.pdf)

## 00:00 · Un módulo para dos modos

¿Cómo podemos enfriar y calentar agua con un solo módulo Peltier? La clave está en invertir el sentido de la corriente.

## 00:08 · Recorrido del agua

Sigamos el recorrido del agua. Una bomba sumergible la impulsa desde el depósito hasta el bloque metálico. Allí intercambia calor con el módulo y vuelve por el tubo transparente. En la otra cara, el disipador y el ventilador intercambian calor con el aire.

## 00:24 · Sensores y controlador

La placa ESP32 recoge las medidas y controla los relés. Una sonda digital mide la temperatura del agua y un flotador indica si hay nivel suficiente. El sensor SEN62 mide la temperatura y la humedad relativa del aire.

## 00:40 · Alimentación y cambio de polaridad

El banco de prácticas suministra cinco voltios para la bomba y los relés, y doce para el módulo y el ventilador. Los dos relés azules controlan por separado la bomba y la alimentación del módulo. La placa verde de Pololu invierte la polaridad con el equipo parado.

## 00:56 · Conexión a Internet

En esta prueba, el ESP32 se conecta a Internet a través del punto de acceso de un móvil. Si cambiamos de ubicación, podemos configurar otra red wifi.

## 01:07 · Aviso de temperatura por Telegram

Si la temperatura del aire supera los 22 °C durante 30 segundos, ThingsBoard nos envía un aviso por Telegram. En este mensaje, el sensor registró 22,36 °C.

## 01:21 · Acceso al panel desde el móvil

Tocamos el enlace del aviso e iniciamos sesión en ThingsBoard. Desde el móvil podemos consultar las temperaturas y la humedad, revisar las gráficas y enviar órdenes.

## 01:29 · Órdenes desde ThingsBoard

Con el equipo parado, podemos elegir el modo y arrancar el sistema. También podemos detenerlo o consultar su estado.

## 01:36 · Refrigeración

Desde ThingsBoard elegimos refrigeración y pulsamos Iniciar. La orden llega por wifi a la placa, que comunica su estado al panel. Primero arranca la bomba. Cinco segundos después se activa el módulo. En la imagen se ve el tubo de retorno.

## 01:53 · Parada normal

Al pulsar Detener, el módulo se apaga y la bomba sigue funcionando treinta segundos.

## 01:59 · Calefacción

Una vez parado el circuito, elegimos calefacción. El agua circula en el mismo sentido, pero ahora el bloque recibe calor. En este modo, el controlador corta el calentamiento al alcanzar los 35 °C.

## 02:14 · Montaje del ensayo

En este segundo montaje colocamos el tubo y el sensor ambiental en una caja de plástico llena de agua hasta la mitad. El sensor mide la temperatura y la humedad del aire por encima del agua.

## 02:26 · Historial del panel

En ThingsBoard, cada gráfica conserva el historial de una magnitud. Veamos ahora tres minutos y medio de la grabación del panel.

## 02:34 · Lecturas a velocidad ×10

En esta reproducción a diez veces la velocidad original, cada punto aparece cuando se actualiza su lectura. El panel muestra 23,3 °C para el agua. La humedad ronda el 51 %. La temperatura del aire baja de 23,11 a 22,70 °C. Es un descenso de cuarenta y una centésimas.

## 02:57 · Prueba del flotador

Volvamos al momento en que accionamos el flotador durante la refrigeración. Al detectar un nivel bajo, el controlador apaga a la vez la bomba y el módulo. Aunque el nivel se recupere, el equipo espera una nueva orden de arranque.

## 03:11 · Control local y supervisión remota

Así, la protección actúa en la propia placa y podemos seguir todo el proceso desde ThingsBoard.
