"""Verifica relay_output.c con un reloj y pines simulados, sin acceso al hardware."""
import argparse
import json
import os
from pathlib import Path
import subprocess
import sys
from tempfile import TemporaryDirectory


GPIO = r"""
#pragma once
#include "esp_err.h"
#include <stdint.h>
typedef struct {
    uint64_t pin_bit_mask;
    int mode, pull_up_en, pull_down_en, intr_type;
} gpio_config_t;
enum { GPIO_MODE_INPUT_OUTPUT = 3, GPIO_PULLUP_DISABLE = 0,
       GPIO_PULLDOWN_ENABLE = 1, GPIO_INTR_DISABLE = 0 };
esp_err_t gpio_set_level(int, int);
esp_err_t gpio_config(const gpio_config_t *);
int gpio_get_level(int);
"""

HARNESS = r"""
#include "relay_output.h"
#include "driver/gpio.h"
#include "sdkconfig.h"
static int pad[32], configured, bad, fail_pin, mismatch, pre;
static int64_t now, master_off, direction_changed;
volatile unsigned checks;
int64_t esp_timer_get_time(void) {return now;}
int gpio_get_level(int pin) {
    if (pin!=26 && pin!=27 && pin!=19) {bad++; return -1;}
    return pad[pin] ^ (pin==mismatch);
}
esp_err_t gpio_set_level(int pin,int value) {
    if (pin!=26 && pin!=27 && pin!=19) {bad++; return ESP_FAIL;}
    if (!configured) {
        if (value) bad++;
        pre |= 1<<pin;
    }
    if (CONFIG_LC_DIRECTION_BENCH_ONLY && value && (pin==26 || pin==27)) bad++;
    if (pin==fail_pin) return ESP_FAIL;
    // Comprobar cada transición antes de verificar el estado final de los pines.
    if (pin==19 && value!=pad[19]) {
        if (pad[27] || now-master_off<250000) bad++;
        direction_changed=now;
    }
    if (pin==27 && value && now-direction_changed<250000) bad++;
    if (pin==27 && !value && pad[27]) master_off=now;
    pad[pin]=value;
    if (pad[27] && !pad[26]) bad++;
    return ESP_OK;
}
esp_err_t gpio_config(const gpio_config_t *c) {
    if (c->pin_bit_mask!=((1<<26)|(1<<27)|(1<<19)) ||
        c->pin_bit_mask!=pre || c->mode!=GPIO_MODE_INPUT_OUTPUT ||
        !c->pull_down_en || c->pull_up_en || c->intr_type) bad++;
    configured++;
    return ESP_OK;
}
#define CHECK(expr) do {checks++; if (!(expr) || bad) return __LINE__;} while(0)
#define SET(p,t,a,b) relay_output_set(p,t,a,b)
#define OK(p,t,a,b) CHECK(SET(p,t,a,b)==ESP_OK)
#define FAIL(p,t,a,b) CHECK(SET(p,t,a,b)!=ESP_OK)
#define PADS(p,t,h) CHECK(relay_output_level()==((p)&&!CONFIG_LC_DIRECTION_BENCH_ONLY) && \
    peltier_output_level()==((t)&&!CONFIG_LC_DIRECTION_BENCH_ONLY) && \
    direction_output_level()==(h))
unsigned run_tests(unsigned scenario) {
    FAIL(1,1,1,0);
    if (scenario==1) {
        fail_pin=19;
        CHECK(relay_output_init()!=ESP_OK && !configured);
        FAIL(1,0,1,0);
        return 0;
    }
    CHECK(relay_output_init()==ESP_OK && configured==1);
    PADS(0,0,0);
    if (scenario==9) {
        // El reposo y la refrigeración dan un nivel bajo, pero en reposo la potencia sigue bloqueada.
        now=5000000; FAIL(1,1,1,0); PADS(0,0,0);
        return 0;
    }
    if (scenario==10) {
        now=250000; OK(1,0,1,0); PADS(1,0,0);
        now+=249999; FAIL(1,1,1,0); PADS(0,0,0);
        return 0;
    }
    now=249999; OK(0,0,0,1); PADS(0,0,0);
    now=250000; OK(0,0,0,1); PADS(0,0,1);
    now=499999;
    if (scenario==2) {FAIL(1,1,0,1); PADS(0,0,1); return 0;}
    OK(1,0,0,1); PADS(1,0,1);
    now++; OK(1,1,0,1); PADS(1,1,1);
    if (scenario==3) FAIL(1,1,1,0);
    else if (scenario==4) FAIL(0,1,0,1);
    else if (scenario==5) FAIL(1,0,1,1);
    else if (scenario==6) {
        fail_pin=27;
        if (CONFIG_LC_DIRECTION_BENCH_ONLY) return 0;
        FAIL(0,0,0,0); PADS(1,1,1);
        now+=300000; FAIL(0,0,0,0); PADS(1,1,1);
        fail_pin=0;
        FAIL(0,0,0,0);
    } else if (scenario==7) {
        mismatch=19; FAIL(1,1,0,1); mismatch=0;
    } else if (scenario==8) FAIL(1,1,0,0);
    else if (scenario==11) FAIL(1,0,0,0);
    else if (scenario==12) {
        // Al invertir el sentido se corta la alimentación y se aplaza la conmutación.
        OK(1,0,1,0); PADS(1,0,!CONFIG_LC_DIRECTION_BENCH_ONLY);
        now+=249999; OK(1,0,1,0); PADS(1,0,!CONFIG_LC_DIRECTION_BENCH_ONLY);
        now++; OK(1,0,1,0); PADS(1,0,0);
        now+=250000; OK(1,1,1,0); PADS(1,1,0);
        return 0;
    } else if (scenario==13) {
        // La parada de emergencia corta la alimentación y la bomba antes de liberar el relé de sentido.
        OK(0,0,0,0); PADS(0,0,!CONFIG_LC_DIRECTION_BENCH_ONLY);
        now+=249999; OK(0,0,0,0); PADS(0,0,!CONFIG_LC_DIRECTION_BENCH_ONLY);
        now++; OK(0,0,0,0); PADS(0,0,0);
        return 0;
    } else if (scenario==14) {
        // Un nivel alto inesperado durante el fallo reinicia el tiempo de desconexión.
        if (CONFIG_LC_DIRECTION_BENCH_ONLY) return 0;
        FAIL(1,1,1,1); PADS(0,0,1);
        now+=300000; pad[27]=1;
        FAIL(0,0,0,0);
    }
    if (scenario) {
        PADS(0,0,1);
        now+=249999; FAIL(1,1,0,1); PADS(0,0,1);
        now++; FAIL(1,1,0,1); PADS(0,0,0);
        now+=5000000; FAIL(1,0,1,0); PADS(0,0,0);
        return 0;
    }
    // Se mantiene el sentido durante la circulación posterior. La refrigeración usa GPIO19 a nivel bajo.
    OK(1,0,0,1); PADS(1,0,1);
    now+=30000000; OK(0,0,0,0); PADS(0,0,0);
    OK(1,0,1,0); PADS(1,0,0);
    now+=5000000; OK(1,1,1,0); PADS(1,1,0);
    OK(0,0,0,0); PADS(0,0,0);
    now+=250000; fail_pin=19; FAIL(1,0,0,1); PADS(0,0,0);
    return 0;
}
"""


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--gcc", default="riscv32-esp-elf-gcc", help="Ruta del compilador de pruebas")
    parser.add_argument("--deps", type=Path, help="Directorio con Unicorn y pyelftools")
    args = parser.parse_args()
    if args.deps:
        sys.path.insert(0, str(args.deps.resolve()))
    from elftools.elf.elffile import ELFFile
    from unicorn import Uc, UC_ARCH_RISCV, UC_MODE_RISCV32
    from unicorn.riscv_const import (
        UC_RISCV_REG_A0, UC_RISCV_REG_GP, UC_RISCV_REG_PC, UC_RISCV_REG_RA, UC_RISCV_REG_SP,
    )
    root = Path(__file__).resolve().parents[1]
    src = root / "firmware" / "main"
    build = root / "build-tests"
    build.mkdir(exist_ok=True)
    with TemporaryDirectory(dir=build, prefix="outputs-") as tmp:
        out = Path(tmp)
        (out / "driver").mkdir(parents=True, exist_ok=True)
        (out / "driver" / "gpio.h").write_text(GPIO, encoding="utf-8")
        (out / "esp_err.h").write_text(
            "#pragma once\ntypedef int esp_err_t;\n#define ESP_OK 0\n#define ESP_FAIL -1\n", encoding="utf-8")
        (out / "esp_timer.h").write_text("#include <stdint.h>\nint64_t esp_timer_get_time(void);\n")
        (out / "test.c").write_text(HARNESS, encoding="utf-8")
        report = {"hardware_tested": False, "checks": {}}
        for bench in [1, 0]:
            mode = "bench" if bench else "live_simulation"
            elf = out / (mode + ".elf")
            (out / "sdkconfig.h").write_text(f"#define CONFIG_LC_DIRECTION_BENCH_ONLY {bench}\n")
            subprocess.run([
                args.gcc, "-march=rv32imc_zicsr_zifencei", "-mabi=ilp32", "-O2",
                "-nostdlib", "-ffreestanding", "-msmall-data-limit=0",
                "-Wl,-Ttext=0x10000", "-Wl,-e,run_tests", "-I" + str(out), "-I" + str(src),
                "test.c", src / "relay_output.c", "-o", elf,
            ], check=True, cwd=out,
                env=dict(os.environ, TEMP=str(out), TMP=str(out), TMPDIR=str(out)))
            report["checks"][mode] = 0
            for scenario in range(15):
                cpu = Uc(UC_ARCH_RISCV, UC_MODE_RISCV32)
                cpu.mem_map(0, 0x400000)
                with elf.open("rb") as stream:
                    image = ELFFile(stream)
                    for segment in image.iter_segments():
                        if segment["p_type"] == "PT_LOAD":
                            cpu.mem_write(segment["p_vaddr"], segment.data())
                    syms = {s.name: s["st_value"] for s in image.get_section_by_name(".symtab").iter_symbols()}
                if "__global_pointer$" in syms:
                    cpu.reg_write(UC_RISCV_REG_GP, syms["__global_pointer$"])
                cpu.reg_write(UC_RISCV_REG_SP, 0x3ffff0)
                cpu.reg_write(UC_RISCV_REG_RA, 0x300000)
                cpu.reg_write(UC_RISCV_REG_A0, scenario)
                cpu.emu_start(syms["run_tests"], 0x300000, count=200000)
                if cpu.reg_read(UC_RISCV_REG_PC) != 0x300000:
                    raise RuntimeError("Se superó el límite de instrucciones")
                failed = cpu.reg_read(UC_RISCV_REG_A0)
                if failed:
                    raise AssertionError((mode, scenario, failed, HARNESS.splitlines()[failed-1]))
                report["checks"][mode] += int.from_bytes(cpu.mem_read(syms["checks"], 4), "little")
    report["passed"] = all(report["checks"].values())
    (build / "outputs.json").write_text(json.dumps(report, indent=2) + "\n", encoding="utf-8")
    print(json.dumps(report))
    return int(not report["passed"])


if __name__ == "__main__":
    sys.exit(main())
