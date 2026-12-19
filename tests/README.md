# Pruebas sin placa

Las dos pruebas compilan el código C de `firmware/main` para RISC-V de 32 bits (RV32) y lo ejecutan en el emulador Unicorn. El firmware para la placa ESP32 se compila por separado para Xtensa. Las pruebas no abren el puerto serie, no se conectan a la red y no activan relés.

## Entorno utilizado

- Python 3.11 con las versiones de [requirements.txt](requirements.txt).
- ESP-IDF 5.5.5 con el submódulo `components/json/cJSON` disponible en el disco.
- Compilador de pruebas `riscv32-esp-elf-gcc` 14.2.0, distribución `esp-14.2.0_20260121` de Espressif.

## Ejecución

Desde la raíz del proyecto, con el entorno de ESP-IDF activo y el compilador de pruebas en el `PATH`, ejecute los dos comandos siguientes.

```sh
python -B tests/run_regressions.py
python -B tests/test_thermal_outputs.py
```

Si utiliza herramientas externas al entorno, ambos programas aceptan `--gcc` con la ruta absoluta al ejecutable y `--deps` con el directorio que contiene `unicorn` y `elftools`. El primero también acepta `--idf` con la raíz de ESP-IDF en lugar de la variable `IDF_PATH`.

## Interpretación

| Programa | Cobertura | Comprobaciones de referencia |
|---|---|---:|
| `run_regressions.py` | Órdenes RPC, secuencias de arranque y parada, nivel de agua, sonda y modos térmicos | 273 |
| `test_thermal_outputs.py` | Temporización de los relés, cambios de sentido y fallos de GPIO con reloj simulado | 219 en banco y 241 en modo integrado simulado |

Cada programa devuelve el código 0 al superar la prueba. Los informes de la última ejecución completa se guardan en `build-tests/regressions.json` y `build-tests/outputs.json`. Los ejecutables temporales se eliminan al finalizar. Al enlazar con `libnosys` pueden aparecer avisos de funciones de entrada y salida sin implementar.

El campo `hardware_tested: false` recuerda que hay que verificar físicamente el cableado, los contactos, la polaridad, el caudal y la estabilidad de la sonda bajo carga.
