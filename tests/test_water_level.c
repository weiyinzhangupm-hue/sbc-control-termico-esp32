#include "rpc_control.h"
#include <string.h>

static unsigned checks;
#define CHECK(x) do { checks++; if (!(x)) return __LINE__; } while (0)

// Verificar el filtro y las transiciones de control con muestras cada 50 ms.
static void feed(lc_control_t *c, int raw, int64_t first, int64_t last) {
    for (int64_t t = first; t <= last; t += 50) {
        lc_control_sample(c, t); // El SEN62 funciona correctamente con independencia del nivel de agua.
        lc_control_water_sample(c, raw, t);
        lc_control_tick(c, t);
    }
}

int run_water_tests(void) {
    checks = 0;
    lc_control_t c;
    bool ok;
    lc_control_init(&c);
    feed(&c, 0, 0, 4000);
    CHECK(c.state.water.status == LC_WATER_UNCONFIGURED);
    CHECK(!strcmp(lc_control_execute(&c, "1", LC_CMD_START, 4000, &ok), "water_not_configured"));
    CHECK(!ok && !c.state.pump_on && !c.state.peltier_on);
    CHECK(!strcmp(lc_control_execute(&c, "2", LC_CMD_STATUS, 4000, &ok), "status") && ok);

    // Con el divisor, el flotador abierto indica nivel suficiente (0) y cerrado indica nivel bajo (1).
    // Al arrancar con nivel bajo, ambas salidas deben permanecer apagadas.
    lc_control_init(&c);
    lc_control_configure_water(&c, 0);
    feed(&c, 1, 0, 450);
    CHECK(c.state.water.status == LC_WATER_UNKNOWN &&
          !c.state.pump_on && !c.state.peltier_on);
    feed(&c, 1, 500, 500);
    CHECK(c.state.water.status == LC_WATER_LOW && c.state.water.low_events == 1);
    CHECK(c.state.phase == LC_IDLE && !c.state.running &&
          !c.state.pump_on && !c.state.peltier_on);
    CHECK(!strcmp(lc_control_execute(&c, "1", LC_CMD_START, 500, &ok), "water_low"));
    CHECK(!ok && !c.state.running && !c.state.pump_on && !c.state.peltier_on);

    // La recuperación exige tres segundos completos y una nueva orden manual.
    feed(&c, 0, 550, 3500);
    CHECK(c.state.water.status == LC_WATER_LOW);
    CHECK(!strcmp(lc_control_execute(&c, "2", LC_CMD_START, 3500, &ok), "water_low"));
    CHECK(!ok && !c.state.running && !c.state.pump_on && !c.state.peltier_on);
    feed(&c, 0, 3550, 3550);
    CHECK(c.state.water.status == LC_WATER_OK && c.state.phase == LC_IDLE &&
          !c.state.running && !c.state.pump_on && !c.state.peltier_on);
    CHECK(!strcmp(lc_control_execute(&c, "3", LC_CMD_START, 3550, &ok), "accepted") &&
          ok && c.state.phase == LC_PRIMING && c.state.running &&
          c.state.pump_on && !c.state.peltier_on);

    // Comprobar ambas polaridades del contacto sin asumir una por defecto.
    for (int safe = 0; safe <= 1; safe++) {
        lc_control_init(&c);
        lc_control_configure_water(&c, safe);
        feed(&c, safe, 0, 2950);
        CHECK(c.state.water.status == LC_WATER_UNKNOWN);
        lc_control_execute(&c, "1", LC_CMD_START, 2950, &ok);
        CHECK(!ok && !c.state.pump_on);
        feed(&c, safe, 3000, 3000);
        CHECK(c.state.water.status == LC_WATER_OK && !c.state.running);
        lc_control_execute(&c, "2", LC_CMD_START, 3000, &ok);
        CHECK(ok && c.state.phase == LC_PRIMING);

        // Un rebote de menos de 500 ms no confirma un evento de nivel bajo.
        feed(&c, !safe, 3050, 3450);
        CHECK(c.state.pump_on && c.state.water.low_events == 0);
        lc_control_execute(&c, "3", LC_CMD_START, 3450, &ok);
        CHECK(!ok); // Una condición insegura pendiente ya impide solicitar un arranque.
        feed(&c, safe, 3500, 7950);
        CHECK(!c.state.peltier_on);
        // El nivel bajo justo al terminar el cebado impide activar la célula.
        feed(&c, !safe, 8000, 8450);
        CHECK(!c.state.peltier_on && c.state.pump_on);
        feed(&c, !safe, 8500, 8500);
        CHECK(c.state.water.status == LC_WATER_LOW && c.state.water.low_events == 1);
        CHECK(!c.state.pump_on && !c.state.peltier_on && c.state.phase == LC_IDLE);
        CHECK(!strcmp(c.state.reason, "water_low"));
        feed(&c, !safe, 8550, 10000);
        CHECK(c.state.water.low_events == 1); // Evitar una nueva alarma por cada muestra.
        lc_control_execute(&c, "4", LC_CMD_START, 10000, &ok);
        CHECK(!ok && !c.state.running);

        // Un rebote reinicia el tiempo de recuperación sin provocar un arranque automático.
        feed(&c, safe, 10050, 12000);
        feed(&c, !safe, 12050, 12050);
        feed(&c, safe, 12100, 15050);
        CHECK(c.state.water.status == LC_WATER_LOW);
        feed(&c, safe, 15100, 15100);
        CHECK(c.state.water.status == LC_WATER_OK && !c.state.running && !c.state.pump_on);
        lc_control_execute(&c, "5", LC_CMD_START, 15100, &ok);
        CHECK(ok && c.state.pump_on && !c.state.peltier_on);
        feed(&c, safe, 15150, 20100);
        CHECK(c.state.peltier_on);
        feed(&c, !safe, 20150, 20650);
        CHECK(!c.state.pump_on && !c.state.peltier_on && c.state.water.low_events == 2);
    }

    // El nivel bajo detiene la bomba en cualquier fase para evitar el funcionamiento en seco.
    for (int phase = LC_PRIMING; phase <= LC_POSTRUN; phase++) {
        lc_control_init(&c);
        lc_control_configure_water(&c, 0);
        feed(&c, 0, 0, 3000);
        lc_control_execute(&c, "1", LC_CMD_START, 3000, &ok);
        int64_t now = 3000;
        if (phase >= LC_COOLING) { feed(&c, 0, 3050, 8000); now = 8000; }
        if (phase == LC_POSTRUN) lc_control_execute(&c, "2", LC_CMD_STOP, now, &ok);
        CHECK(c.state.phase == (lc_phase_t)phase);
        feed(&c, 1, now + 50, now + 500);
        CHECK(c.state.pump_on);
        feed(&c, 1, now + 550, now + 550);
        CHECK(!c.state.pump_on && !c.state.peltier_on && c.state.phase == LC_IDLE);
        feed(&c, 1, now + 600, now + 1000);
        CHECK(!c.state.peltier_on); // Ningún temporizador pendiente puede reactivar la célula.
    }

    // Una ausencia de muestras interrumpe el intervalo de nivel estable.
    lc_control_init(&c);
    lc_control_configure_water(&c, 0);
    feed(&c, 0, 0, 3000);
    lc_control_execute(&c, "1", LC_CMD_START, 3000, &ok);
    lc_control_sample(&c, 4100);
    CHECK(lc_control_tick(&c, 4100));
    CHECK(c.state.water.status == LC_WATER_UNKNOWN && !c.state.pump_on);
    feed(&c, 0, 4150, 7100);
    CHECK(c.state.water.status == LC_WATER_UNKNOWN);
    feed(&c, 0, 7150, 7150);
    CHECK(c.state.water.status == LC_WATER_OK && !c.state.running);
    lc_control_execute(&c, "2", LC_CMD_START, 7150, &ok);
    CHECK(ok);
    lc_control_water_sample(&c, -1, 7200);
    CHECK(c.state.water.status == LC_WATER_FAULT && !c.state.pump_on);
    lc_control_execute(&c, "3", LC_CMD_START, 7200, &ok);
    CHECK(!ok);

    // El siguiente muestreo reinicia la validación si hubo una pausa.
    feed(&c, 0, 7250, 10250);
    lc_control_execute(&c, "4", LC_CMD_START, 10250, &ok);
    CHECK(ok);
    lc_control_water_sample(&c, 0, 12000);
    CHECK(!c.state.pump_on && c.state.water.status == LC_WATER_UNKNOWN);

    // La reconexión conserva el bloqueo por nivel bajo y el contador de eventos.
    feed(&c, 1, 12050, 12550);
    CHECK(c.state.water.low_events == 1);
    lc_control_new_session(&c);
    lc_control_execute(&c, "5", LC_CMD_START, 12550, &ok);
    CHECK(!ok && c.state.water.low_events == 1);
    lc_control_init(&c);
    CHECK(!c.state.pump_on && c.state.water.status == LC_WATER_UNCONFIGURED);
    return 0;
}
unsigned water_checks(void) { return checks; }
