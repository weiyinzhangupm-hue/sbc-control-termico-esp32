#include "rpc_control.h"
#include "cJSON.h"
#include <string.h>
#include <reent.h>
#include "healthy_water_fixture.h"

static struct _reent runtime_reent = _REENT_INIT(runtime_reent);
struct _reent *__getreent(void) { return &runtime_reent; }

static unsigned checks;
#define CHECK(x) do { checks++; if (!(x)) return __LINE__; } while (0)
static unsigned char arena[65536];
static size_t arena_used;
static void *test_alloc(size_t size) {
    size = (size + 7) & ~(size_t)7;
    if (size > sizeof(arena) - arena_used) return 0;
    void *result = arena + arena_used;
    arena_used += size;
    return result;
}
static void test_free(void *unused) { (void)unused; }
static const char *parse(const char *json, lc_command_t *cmd) {
    return lc_rpc_parse(json, strlen(json), cmd);
}

int run_tests(void) {
    checks = 0;
    arena_used = 0;
    cJSON_Hooks hooks = {test_alloc, test_free};
    cJSON_InitHooks(&hooks);
    lc_command_t cmd = LC_CMD_STATUS;
    CHECK(!parse("{\"method\":\"start\",\"params\":{}}", &cmd) && cmd == LC_CMD_START);
    CHECK(!parse("{\"method\":\"stop\"}", &cmd) && cmd == LC_CMD_STOP);
    CHECK(!parse(" {\"method\":\"getStatus\",\"params\":null} \n", &cmd) && cmd == LC_CMD_STATUS);
    CHECK(parse("{\"method\":\"start\",\"params\":true}", &cmd));
    CHECK(parse("{\"method\":\"start\",\"params\":\"false\"}", &cmd));
    CHECK(parse("{\"method\":\"start\",\"params\":12.5}", &cmd));
    CHECK(parse("{\"method\":\"start\",\"params\":{\"value\":false}}", &cmd));
    CHECK(parse("{\"method\":\"start\",\"params\":[]}", &cmd));
    CHECK(parse("{\"method\":\"start\",\"method\":\"stop\"}", &cmd));
    CHECK(parse("{\"method\":\"start\",\"params\":{},\"params\":{}}", &cmd));
    CHECK(parse("{\"method\":false}", &cmd));
    CHECK(parse("{\"method\":\"toggle\"}", &cmd));
    CHECK(parse("{\"method\":\"start\"}junk", &cmd));
    CHECK(parse("[{\"method\":\"start\"}]", &cmd));
    CHECK(parse("{\"method\":", &cmd));
    CHECK(parse("null", &cmd));
    CHECK(parse("{}", &cmd));
    CHECK(lc_rpc_parse("x\0x", 3, &cmd));
    CHECK(lc_rpc_parse("", 0, &cmd));

    lc_control_t c;
    lc_control_init(&c);
    lc_control_sample(&c, 0);
    bool ok = false;
    CHECK(!c.state.running && c.state.revision == 0);
    CHECK(!strcmp(lc_control_execute(&c, "1", LC_CMD_START, 1000, &ok), "accepted"));
    CHECK(ok && c.state.running && c.state.revision == 1);
    lc_control_execute(&c, "2", LC_CMD_START, 2000, &ok);
    CHECK(c.state.running && c.state.revision == 1);
    lc_control_execute(&c, "3", LC_CMD_STOP, 3000, &ok);
    CHECK(!c.state.running && c.state.revision == 2);
    CHECK(!strcmp(lc_control_execute(&c, "1", LC_CMD_START, 4000, &ok), "duplicate_ignored"));
    CHECK(ok && !c.state.running && c.state.revision == 2);
    CHECK(!strcmp(lc_control_execute(&c, "3", LC_CMD_START, 5000, &ok), "request_id_conflict"));
    CHECK(!ok && !c.state.running);
    lc_control_execute(&c, "4", LC_CMD_STATUS, 6000, &ok);
    CHECK(ok && !c.state.running && c.state.revision == 2);
    lc_control_execute(&c, "5", LC_CMD_START, 7000, &ok);
    CHECK(lc_control_stop(&c, "conexion_perdida"));
    CHECK(!c.state.running && !strcmp(c.state.reason, "conexion_perdida"));
    CHECK(!lc_control_stop(&c, "conexion_perdida"));
    lc_control_new_session(&c);
    lc_control_execute(&c, "5", LC_CMD_START, 8000, &ok);
    CHECK(ok && c.state.running);
    lc_control_new_session(&c);
    CHECK(!c.state.running);
    lc_control_execute(&c, "8", LC_CMD_START, 10000, &ok);
    lc_control_execute(&c, "9", LC_CMD_STOP, 11000, &ok);
    lc_control_sample(&c, 130001);
    lc_control_execute(&c, "8", LC_CMD_START, 130001, &ok);
    CHECK(ok && c.state.running); // El historial de solicitudes caduca a los dos minutos.
    lc_control_init(&c);
    CHECK(!c.state.running && c.state.revision == 0); // Al reiniciar, las salidas permanecen apagadas.

    lc_rpc_frame_t f;
    const char *topic = LC_RPC_REQUEST_PREFIX "123";
    const char *payload = "{\"method\":\"start\",\"params\":{}}";
    const size_t n = strlen(payload), tn = strlen(topic);
    CHECK(lc_rpc_frame_feed(&f, topic, tn, payload, n, n, 0, false) == LC_FRAME_READY);
    CHECK(!strcmp(f.id, "123") && !strcmp(f.payload, payload));
    CHECK(lc_rpc_frame_feed(&f, topic, tn, payload, 5, n, 0, false) == LC_FRAME_MORE);
    CHECK(lc_rpc_frame_feed(&f, 0, 0, payload+5, n-5, n, 5, false) == LC_FRAME_READY);
    CHECK(!strcmp(f.payload, payload) && !parse(f.payload, &cmd));
    CHECK(lc_rpc_frame_feed(&f, topic, tn, payload, 5, n, 0, false) == LC_FRAME_MORE);
    CHECK(lc_rpc_frame_feed(&f, 0, 0, payload+5, n-5, n, 6, false) == LC_FRAME_ERROR);
    CHECK(lc_rpc_frame_feed(&f, 0, 0, payload+5, n-5, n, 5, false) == LC_FRAME_IGNORE);
    CHECK(lc_rpc_frame_feed(&f, topic, tn, payload, n, 513, 0, false) == LC_FRAME_ERROR);
    CHECK(!strcmp(f.error, "invalid_payload_size"));
    CHECK(lc_rpc_frame_feed(&f, topic, tn, payload, n, n, 0, true) == LC_FRAME_ERROR);
    CHECK(!strcmp(f.error, "retained_not_allowed"));
    CHECK(lc_rpc_frame_feed(&f, topic, tn, payload, n, n-1, 0, false) == LC_FRAME_ERROR);
    CHECK(lc_rpc_frame_feed(&f, "bad/123", 7, payload, n, n, 0, false) == LC_FRAME_IGNORE);
    const char *bad = LC_RPC_REQUEST_PREFIX "123/a";
    CHECK(lc_rpc_frame_feed(&f, bad, strlen(bad), payload, n, n, 0, false) == LC_FRAME_IGNORE);
    bad = LC_RPC_REQUEST_PREFIX "123456789012345678901";
    CHECK(lc_rpc_frame_feed(&f, bad, strlen(bad), payload, n, n, 0, false) == LC_FRAME_IGNORE);
    CHECK(lc_rpc_frame_feed(&f, LC_RPC_REQUEST_PREFIX, sizeof(LC_RPC_REQUEST_PREFIX)-1,
                            payload, n, n, 0, false) == LC_FRAME_IGNORE);
    lc_rpc_frame_reset(&f);
    CHECK(lc_rpc_frame_feed(&f, 0, 0, payload, 1, n, 4, false) == LC_FRAME_IGNORE);
    return 0;
}
unsigned test_count(void) { return checks; }
