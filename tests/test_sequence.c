#include "rpc_control.h"
#include <string.h>
#include "healthy_water_fixture.h"

static unsigned checks;
#define CHECK(x) do { checks++; if (!(x)) return __LINE__; } while (0)

int run_sequence_tests(void) {
    checks = 0;
    lc_control_t c;
    bool ok;
    lc_control_init(&c);
    CHECK(!c.state.pump_on && !c.state.peltier_on && c.state.phase == LC_IDLE);
    CHECK(!strcmp(lc_control_execute(&c, "1", LC_CMD_START, 0, &ok), "sensor_not_ready"));
    CHECK(!ok && !c.state.running);
    lc_control_sample(&c, 1000);
    lc_control_execute(&c, "1", LC_CMD_START, 1000, &ok);
    CHECK(ok && c.state.running && c.state.pump_on && !c.state.peltier_on);
    CHECK(c.state.phase == LC_PRIMING);
    CHECK(!lc_control_tick(&c, 5999) && !c.state.peltier_on);
    // Las nuevas órdenes de arranque no aplazan el cebado ni el tiempo máximo de marcha.
    lc_control_execute(&c, "2", LC_CMD_START, 5999, &ok);
    CHECK(ok && c.run_since_ms == 1000);
    CHECK(lc_control_tick(&c, 6000));
    CHECK(c.state.phase == LC_COOLING && c.state.pump_on && c.state.peltier_on);
    lc_control_execute(&c, "3", LC_CMD_STOP, 7000, &ok);
    CHECK(ok && !c.state.running && c.state.pump_on && !c.state.peltier_on);
    CHECK(c.state.phase == LC_POSTRUN);
    CHECK(!strcmp(lc_control_execute(&c, "4", LC_CMD_START, 8000, &ok), "cooldown_active"));
    CHECK(!ok && !c.state.peltier_on);
    lc_control_execute(&c, "5", LC_CMD_STOP, 9000, &ok);
    CHECK(c.phase_since_ms == 7000);
    // Repetir una orden no reinicia ni alarga la circulación posterior.
    CHECK(!strcmp(lc_control_execute(&c, "1", LC_CMD_START, 10000, &ok), "duplicate_ignored"));
    CHECK(!c.state.running && c.phase_since_ms == 7000);
    lc_control_sample(&c, 36999);
    CHECK(!lc_control_tick(&c, 36999) && c.state.pump_on);
    CHECK(lc_control_tick(&c, 37000) && !c.state.pump_on && !c.state.peltier_on);
    // Si se cancela antes de alimentar la célula, las dos salidas se apagan de inmediato.
    lc_control_execute(&c, "6", LC_CMD_START, 38000, &ok);
    lc_control_execute(&c, "7", LC_CMD_STOP, 39000, &ok);
    CHECK(c.state.phase == LC_IDLE && !c.state.pump_on && !c.state.peltier_on);
    lc_control_sample(&c, 50000);
    CHECK(!lc_control_tick(&c, 50000) && !c.state.peltier_on);

    // La desconexión en cualquier fase activa exige un nuevo arranque y anula la circulación posterior.
    for (int phase = LC_PRIMING; phase <= LC_POSTRUN; phase++) {
        lc_control_init(&c);
        lc_control_sample(&c, 1000);
        lc_control_execute(&c, "1", LC_CMD_START, 1000, &ok);
        if (phase >= LC_COOLING) lc_control_tick(&c, 6000);
        if (phase == LC_POSTRUN) lc_control_execute(&c, "2", LC_CMD_STOP, 7000, &ok);
        CHECK(c.state.phase == (lc_phase_t)phase);
        CHECK(lc_control_stop(&c, "conexion_perdida"));
        CHECK(!c.state.pump_on && !c.state.peltier_on && !c.state.running);
        lc_control_new_session(&c);
        lc_control_sample(&c, 8000);
        CHECK(!lc_control_tick(&c, 9000) && c.state.phase == LC_IDLE);
    }
    // La pérdida de muestras detiene la célula e impide cualquier arranque pendiente.
    lc_control_execute(&c, "10", LC_CMD_START, 9000, &ok);
    CHECK(ok);
    CHECK(lc_control_tick(&c, 24000));
    CHECK(c.state.phase == LC_IDLE && !c.state.peltier_on);
    CHECK(!strcmp(c.state.reason, "sensor_sin_datos"));
    CHECK(!strcmp(lc_control_execute(&c, "11", LC_CMD_START, 24001, &ok), "sensor_not_ready"));
    CHECK(!ok);
    lc_control_sample(&c, 25000);
    lc_control_execute(&c, "11", LC_CMD_START, 25000, &ok);
    lc_control_tick(&c, 30000);
    CHECK(c.state.peltier_on);
    CHECK(lc_control_tick(&c, 40001) && !c.state.peltier_on && !c.state.pump_on);

    // El límite de diez minutos se cuenta desde la primera orden aceptada y conserva la circulación final.
    lc_control_init(&c);
    lc_control_sample(&c, 0);
    lc_control_execute(&c, "1", LC_CMD_START, 0, &ok);
    lc_control_tick(&c, LC_PRIME_MS);
    lc_control_sample(&c, LC_MAX_RUN_MS - 1);
    lc_control_execute(&c, "2", LC_CMD_START, LC_MAX_RUN_MS - 1, &ok);
    CHECK(ok && c.run_since_ms == 0 && c.state.peltier_on);
    CHECK(lc_control_tick(&c, LC_MAX_RUN_MS));
    CHECK(c.state.phase == LC_POSTRUN && c.state.pump_on && !c.state.peltier_on);
    CHECK(!strcmp(c.state.reason, "limite_de_tiempo"));
    lc_control_sample(&c, LC_MAX_RUN_MS + LC_POSTRUN_MS);
    CHECK(lc_control_tick(&c, LC_MAX_RUN_MS + LC_POSTRUN_MS));
    CHECK(!c.state.pump_on && !c.state.peltier_on);
    lc_control_init(&c);
    CHECK(c.state.phase == LC_IDLE && !c.sample_seen && !c.state.running);
    return 0;
}

unsigned sequence_checks(void) { return checks; }
