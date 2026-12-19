# Panel de ThingsBoard

El archivo [dashboard.json](dashboard.json) contiene seis tarjetas, tres gráficas y cinco botones de control. Las gráficas muestran las últimas dos horas. La tarjeta **Agua · última lectura** conserva la última temperatura válida y la hora de esa muestra.

## Vincular el ESP32

1. En ThingsBoard, registre el dispositivo y configure su token en el firmware. El nombre previsto es `ESP32-Control-Termico`.
2. En **Paneles** (*Dashboards*), elija **Importar panel** y seleccione `dashboard.json`.
3. Abra el panel en modo edición y revise **Alias de entidad** (*Entity aliases*). Los 14 componentes comparten el alias **ESP32 del circuito**. Su filtro busca un dispositivo por nombre. Si ya tiene un dispositivo con otro nombre o hay varias coincidencias, cambie el filtro a **Entidad única** (*Single entity*) y seleccione su ESP32. Guarde el alias y el panel.
4. Compruebe que el alias apunta al equipo correcto y que las tarjetas reciben lecturas recientes. Con el ESP32 conectado, pulse **Estado** para consultar el controlador sin poner en marcha la bomba.

## Aviso por Telegram

En ThingsBoard configuramos la alarma en el perfil del dispositivo y el envío del mensaje en una cadena de reglas. Ambos ajustes son independientes de `dashboard.json` y se configuran por separado al instalar el panel en otra cuenta.

1. En el perfil del ESP32, cree una alarma para la temperatura del aire del SEN62 (`temperature`). Actívela si el valor se mantiene **por encima de 22 °C durante 30 s**. Para desactivarla, fije el umbral en **21,9 °C o menos**.
2. En la cadena de reglas, filtre los eventos de creación de esa alarma para el dispositivo. Configure el bot de Telegram para enviar al chat de destino la lectura que originó el aviso, los umbrales y el enlace al panel.
3. En el móvil, toque el enlace e inicie sesión en ThingsBoard con una cuenta que tenga acceso al panel y permiso para enviar órdenes al dispositivo. Revise las horas de las lecturas y consulte las gráficas antes de elegir el modo.

Telegram entrega el aviso. La refrigeración solo arranca cuando el usuario pulsa **Iniciar** en ThingsBoard y el ESP32 acepta la orden.

## Datos y órdenes

Las tres gráficas representan `water_temperature`, `temperature` y `humidity`. Las tarjetas añaden `water_state`, `thermal_mode` y `control_state`.

| Botón | Método RPC | Parámetros |
|---|---|---|
| Refrigeración | `setMode` | `{"mode":"cooling"}` |
| Calefacción | `setMode` | `{"mode":"heating"}` |
| Iniciar | `start` | `{}` |
| Detener | `stop` | `{}` |
| Estado | `getStatus` | `{}` |

Las órdenes son bidireccionales, sin persistencia y con un tiempo de espera de 10 segundos. Seleccione el modo con el circuito detenido. La selección puede conmutar los relés de polaridad. Para arrancar, pulse **Iniciar**.

El panel usa tres tipos de widgets integrados en ThingsBoard, `system.cards.horizontal_value_card`, `system.line_chart` y `system.control_widgets.rpcbutton`. La tarjeta de modo traduce los valores del firmware al español mediante una función incluida en el archivo. No requiere instalar widgets externos.
