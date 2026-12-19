#pragma once
// Las pruebas de control que simulan saltos de tiempo suponen un nivel estable.
// Esta función auxiliar sustituye al muestreo independiente de 50 ms.
// Las pruebas de fallo de nivel usan el filtro real y no incluyen este archivo.
static void legacy_control_init(lc_control_t *c) {
    lc_control_init(c);
    lc_water_init(&c->state.water, 0);
    c->state.water.status = LC_WATER_OK;
    c->state.water.raw = 0;
    c->state.water.seen = true;
}
static bool legacy_control_tick(lc_control_t *c, int64_t now) {
    c->state.water.last_sample_ms = now;
    return lc_control_tick(c, now);
}
static const char *legacy_control_execute(lc_control_t *c, const char *id,
                                         lc_command_t cmd, int64_t now, bool *ok) {
    c->state.water.last_sample_ms = now;
    return lc_control_execute(c, id, cmd, now, ok);
}
#define lc_control_init legacy_control_init
#define lc_control_tick legacy_control_tick
#define lc_control_execute legacy_control_execute
