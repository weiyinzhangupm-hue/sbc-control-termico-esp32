#include "rpc_control.h"
#include <string.h>

static unsigned checks;
#define CHECK(x) do { checks++; if (!(x)) return __LINE__; } while (0)
#define PARSE(x) lc_rpc_parse((x), sizeof(x)-1, &cmd)
#define EXEC(id, action, when) lc_control_execute(&c, id, action, when, &ok)

static void feed(lc_control_t *c, int raw, int64_t first, int64_t last) {
    for (int64_t t = first; t <= last; t += 50) {
        lc_control_sample(c, t);
        lc_control_water_sample(c, raw, t);
        lc_control_tick(c, t);
    }
}

static void ready(lc_control_t *c) {
    lc_control_init(c);
    lc_control_configure_water(c, 0);
    feed(c, 0, 0, 3000);
}

static bool clear(const lc_control_t *c) {
    return c->state.phase == LC_IDLE && !c->state.running && !c->state.pump_on &&
           !c->state.peltier_on && !c->state.dir1_on && !c->state.dir2_on;
}

int run_mode_tests(void) {
    checks = 0;
    lc_command_t cmd;
    lc_control_t c;
    bool ok;
    probe_sample_t sample = {.number=1, .valid=true, .raw=24*16, .acquired_ms=3000};
    CHECK(!lc_heating_block(sample, 3000));
    CHECK(!lc_heating_block(sample, 17999));
    CHECK(lc_heating_block(sample, 18000));
    CHECK(lc_heating_block(sample, 2999));
    sample.valid = false;
    CHECK(lc_heating_block(sample, 3000));
    sample.valid = true;
    sample.raw = 85 * 16;
    CHECK(lc_heating_block(sample, 3000));
    sample.raw = LC_HEAT_STOP_C * 16 - 1;
    CHECK(!lc_heating_block(sample, 3000));
    ++sample.raw;
    CHECK(!strcmp(lc_heating_block(sample, 3000), "water_temperature_limit"));
    ready(&c);
    EXEC("1", LC_CMD_START, 3000);
    CHECK(ok && !lc_guard_heating(&c, sample, 3000)); // El modo de refrigeración se mantiene.
    ready(&c);
    EXEC("1", LC_CMD_SET_HEATING, 3000);
    feed(&c, 0, 3050, 4000);
    EXEC("2", LC_CMD_START, 4000);
    CHECK(ok && lc_guard_heating(&c, sample, 4050) && clear(&c));
    sample.raw = 24 * 16;
    EXEC("3", LC_CMD_START, 4100);
    CHECK(ok && !lc_guard_heating(&c, sample, 4100));
    feed(&c, 0, 4100, 9100);
    CHECK(c.state.peltier_on);
    sample.valid = false;
    CHECK(lc_guard_heating(&c, sample, 9150) && !c.state.peltier_on &&
          c.state.pump_on && c.state.phase == LC_POSTRUN);
    CHECK(!lc_guard_heating(&c, sample, 9200));
    sample.valid = true;
    feed(&c, 0, 9150, 39150);
    CHECK(clear(&c) && !lc_guard_heating(&c, sample, 39150));
    CHECK(!PARSE("{\"method\":\"setMode\",\"params\":{\"mode\":\"cooling\"}}") &&
          cmd == LC_CMD_SET_COOLING);
    CHECK(!PARSE(" {\"params\":{\"mode\":\"heating\"},\"method\":\"setMode\"} \n") &&
          cmd == LC_CMD_SET_HEATING);
    CHECK(PARSE("{\"method\":\"setMode\"}"));
    CHECK(PARSE("{\"method\":\"setMode\",\"params\":null}"));
    CHECK(PARSE("{\"method\":\"setMode\",\"params\":\"heating\"}"));
    CHECK(PARSE("{\"method\":\"setMode\",\"params\":{\"mode\":true}}"));
    CHECK(PARSE("{\"method\":\"setMode\",\"params\":{\"mode\":\"Heating\"}}"));
    CHECK(PARSE("{\"method\":\"setMode\",\"params\":{\"mode\":\"heating\",\"mode\":\"heating\"}}"));
    CHECK(PARSE("{\"method\":\"setMode\",\"params\":{\"mode\":\"heating\",\"x\":0}}"));
    CHECK(PARSE("{\"method\":\"setMode\",\"params\":{\"mode\":\"heating\"},\"x\":0}"));
    CHECK(PARSE("{\"method\":\"setMode\",\"params\":{\"mode\":\"heating\\u0000x\"}}"));
    CHECK(PARSE("{\"method\":\"start\\u0000x\"}"));
    CHECK(PARSE("{\"method\":\"setMode\",\"params\":{\"mode\":\"cooling\"}}junk"));

    lc_control_init(&c);
    CHECK(clear(&c) && c.state.mode == LC_MODE_COOLING);
    EXEC("1", LC_CMD_SET_HEATING, 0);
    CHECK(!ok && clear(&c));
    ready(&c);
    EXEC("1", LC_CMD_SET_HEATING, 3000);
    CHECK(ok && c.state.phase == LC_SWITCHING && !c.state.running &&
          !c.state.dir1_on && !c.state.dir2_on && !c.state.pump_on && !c.state.peltier_on);
    CHECK(!strcmp(EXEC("1", LC_CMD_SET_HEATING, 3100), "duplicate_ignored") && ok);
    CHECK(!strcmp(EXEC("1", LC_CMD_SET_COOLING, 3101), "request_id_conflict") && !ok);
    CHECK(!strcmp(EXEC("2", LC_CMD_START, 3102), "mode_switching") && !ok);
    CHECK(!strcmp(EXEC("3", LC_CMD_SET_COOLING, 3103), "mode_requires_idle") && !ok);
    feed(&c, 0, 3150, 3450);
    CHECK(!c.state.dir1_on && !c.state.dir2_on && !c.state.running);
    feed(&c, 0, 3500, 3950);
    CHECK(c.state.phase == LC_SWITCHING && c.state.dir2_on && !c.state.dir1_on &&
          !c.state.pump_on && !c.state.peltier_on);
    feed(&c, 0, 4000, 4000);
    CHECK(c.state.phase == LC_IDLE && !c.state.running && c.state.dir2_on &&
          !c.state.dir1_on && !strcmp(lc_mode_name(c.state.mode), "heating"));
    EXEC("2", LC_CMD_START, 4000);
    CHECK(ok && c.state.phase == LC_PRIMING && c.state.pump_on && !c.state.peltier_on);
    EXEC("3", LC_CMD_SET_COOLING, 4001);
    CHECK(!ok && c.state.mode == LC_MODE_HEATING);
    feed(&c, 0, 4050, 8950);
    CHECK(!c.state.peltier_on && c.state.dir2_on && !c.state.dir1_on);
    feed(&c, 0, 9000, 9000);
    CHECK(c.state.peltier_on && c.state.phase == LC_HEATING &&
          !strcmp(lc_control_phase_name(c.state.phase), "calentando"));
    EXEC("3", LC_CMD_SET_COOLING, 9001);
    CHECK(!ok && c.state.dir2_on && !c.state.dir1_on && c.state.peltier_on);
    EXEC("4", LC_CMD_STOP, 9050);
    CHECK(ok && c.state.phase == LC_POSTRUN && c.state.pump_on &&
          c.state.dir2_on && !c.state.dir1_on && !c.state.peltier_on);
    EXEC("3", LC_CMD_SET_COOLING, 9100);
    CHECK(!ok && c.state.phase == LC_POSTRUN);
    feed(&c, 0, 9100, 39000);
    CHECK(c.state.dir2_on && c.state.pump_on && !c.state.peltier_on);
    feed(&c, 0, 39050, 39050);
    CHECK(clear(&c));
    EXEC("3", LC_CMD_SET_COOLING, 39050);
    CHECK(ok && !c.state.dir1_on && !c.state.dir2_on);
    feed(&c, 0, 39100, 40050);
    CHECK(c.state.dir1_on && !c.state.dir2_on && !c.state.running &&
          !c.state.peltier_on && !c.state.pump_on && c.state.phase == LC_IDLE);
    EXEC("5", LC_CMD_START, 40050);
    feed(&c, 0, 40100, 45050);
    CHECK(ok && c.state.phase == LC_COOLING && c.state.peltier_on && c.state.dir1_on);
    lc_control_new_session(&c);
    CHECK(clear(&c));
    EXEC("6", LC_CMD_SET_HEATING, 45051);
    CHECK(!ok && clear(&c));
    feed(&c, 0, 45100, 45300);
    EXEC("6", LC_CMD_START, 45300);
    CHECK(!ok && clear(&c));
    feed(&c, 0, 45350, 45350);
    EXEC("6", LC_CMD_SET_HEATING, 45350);
    CHECK(ok && c.state.phase == LC_SWITCHING);
    // Incluso si el ciclo llega tarde, se debe respetar el siguiente tiempo de espera completo.
    lc_control_water_sample(&c, 0, 46000);
    lc_control_water_sample(&c, 0, 46600);
    lc_control_tick(&c, 46600);
    CHECK(c.state.phase == LC_SWITCHING && c.state.dir2_on && !c.state.dir1_on);
    EXEC("7", LC_CMD_STOP, 46601);
    CHECK(ok && clear(&c) && c.state.mode == LC_MODE_COOLING);
    feed(&c, 0, 46650, 50000);
    CHECK(clear(&c));

    for (unsigned i = 0; i < 4; ++i) {
        ready(&c);
        EXEC("1", LC_CMD_SET_HEATING, 3000);
        feed(&c, 0, 3050, 4000);
        EXEC("2", LC_CMD_START, 4000);
        feed(&c, 0, 4050, 9000);
        CHECK(ok && c.state.phase == LC_HEATING && c.state.peltier_on);
        if (i == 0) feed(&c, 1, 9050, 9550);
        if (i == 1) lc_control_new_session(&c);
        if (i == 2) {
            for (int t = 9050; t <= 24050; t += 50) {
                lc_control_water_sample(&c, 0, t);
                lc_control_tick(&c, t);
            }
            CHECK(!strcmp(c.state.reason, "sensor_sin_datos"));
        }
        if (i == 3) {
            // Avanzar el reloj sin interrumpir el muestreo de nivel.
            c.state.water.last_sample_ms = 604000;
            lc_control_sample(&c, 604000);
            lc_control_tick(&c, 604000);
            CHECK(c.state.phase == LC_POSTRUN && c.state.dir2_on &&
                  c.state.pump_on && !c.state.peltier_on);
            feed(&c, 0, 604050, 634000);
        }
        CHECK(clear(&c));
    }
    return 0;
}
unsigned mode_checks(void) { return checks; }
